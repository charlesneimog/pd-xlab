#include <m_pd.h>

#include "Gem/State.h"
#include "Gem/Image.h"

#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <string.h>

static t_class *xgemstream_class;

#define AUDIO_RING_SIZE 65536
#define AUDIO_RING_MASK (AUDIO_RING_SIZE - 1)

typedef struct _stream_audio_frame {
    gfloat left;
    gfloat right;
    guint64 index;
} t_stream_audio_frame;

// ─────────────────────────────────────
typedef struct _xgemstream {
    t_object x_obj;
    t_outlet *x_out;

    GstElement *pipeline;
    GstElement *video_src;
    GstElement *audio_src;
    GThread *audio_thread;
    t_inlet *audio_in_l;
    t_inlet *audio_in_r;

    t_stream_audio_frame *audio_ring;
    gint audio_read;
    gint audio_write;
    gint audio_running;
    gint audio_error;
    gint audio_dropped;
    gint dsp_rate;
    int stream_rate;
    guint64 audio_index; // Producer-owned sample counter.

    int width;
    int height;
    int fps;

    guint bitrate;       // Video bitrate, kbps.
    guint audio_bitrate; // AAC bitrate, bps.
    guint keyframe;      // Maximum keyframe interval, seconds.
    guint bframes;
    guint lookahead;
    guint vbv;     // VBV buffer capacity, milliseconds.
    guint latency; // Additional muxer latency, milliseconds.
    t_symbol *preset;

} t_xgemstream;

// ─────────────────────────────────────
static t_int *xgemstream_perform(t_int *w) {
    t_xgemstream *x = (t_xgemstream *)w[1];
    const t_sample *left = (const t_sample *)w[2];
    const t_sample *right = (const t_sample *)w[3];
    int n = (int)w[4];

    if (!g_atomic_int_get(&x->audio_running)) {
        return w + 5;
    }

    gint write = g_atomic_int_get(&x->audio_write);
    const gint read = g_atomic_int_get(&x->audio_read);
    gint dropped = 0;

    for (int i = 0; i < n; ++i) {
        guint64 index = x->audio_index++;
        gint next = (write + 1) & AUDIO_RING_MASK;
        if (next == read) {
            ++dropped;
            continue;
        }
        t_stream_audio_frame *frame = &x->audio_ring[write];
        frame->left = (gfloat)left[i];
        frame->right = (gfloat)right[i];
        frame->index = index;
        write = next;
    }

    g_atomic_int_set(&x->audio_write, write);
    if (dropped) {
        g_atomic_int_add(&x->audio_dropped, dropped);
    }
    return w + 5;
}

// ─────────────────────────────────────
static void xgemstream_dsp(t_xgemstream *x, t_signal **sp) {
    g_atomic_int_set(&x->dsp_rate, (gint)sp[0]->s_sr);
    dsp_add(xgemstream_perform, 4, x, sp[0]->s_vec, sp[1]->s_vec, sp[0]->s_n);
}

// ─────────────────────────────────────
// Consumer thread: allocate and push only outside Pd's DSP callback.
static gpointer xgemstream_audio_worker(gpointer userdata) {
    t_xgemstream *x = (t_xgemstream *)userdata;
    const guint rate = (guint)x->stream_rate;
    const gint packet = (gint)(rate / 100); // About 10 ms.
    GstClockTime origin = GST_CLOCK_TIME_NONE;
    guint64 first_index = 0;
    guint64 expected_index = 0;

    while (g_atomic_int_get(&x->audio_running)) {
        if (g_atomic_int_get(&x->dsp_rate) != x->stream_rate) {
            g_atomic_int_set(&x->audio_error, 1);
            break;
        }

        gint read = g_atomic_int_get(&x->audio_read);
        gint write = g_atomic_int_get(&x->audio_write);
        gint available = (write - read) & AUDIO_RING_MASK;
        if (available < packet) {
            g_usleep(2000);
            continue;
        }

        // Timestamp the first packet against the same running clock as video.
        // Later timestamps are derived from the Pd sample count, not thread wakeups.
        GstClockTime now = gst_element_get_current_running_time(x->pipeline);
        if (!GST_CLOCK_TIME_IS_VALID(now)) {
            g_usleep(2000);
            continue;
        }
        guint64 index = x->audio_ring[read].index;
        if (!GST_CLOCK_TIME_IS_VALID(origin)) {
            GstClockTime queued = gst_util_uint64_scale(available, GST_SECOND, rate);
            origin = now > queued ? now - queued : 0;
            first_index = index;
            expected_index = index;
        }

        // Split packets at gaps caused by ring overflow.
        gint count = 1;
        while (count < packet &&
               x->audio_ring[(read + count) & AUDIO_RING_MASK].index == index + (guint64)count) {
            ++count;
        }

        GstBuffer *buffer = gst_buffer_new_allocate(NULL, (gsize)count * 2 * sizeof(gfloat), NULL);
        GstMapInfo map;
        if (!buffer || !gst_buffer_map(buffer, &map, GST_MAP_WRITE)) {
            if (buffer) {
                gst_buffer_unref(buffer);
            }
            g_atomic_int_set(&x->audio_error, 2);
            break;
        }

        gfloat *dst = (gfloat *)map.data;
        for (gint i = 0; i < count; ++i) {
            const t_stream_audio_frame *frame = &x->audio_ring[(read + i) & AUDIO_RING_MASK];
            dst[2 * i] = frame->left;
            dst[2 * i + 1] = frame->right;
        }
        gst_buffer_unmap(buffer, &map);
        g_atomic_int_set(&x->audio_read, (read + count) & AUDIO_RING_MASK);

        guint64 offset = index - first_index;
        GstClockTime begin = gst_util_uint64_scale(offset, GST_SECOND, rate);
        GstClockTime end = gst_util_uint64_scale(offset + count, GST_SECOND, rate);
        GST_BUFFER_PTS(buffer) = origin + begin;
        GST_BUFFER_DURATION(buffer) = end - begin;
        GST_BUFFER_OFFSET(buffer) = offset;
        GST_BUFFER_OFFSET_END(buffer) = offset + count;
        if (index != expected_index) {
            GST_BUFFER_FLAG_SET(buffer, GST_BUFFER_FLAG_DISCONT);
        }
        expected_index = index + count;

        GstFlowReturn ret = gst_app_src_push_buffer(GST_APP_SRC(x->audio_src), buffer);
        if (ret != GST_FLOW_OK) {
            if (g_atomic_int_get(&x->audio_running)) {
                g_atomic_int_set(&x->audio_error, 3);
            }
            break;
        }
    }
    return NULL;
}

// ─────────────────────────────────────
static void xgemstream_stop(t_xgemstream *x) {
    g_atomic_int_set(&x->audio_running, 0);
    if (x->audio_thread) {
        g_thread_join(x->audio_thread);
        x->audio_thread = NULL;
    }

    if (!x->pipeline) {
        return;
    }

    gst_element_set_state(x->pipeline, GST_STATE_NULL);

    if (x->video_src) {
        gst_object_unref(x->video_src);
    }

    if (x->audio_src) {
        gst_object_unref(x->audio_src);
    }
    gst_object_unref(x->pipeline);

    x->pipeline = NULL;
    x->video_src = NULL;
    x->audio_src = NULL;

    post("[x.gem.stream~] Stream stopped");
}

// ─────────────────────────────────────
static void xgemstream_check_links(t_xgemstream *x) {
    const char *names[] = {"video_src",     "input_queue", "converter", "raw_caps",
                           "video_encoder", "parser",      "h264_caps", "output_queue",
                           "audio_src",     "audio_queue", "mux",       NULL};

    for (int i = 0; names[i]; i++) {
        GstElement *element = gst_bin_get_by_name(GST_BIN(x->pipeline), names[i]);
        if (!element) {
            pd_error(x, "[stream] Missing: %s", names[i]);
            continue;
        }
        GstPad *pad = gst_element_get_static_pad(element, "src");
        if (pad) {
            GstPad *peer = gst_pad_get_peer(pad);
            if (peer) {
                GstElement *parent = gst_pad_get_parent_element(peer);
                post("[stream] %s -> %s:%s", names[i], parent ? GST_ELEMENT_NAME(parent) : "?",
                     GST_PAD_NAME(peer));
                if (parent) {
                    gst_object_unref(parent);
                }
                gst_object_unref(peer);
            } else {
                pd_error(x, "[stream] NOT LINKED: %s", names[i]);
            }
            gst_object_unref(pad);
        }
        gst_object_unref(element);
    }
}

// ─────────────────────────────────────
static void xgemstream_config(t_xgemstream *x, t_symbol *s, int argc, t_atom *argv) {
    if (x->pipeline) {
        pd_error(x, "[x.gem.stream~] Stop the stream before changing settings");
        return;
    }

    if (argc != 1) {
        pd_error(x, "[x.gem.stream~] %s: expected one argument", s->s_name);
        return;
    }

    if (s == gensym("preset")) {
        if (argv[0].a_type != A_SYMBOL) {
            pd_error(x, "[x.gem.stream~] Expected a preset name");
            return;
        }

        t_symbol *preset = atom_getsymbol(argv);
        const char *presets[] = {"ultrafast", "superfast", "veryfast", "faster",  "fast", "medium",
                                 "slow",      "slower",    "veryslow", "placebo", NULL};

        for (int i = 0; presets[i]; i++) {
            if (preset == gensym(presets[i])) {
                x->preset = preset;
                return;
            }
        }

        pd_error(x, "[x.gem.stream~] Invalid preset: %s", preset->s_name);
        return;
    }

    if (argv[0].a_type != A_FLOAT) {
        pd_error(x, "[x.gem.stream~] %s: expected a number", s->s_name);
        return;
    }

    t_float value = atom_getfloat(argv);

    struct {
        const char *name;
        guint *target;
        guint min;
        guint max;
    } settings[] = {
        {"bitrate",       &x->bitrate,       500,   100000},
        {"audio-bitrate", &x->audio_bitrate, 64000, 320000},
        {"keyframe",      &x->keyframe,      1,     10    },
        {"bframes",       &x->bframes,       0,     16    },
        {"lookahead",     &x->lookahead,     0,     60    },
        {"vbv",           &x->vbv,           0,     10000 },
        {"latency",       &x->latency,       0,     5000  },
        {NULL,            NULL,              0,     0     }
    };

    for (int i = 0; settings[i].name; i++) {
        if (s != gensym(settings[i].name)) {
            continue;
        }

        if (!(value >= settings[i].min && value <= settings[i].max) || value != (guint)value) {
            pd_error(x, "[x.gem.stream~] %s: expected integer from %u to %u", s->s_name,
                     settings[i].min, settings[i].max);
            return;
        }

        *settings[i].target = (guint)value;
        return;
    }
}

// ─────────────────────────────────────
static void xgemstream_start(t_xgemstream *x, t_symbol *url) {
    xgemstream_stop(x);
    x->stream_rate = g_atomic_int_get(&x->dsp_rate);
    if (x->stream_rate < 100) {
        pd_error(x, "[x.gem.stream~] Enable Pd DSP before starting");
        return;
    }

    g_atomic_int_set(&x->audio_read, g_atomic_int_get(&x->audio_write));
    g_atomic_int_set(&x->audio_error, 0);
    g_atomic_int_set(&x->audio_dropped, 0);

    GError *error = NULL;

    x->pipeline =
        gst_parse_launch("appsrc name=video_src "
                         "is-live=true format=time do-timestamp=true "
                         "min-latency=0 "
                         "block=false max-bytes=0 max-buffers=2 "
                         "leaky-type=downstream "

                         "! queue name=input_queue "
                         "! videorate name=video_rate "
                         "! videoconvert name=converter "
                         "! capsfilter name=raw_caps caps=video/x-raw,format=NV12 "

                         "! vah264enc name=video_encoder "
                         "rate-control=cbr "
                         "target-usage=1 "
                         "cabac=true "

                         "! h264parse name=parser config-interval=-1 "
                         "! capsfilter name=h264_caps "
                         "caps=video/x-h264,stream-format=avc,alignment=au "

                         "! queue name=output_queue "
                         "max-size-time=10000000000 "
                         "max-size-buffers=0 max-size-bytes=0 "
                         "! mux.video "

                         "appsrc name=audio_src "
                         "is-live=true format=time do-timestamp=false "
                         "block=false max-bytes=0 max-buffers=0 "
                         "max-time=1000000000 leaky-type=downstream "

                         "! audioconvert "
                         "! audioresample "
                         "! audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved "
                         "! fdkaacenc name=audio_encoder "
                         "! aacparse "
                         "! audio/mpeg,mpegversion=4,stream-format=raw "

                         "! queue name=audio_queue "
                         "max-size-time=10000000000 "
                         "max-size-buffers=0 max-size-bytes=0 "
                         "! mux.audio "

                         "flvmux name=mux streamable=true "
                         "! rtmp2sink name=stream_sink sync=false",
                         &error);

    if (error || !x->pipeline) {
        pd_error(x, "[x.gem.stream~] Pipeline creation failed: %s",
                 error ? error->message : "Unknown error");

        if (error) {
            g_error_free(error);
        }

        xgemstream_stop(x);
        return;
    }

    // Get video and audio sources.
    x->video_src = gst_bin_get_by_name(GST_BIN(x->pipeline), "video_src");
    x->audio_src = gst_bin_get_by_name(GST_BIN(x->pipeline), "audio_src");
    GstElement *sink = gst_bin_get_by_name(GST_BIN(x->pipeline), "stream_sink");

    if (!x->video_src || !x->audio_src || !sink) {
        if (sink) {
            gst_object_unref(sink);
        }
        xgemstream_stop(x);
        return;
    }

    // Configure streaming destination.
    g_object_set(sink, "location", url->s_name, NULL);
    gst_object_unref(sink);

    // Configure GEM video input.
    GstCaps *video_caps = gst_caps_new_simple(
        "video/x-raw", "format", G_TYPE_STRING, "RGBA", "width", G_TYPE_INT, x->width, "height",
        G_TYPE_INT, x->height, "framerate", GST_TYPE_FRACTION, x->fps, 1, NULL);
    gst_app_src_set_caps(GST_APP_SRC(x->video_src), video_caps);
    gst_caps_unref(video_caps);

    // Configure stereo Pd audio input.
    GstCaps *audio_caps = gst_caps_new_simple("audio/x-raw",

#if G_BYTE_ORDER == G_LITTLE_ENDIAN
                                              "format", G_TYPE_STRING, "F32LE",
#else
                                              "format", G_TYPE_STRING, "F32BE",
#endif

                                              "layout", G_TYPE_STRING, "interleaved", "rate",
                                              G_TYPE_INT, x->stream_rate, "channels", G_TYPE_INT, 2,
                                              "channel-mask", GST_TYPE_BITMASK, (guint64)3, NULL);

    gst_app_src_set_caps(GST_APP_SRC(x->audio_src), audio_caps);
    gst_caps_unref(audio_caps);

    // Get encoders and multiplexer.
    GstElement *encoder = gst_bin_get_by_name(GST_BIN(x->pipeline), "video_encoder");
    GstElement *audio_encoder = gst_bin_get_by_name(GST_BIN(x->pipeline), "audio_encoder");
    GstElement *mux = gst_bin_get_by_name(GST_BIN(x->pipeline), "mux");

    if (!encoder || !audio_encoder || !mux) {
        if (encoder) {
            gst_object_unref(encoder);
        }
        if (audio_encoder) {
            gst_object_unref(audio_encoder);
        }
        if (mux) {
            gst_object_unref(mux);
        }

        pd_error(x, "[x.gem.stream~] Missing encoder or muxer");
        xgemstream_stop(x);
        return;
    }

    // Configure hardware H.264 encoder.
    g_object_set(encoder, "bitrate", x->bitrate, "key-int-max", (guint)x->fps * x->keyframe,
                 "b-frames", x->bframes, NULL);
    gst_object_unref(encoder);

    // Configure AAC encoder.
    g_object_set(audio_encoder, "bitrate", (gint)x->audio_bitrate, NULL);
    gst_object_unref(audio_encoder);

    // Configure muxer latency.
    g_object_set(mux, "latency", (guint64)x->latency * GST_MSECOND, NULL);
    gst_object_unref(mux);

    // Check pipeline connections.
    xgemstream_check_links(x);

    // Start streaming.
    if (gst_element_set_state(x->pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        pd_error(x, "[x.gem.stream~] Could not start");
        xgemstream_stop(x);
        return;
    }

    // Start stereo audio worker.
    g_atomic_int_set(&x->audio_running, 1);
    x->audio_thread = g_thread_new("youtube-audio", xgemstream_audio_worker, x);

    post("[x.gem.stream~] Starting hardware stream");
    post("[x.gem.stream~] Video: %dx%d @ %d FPS, %u kbps", x->width, x->height, x->fps, x->bitrate);
    post("[x.gem.stream~] Audio: stereo, %u bps", x->audio_bitrate);
}

// ─────────────────────────────────────
static void xgemstream_start_message(t_xgemstream *x, t_symbol *s, int argc, t_atom *argv) {
    if (argc == 1 && argv[0].a_type == A_SYMBOL) {
        xgemstream_start(x, atom_getsymbol(argv));
        return;
    }

    if (argc != 2 || argv[0].a_type != A_SYMBOL || argv[1].a_type != A_SYMBOL) {
        pd_error(x, "[x.gem.stream~] Usage: start <platform> <key>");
        return;
    }

    t_symbol *platform = atom_getsymbol(argv);
    t_symbol *key = atom_getsymbol(argv + 1);
    const char *server = NULL;

    if (platform == gensym("youtube")) {
        server = "rtmps://a.rtmps.youtube.com:443/live2/";
        x->bitrate = 17000;
        x->audio_bitrate = 320000;
        x->keyframe = 2;
        x->bframes = 2;
    } else if (platform == gensym("twitch")) {
        server = "rtmp://ingest.global-contribute.live-video.net/app/";
        x->bitrate = 6000;
        x->audio_bitrate = 160000;
        x->keyframe = 2;
        x->bframes = 0;
    } else {
        pd_error(x, "[x.gem.stream~] Unknown platform: %s", platform->s_name);
        return;
    }

    gchar *url = g_strdup_printf("%s%s", server, key->s_name);

    xgemstream_start(x, gensym(url));
    g_free(url);
}

// ─────────────────────────────────────
static void xgemstream_frame(t_xgemstream *x, imageStruct *img) {
    if (!x->video_src || !img->data) {
        return;
    }

    if (img->xsize != x->width || img->ysize != x->height || img->csize != 4 ||
        img->format != GEM_RAW_RGBA || img->type != GL_UNSIGNED_BYTE) {
        pd_error(x,
                 "[x.gem.stream~] Invalid frame: %dx%d, "
                 "channels=%d, format=%d, type=%d",
                 img->xsize, img->ysize, img->csize, img->format, img->type);

        return;
    }

    size_t stride = (size_t)x->width * 4;
    size_t size = stride * x->height;

    GstBuffer *buffer = gst_buffer_new_allocate(NULL, size, NULL);

    if (!buffer) {
        return;
    }

    GstMapInfo map;

    if (!gst_buffer_map(buffer, &map, GST_MAP_WRITE)) {
        gst_buffer_unref(buffer);
        return;
    }

    // Convert OpenGL orientation to video orientation.
    for (int y = 0; y < x->height; y++) {
        int src_y = img->upsidedown ? y : x->height - y - 1;

        memcpy(map.data + y * stride, img->data + src_y * stride, stride);
    }

    gst_buffer_unmap(buffer, &map);
    GST_BUFFER_DURATION(buffer) = GST_SECOND / x->fps;
    GstFlowReturn ret = gst_app_src_push_buffer(GST_APP_SRC(x->video_src), buffer);
    if (ret != GST_FLOW_OK) {
        pd_error(x, "[x.gem.stream~] Push failed: %s", gst_flow_get_name(ret));
    }
}

// ─────────────────────────────────────
static void xgemstream_stats(t_xgemstream *x) {
    if (!x->pipeline) {
        return;
    }

    post("[stream] Dropped audio frames: %d", g_atomic_int_get(&x->audio_dropped));
    GstElement *sink = gst_bin_get_by_name(GST_BIN(x->pipeline), "stream_sink");

    if (!sink) {
        return;
    }

    GstStructure *stats = NULL;
    g_object_get(sink, "stats", &stats, NULL);

    if (stats) {
        gchar *str = gst_structure_to_string(stats);
        post("[stream] %s", str);

        g_free(str);
        gst_structure_free(stats);
    }

    gst_object_unref(sink);
}

// ─────────────────────────────────────
static void xgemstream_state(t_xgemstream *x, t_symbol *s, int argc, t_atom *argv) {
    int audio_error = g_atomic_int_get(&x->audio_error);
    if (x->pipeline && audio_error) {
        pd_error(x, "[x.gem.stream~] Audio worker error %d (1=rate changed, 2=allocation, 3=push)",
                 audio_error);
        xgemstream_stop(x);
    }
    if (x->pipeline) {
        GstBus *bus = gst_element_get_bus(x->pipeline);
        GstMessage *msg = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
        gst_object_unref(bus);

        if (msg) {
            GError *error = NULL;
            gchar *debug = NULL;
            gst_message_parse_error(msg, &error, &debug);
            pd_error(x, "[x.gem.stream~] %s: %s", GST_OBJECT_NAME(GST_MESSAGE_SRC(msg)),
                     error ? error->message : "Unknown error");
            if (debug) {
                post("[x.gem.stream~] Debug: %s", debug);
            }
            g_clear_error(&error);
            g_free(debug);
            gst_message_unref(msg);
            xgemstream_stop(x);
        }
    }

    if (argc == 2 && argv[0].a_type == A_POINTER && argv[1].a_type == A_POINTER) {
        GemState *state = (GemState *)argv[1].a_w.w_gpointer;
        pixBlock *pix = NULL;
        if (state && state->get(GemState::_PIX, pix) && pix) {
            xgemstream_frame(x, &pix->image);
        }
    }
    outlet_anything(x->x_out, s, argc, argv);
}

// ─────────────────────────────────────
static void *xgemstream_new(t_floatarg width, t_floatarg height, t_floatarg fps) {
    t_xgemstream *x = (t_xgemstream *)pd_new(xgemstream_class);

    x->width = width >= 2 ? (int)width : 1280;
    x->height = height >= 2 ? (int)height : 720;
    x->fps = fps >= 1 ? (int)fps : 30;

    x->width -= x->width % 2;
    x->height -= x->height % 2;

    x->bitrate = 6000;
    x->audio_bitrate = 320000;
    x->keyframe = 2;
    x->bframes = 2;
    x->lookahead = 20;
    x->vbv = 1000;
    x->latency = 2000;
    x->preset = gensym("fast");

    x->pipeline = NULL;
    x->video_src = NULL;
    x->audio_src = NULL;
    x->audio_thread = NULL;
    x->audio_ring = g_new0(t_stream_audio_frame, AUDIO_RING_SIZE);
    x->audio_read = 0;
    x->audio_write = 0;
    x->audio_running = 0;
    x->audio_error = 0;
    x->audio_dropped = 0;
    x->dsp_rate = 0;
    x->stream_rate = 0;
    x->audio_index = 0;

    // Keep the first inlet for GEM and messages; add two signal inlets.
    x->audio_in_l = signalinlet_new(&x->x_obj, 0);
    x->audio_in_r = signalinlet_new(&x->x_obj, 0);
    x->x_out = outlet_new(&x->x_obj, gensym("gem_state"));

    return x;
}

// ─────────────────────────────────────
static void xgemstream_free(t_xgemstream *x) {
    xgemstream_stop(x);
    inlet_free(x->audio_in_l);
    inlet_free(x->audio_in_r);
    g_free(x->audio_ring);
}

// ─────────────────────────────────────
extern "C" void setup_x0x2egem0x2estream_tilde(void) {
    gst_init(NULL, NULL);

    xgemstream_class =
        class_new(gensym("x.gem.stream~"), (t_newmethod)xgemstream_new, (t_method)xgemstream_free,
                  sizeof(t_xgemstream), CLASS_DEFAULT, A_DEFFLOAT, A_DEFFLOAT, A_DEFFLOAT, A_NULL);
    class_addmethod(xgemstream_class, (t_method)xgemstream_dsp, gensym("dsp"), A_CANT, A_NULL);
    class_addmethod(xgemstream_class, (t_method)xgemstream_state, gensym("gem_state"), A_GIMME,
                    A_NULL);
    class_addmethod(xgemstream_class, (t_method)xgemstream_start_message, gensym("start"), A_GIMME,
                    A_NULL);
    class_addmethod(xgemstream_class, (t_method)xgemstream_stop, gensym("stop"), A_NULL);
    class_addmethod(xgemstream_class, (t_method)xgemstream_stats, gensym("stats"), A_NULL);

    const char *methods[] = {"bitrate",   "audio-bitrate", "keyframe", "preset", "bframes",
                             "lookahead", "vbv",           "latency",  NULL};

    for (int i = 0; methods[i]; i++) {
        class_addmethod(xgemstream_class, (t_method)xgemstream_config, gensym(methods[i]), A_GIMME,
                        A_NULL);
    }
}
