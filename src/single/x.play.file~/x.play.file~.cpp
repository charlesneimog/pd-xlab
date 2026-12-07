#include <m_pd.h>
#include <m_imp.h>
#include <g_canvas.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>

#define MINIMP3_IMPLEMENTATION
#include <minimp3_ex.h>

#define MINIFLAC_IMPLEMENTATION
#include <miniflac.h>

// Ogg Vorbis
#define STB_VORBIS_IMPLEMENTATION
#include <stb_vorbis.c>

#ifdef X_MAR_HAVE_SNDFILE
#include <sndfile.h>
#else
#include <AudioFile.h>
#endif

#include <samplerate.h>
#ifdef X_MAR_HAVE_SOXR
#include <soxr.h>
#endif

static t_class *mar_tilde_class;

// ╭─────────────────────────────────────╮
// │        UNIFIED AUDIO BUFFER         │
// ╰─────────────────────────────────────╯
struct AudioBuffer {
    int channels;
    int samplerate;
    size_t frames;
    // Planar, contiguous: data[ch * frames + frame]
    std::vector<t_sample> data;

    AudioBuffer() : channels(0), samplerate(0), frames(0) {
    }

    void allocate(int ch, size_t fr, int sr) {
        if (ch <= 0 || fr > data.max_size() / static_cast<size_t>(ch)) {
            throw std::length_error("Invalid audio buffer size");
        }

        data.resize(static_cast<size_t>(ch) * fr);
        channels = ch;
        frames = fr;
        samplerate = sr;
    }

    bool empty() const {
        return frames == 0 || channels == 0 || data.empty();
    }

    t_sample *channel_ptr(int c) {
        return data.data() + ((size_t)c * frames);
    }

    const t_sample *channel_ptr(int c) const {
        return data.data() + ((size_t)c * frames);
    }

#ifdef X_MAR_HAVE_SOXR
    void trim(size_t new_frames) {
        for (int c = 1; c < channels; ++c) {
            std::memmove(data.data() + static_cast<size_t>(c) * new_frames, channel_ptr(c),
                         new_frames * sizeof(t_sample));
        }
        frames = new_frames;
        data.resize(static_cast<size_t>(channels) * frames);
    }
#endif
};

typedef struct _mar_tilde {
    t_object x_obj;
    t_clock *clock;

    AudioBuffer audio;
    bool resample;

    // Playback state
    size_t current_frame;
    bool playing;
    bool loop;

    // DSP
    int out_channels;
    t_canvas *canvas;
    t_outlet *bang_out;
} t_mar_tilde;

// ╭─────────────────────────────────────╮
// │              RESAMPLER              │
// ╰─────────────────────────────────────╯
#ifdef X_MAR_HAVE_SOXR
static bool resample_soxr(const AudioBuffer &input, AudioBuffer &output, int target_samplerate,
                          size_t output_capacity) {
    output.allocate(input.channels, output_capacity, target_samplerate);
    std::vector<const t_sample *> src(input.channels);
    std::vector<t_sample *> dst(input.channels);
    for (int c = 0; c < input.channels; ++c) {
        src[c] = input.channel_ptr(c);
        dst[c] = output.channel_ptr(c);
    }

#if PD_FLOATSIZE == 64
    const auto io = soxr_io_spec(SOXR_FLOAT64_S, SOXR_FLOAT64_S);
#else
    const auto io = soxr_io_spec(SOXR_FLOAT32_S, SOXR_FLOAT32_S);
#endif
    const auto quality = soxr_quality_spec(SOXR_VHQ, 0);
    size_t input_used, output_frames;
    const auto error = soxr_oneshot(input.samplerate, target_samplerate, input.channels, src.data(),
                                    input.frames, &input_used, dst.data(), output_capacity,
                                    &output_frames, &io, &quality, nullptr);
    if (error || input_used != input.frames || output_frames == 0) {
        return false;
    }

    output.trim(output_frames);
    return true;
}
#endif

static bool resample_audio(const AudioBuffer &input, AudioBuffer &output, int target_samplerate) {
    const double source_sr = (double)input.samplerate;
    const double target_sr = (double)target_samplerate;

    if (target_sr <= 0.0 || source_sr <= 0.0 || input.empty()) {
        return false;
    }

    const int ch = input.channels;
    const size_t in_frames = input.frames;
    const double ratio = target_sr / source_sr;

    if (!src_is_valid_ratio(ratio) || in_frames > (size_t)std::numeric_limits<long>::max() ||
        in_frames > std::numeric_limits<size_t>::max() / (size_t)ch) {
        return false;
    }

    const double requested_frames = ceil((double)in_frames * ratio);
    if (requested_frames >= (double)std::numeric_limits<long>::max()) {
        return false;
    }

    const size_t output_capacity = (size_t)requested_frames + 1;
    if (output_capacity > std::numeric_limits<size_t>::max() / (size_t)ch) {
        return false;
    }

    try {
#ifdef X_MAR_HAVE_SOXR
        // libsamplerate has lower setup overhead for clips only a few blocks long.
        constexpr size_t soxr_min_frames = 1024;
        if (std::max(in_frames, output_capacity) >= soxr_min_frames &&
            resample_soxr(input, output, target_samplerate, output_capacity)) {
            return true;
        }
#endif
        // libsamplerate processes interleaved channels together, preserving their alignment.
        std::vector<float> interleaved_input(in_frames * (size_t)ch);
        std::vector<float> interleaved_output(output_capacity * (size_t)ch);

        for (size_t frame = 0; frame < in_frames; ++frame) {
            for (int channel = 0; channel < ch; ++channel) {
                interleaved_input[frame * (size_t)ch + (size_t)channel] =
                    (float)input.channel_ptr(channel)[frame];
            }
        }

        SRC_DATA conversion{};
        conversion.data_in = interleaved_input.data();
        conversion.data_out = interleaved_output.data();
        conversion.input_frames = (long)in_frames;
        conversion.output_frames = (long)output_capacity;
        conversion.end_of_input = 1;
        conversion.src_ratio = ratio;

        if (src_simple(&conversion, SRC_SINC_MEDIUM_QUALITY, ch) != 0 ||
            conversion.input_frames_used != (long)in_frames || conversion.output_frames_gen <= 0) {
            return false;
        }

        const size_t output_frames = (size_t)conversion.output_frames_gen;
        output.allocate(ch, output_frames, target_samplerate);

        for (size_t frame = 0; frame < output_frames; ++frame) {
            for (int channel = 0; channel < ch; ++channel) {
                output.channel_ptr(channel)[frame] =
                    (t_sample)interleaved_output[frame * (size_t)ch + (size_t)channel];
            }
        }
    } catch (...) {
        return false;
    }

    return true;
}

// ─────────────────────────────────────
static void mar_clock_bang(t_mar_tilde *x) {
    outlet_bang(x->bang_out);
}

// ╭─────────────────────────────────────╮
// │             MP3 LOADER              │
// ╰─────────────────────────────────────╯
static bool load_mp3(t_mar_tilde *x, const char *fullpath, AudioBuffer &decoded) {
    mp3dec_t mp3d;
    mp3dec_file_info_t info{};

    mp3dec_init(&mp3d);
    const int error = mp3dec_load(&mp3d, fullpath, &info, nullptr, nullptr);
    const std::unique_ptr<mp3d_sample_t, decltype(&std::free)> samples(info.buffer, std::free);

    if (error != 0 || !samples || info.channels <= 0 || info.hz <= 0 ||
        info.samples < static_cast<size_t>(info.channels)) {
        pd_error(x, "[x.play.file~] MP3 decode failed");
        return false;
    }

    const int channels = info.channels;
    const int samplerate = info.hz;
    const size_t total_samples = info.samples;
    const size_t frames = total_samples / channels;

    decoded.allocate(channels, frames, samplerate);

    // Deinterleave and convert to t_sample [-1, 1]
    for (int c = 0; c < channels; ++c) {
        const mp3d_sample_t *src = samples.get() + c;
        t_sample *dst = decoded.channel_ptr(c);
        for (size_t f = 0; f < frames; ++f) {
            dst[f] = src[f * channels] * (1.0f / 32768.0f);
        }
    }

    logpost(x, 3, "[x.play.file~] Loaded MP3: %d channels, %d Hz, %zu frames", channels, samplerate,
            frames);

    return true;
}

// ╭─────────────────────────────────────╮
// │          OGG VORBIS LOADER          │
// ╰─────────────────────────────────────╯
static bool load_ogg(t_mar_tilde *x, const char *fullpath, AudioBuffer &decoded) {
    int channels = 0;
    int samplerate = 0;
    short *interleaved = nullptr;

    // Returns number of samples PER CHANNEL, and allocates interleaved output with malloc().
    const int samples_per_channel =
        stb_vorbis_decode_filename(fullpath, &channels, &samplerate, &interleaved);
    const std::unique_ptr<short, decltype(&std::free)> samples(interleaved, std::free);

    if (samples_per_channel <= 0 || !samples || channels <= 0 || samplerate <= 0) {
        pd_error(x, "[x.play.file~] OGG (Vorbis) decode failed");
        return false;
    }

    const size_t frames = (size_t)samples_per_channel;
    decoded.allocate(channels, frames, samplerate);

    constexpr t_sample scale = 1.0f / 32768.0f;
    for (int c = 0; c < channels; ++c) {
        const short *src = interleaved + c;
        t_sample *dst = decoded.channel_ptr(c);
        for (size_t f = 0; f < frames; ++f) {
            dst[f] = src[f * channels] * scale;
        }
    }

    logpost(x, 3, "[x.play.file~] Loaded OGG (Vorbis): %d channels, %d Hz, %zu frames", channels,
            samplerate, frames);
    return true;
}

// ╭─────────────────────────────────────╮
// │             FLAC LOADER             │
// ╰─────────────────────────────────────╯
static bool load_flac(t_mar_tilde *x, const char *fullpath, AudioBuffer &decoded) {
    const auto close_file = [](FILE *stream) { fclose(stream); };
    std::unique_ptr<FILE, decltype(close_file)> file(fopen(fullpath, "rb"), close_file);
    if (!file) {
        pd_error(x, "[x.play.file~] Cannot open FLAC file");
        return false;
    }

    const long file_size = fseek(file.get(), 0, SEEK_END) == 0 ? ftell(file.get()) : -1;
    if (file_size <= 0 || static_cast<unsigned long>(file_size) > UINT32_MAX ||
        fseek(file.get(), 0, SEEK_SET) != 0) {
        pd_error(x, "[x.play.file~] Invalid FLAC file size");
        return false;
    }

    const std::unique_ptr<uint8_t[]> flac_data(new uint8_t[file_size]);
    if (fread(flac_data.get(), 1, file_size, file.get()) != static_cast<size_t>(file_size)) {
        pd_error(x, "[x.play.file~] Failed to read FLAC file");
        return false;
    }
    file.reset();

    miniflac_t decoder;
    miniflac_init(&decoder, MINIFLAC_CONTAINER_UNKNOWN);

    constexpr int max_channels = 8;
    constexpr size_t max_block_frames = 65535;
    const std::unique_ptr<int32_t[]> samples(new int32_t[max_channels * max_block_frames]);
    int32_t *temp_samples[max_channels];
    for (int c = 0; c < max_channels; ++c) {
        temp_samples[c] = samples.get() + c * max_block_frames;
    }
    int channels = 0;
    int samplerate = 0;
    uint8_t bps = 0;
    size_t total_samples = 0;
    bool first_frame = true;

    uint32_t pos = 0;
    uint32_t length = file_size;
    uint32_t used = 0;
    MINIFLAC_RESULT res;

    while ((res = miniflac_decode(&decoder, &flac_data[pos], length, &used, temp_samples)) ==
           MINIFLAC_OK) {
        if (first_frame) {
            channels = miniflac_frame_channels(&decoder);
            samplerate = miniflac_frame_sample_rate(&decoder);
            bps = miniflac_frame_bps(&decoder);
            first_frame = false;
        }

        uint16_t block_size = miniflac_frame_block_size(&decoder);
        total_samples += block_size * channels;
        length -= used;
        pos += used;
        miniflac_sync(&decoder, &flac_data[pos], length, &used);
        pos += used;
        length -= used;
    }

    if (channels == 0 || samplerate == 0 || bps == 0 || total_samples == 0) {
        pd_error(x, "[x.play.file~] Invalid FLAC file or decode failed");
        return false;
    }

    const size_t frames = total_samples / channels;
    decoded.allocate(channels, frames, samplerate);
    pos = 0;
    length = file_size;
    size_t current_frame = 0;
    miniflac_init(&decoder, MINIFLAC_CONTAINER_UNKNOWN);
    const t_sample normalization_factor = std::ldexp(1.0, 1 - bps);

    while ((res = miniflac_decode(&decoder, &flac_data[pos], length, &used, temp_samples)) ==
           MINIFLAC_OK) {
        uint16_t block_size = miniflac_frame_block_size(&decoder);
        const size_t count = std::min<size_t>(block_size, frames - current_frame);
        for (int c = 0; c < channels; ++c) {
            t_sample *dst = decoded.channel_ptr(c) + current_frame;
            for (size_t i = 0; i < count; ++i) {
                dst[i] = temp_samples[c][i] * normalization_factor;
            }
        }
        current_frame += count;
        length -= used;
        pos += used;
        miniflac_sync(&decoder, &flac_data[pos], length, &used);
        pos += used;
        length -= used;
    }

    logpost(x, 3, "[x.play.file~] Loaded FLAC: %d channels, %d Hz, %zu frames, %d-bit", channels,
            samplerate, frames, bps);
    return true;
}

#ifdef X_MAR_HAVE_SNDFILE
static bool load_sndfile(t_mar_tilde *x, const char *fullpath, AudioBuffer &decoded,
                         int expected_format, const char *format_name) {
    SF_INFO info{};
    const std::unique_ptr<SNDFILE, decltype(&sf_close)> file(sf_open(fullpath, SFM_READ, &info),
                                                            sf_close);
    const int type = info.format & SF_FORMAT_TYPEMASK;
    const int subtype = info.format & SF_FORMAT_SUBMASK;
    const int expected_type = expected_format & SF_FORMAT_TYPEMASK;
    const int expected_subtype = expected_format & SF_FORMAT_SUBMASK;
    const bool type_matches =
        type == expected_type || (expected_type == SF_FORMAT_WAV && type == SF_FORMAT_WAVEX);
    if (!file || !type_matches || (expected_subtype && subtype != expected_subtype)) {
        return false;
    }

    if (info.channels <= 0 || info.samplerate <= 0 || info.frames <= 0 ||
        static_cast<uint64_t>(info.frames) >
            static_cast<uint64_t>(std::numeric_limits<size_t>::max())) {
        return false;
    }

    const int channels = info.channels;
    const int samplerate = info.samplerate;
    const size_t frames = static_cast<size_t>(info.frames);
    decoded.allocate(channels, frames, samplerate);
#if PD_FLOATSIZE == 64
    constexpr auto read_frames = sf_readf_double;
#else
    constexpr auto read_frames = sf_readf_float;
#endif
    if (channels == 1) {
        if (read_frames(file.get(), decoded.data.data(), info.frames) != info.frames) {
            return false;
        }
    } else {
        constexpr size_t chunk_size = 16384;
        const size_t chunk_frames = std::min(chunk_size, frames);
        std::vector<t_sample> interleaved(chunk_frames * channels);
        for (size_t position = 0; position < frames;) {
            const size_t requested = std::min(chunk_frames, frames - position);
            const auto count = static_cast<sf_count_t>(requested);
            if (read_frames(file.get(), interleaved.data(), count) != count) {
                return false;
            }

            for (int c = 0; c < channels; ++c) {
                t_sample *dst = decoded.channel_ptr(c) + position;
                const t_sample *src = interleaved.data() + c;
                for (size_t i = 0; i < requested; ++i) {
                    dst[i] = src[i * channels];
                }
            }
            position += requested;
        }
    }

    logpost(x, 3, "[x.play.file~] Loaded %s: %d channels, %d Hz, %zu frames", format_name, channels,
            samplerate, frames);
    return true;
}
#else
static bool load_pcm_file(t_mar_tilde *x, const char *fullpath, AudioBuffer &decoded, bool wave) {
    const char *format_name = wave ? "WAV" : "AIFF";
    uint8_t header[12];
    FILE *file = fopen(fullpath, "rb");
    const auto bytes_read = file ? fread(header, 1, sizeof(header), file) : 0;
    if (file) {
        fclose(file);
    }
    const bool valid_header =
        bytes_read == sizeof(header) &&
        (wave ? memcmp(header, "RIFF", 4) == 0 && memcmp(header + 8, "WAVE", 4) == 0
              : memcmp(header, "FORM", 4) == 0 &&
                    (memcmp(header + 8, "AIFF", 4) == 0 || memcmp(header + 8, "AIFC", 4) == 0));
    AudioFile<t_sample> a;
    if (!valid_header || !a.load(fullpath)) {
        pd_error(x, "[x.play.file~] Failed to decode %s file", format_name);
        return false;
    }

    const int channels = a.getNumChannels();
    const int samplerate = a.getSampleRate();
    const int frame_count = a.getNumSamplesPerChannel();
    if (channels <= 0 || samplerate <= 0 || frame_count <= 0 ||
        a.samples.size() != static_cast<size_t>(channels)) {
        pd_error(x, "[x.play.file~] Invalid %s stream metadata", format_name);
        return false;
    }

    const size_t frames = static_cast<size_t>(frame_count);
    for (int channel = 0; channel < channels; ++channel) {
        if (a.samples[static_cast<size_t>(channel)].size() != frames) {
            pd_error(x, "[x.play.file~] Inconsistent %s channel lengths", format_name);
            return false;
        }
    }

    decoded.allocate(channels, frames, samplerate);
    for (int channel = 0; channel < channels; ++channel) {
        const auto &samples = a.samples[static_cast<size_t>(channel)];
        std::copy(samples.begin(), samples.end(), decoded.channel_ptr(channel));
    }

    logpost(x, 3, "[x.play.file~] Loaded %s: %d channels, %d Hz, %zu frames, %d-bit", format_name,
            channels, samplerate, frames, a.getBitDepth());
    return true;
}
#endif

// ─────────────────────────────────────
enum class AudioFormat { Unknown, Wave, Aiff, Mp3, Flac, Vorbis };

static AudioFormat audio_format(const char *filename) {
    const char *ext = strrchr(filename, '.');
    if (!ext) {
        return AudioFormat::Unknown;
    }
    if (!strcasecmp(ext, ".wav")) {
        return AudioFormat::Wave;
    }
    if (!strcasecmp(ext, ".aif") || !strcasecmp(ext, ".aiff")) {
        return AudioFormat::Aiff;
    }
    if (!strcasecmp(ext, ".mp3")) {
        return AudioFormat::Mp3;
    }
    if (!strcasecmp(ext, ".flac")) {
        return AudioFormat::Flac;
    }
    if (!strcasecmp(ext, ".ogg")) {
        return AudioFormat::Vorbis;
    }
    return AudioFormat::Unknown;
}

static bool decode_audio(t_mar_tilde *x, const char *path, AudioFormat format, AudioBuffer &decoded) {
    switch (format) {
        case AudioFormat::Wave:
        case AudioFormat::Aiff: {
            const bool wave = format == AudioFormat::Wave;
#ifdef X_MAR_HAVE_SNDFILE
            const char *name = wave ? "WAV" : "AIFF";
            if (load_sndfile(x, path, decoded, wave ? SF_FORMAT_WAV : SF_FORMAT_AIFF, name)) {
                return true;
            }
            pd_error(x, "[x.play.file~] Failed to decode %s file", name);
            return false;
#else
            return load_pcm_file(x, path, decoded, wave);
#endif
        }
        case AudioFormat::Flac:
#ifdef X_MAR_HAVE_SNDFILE
            if (load_sndfile(x, path, decoded, SF_FORMAT_FLAC, "FLAC")) {
                return true;
            }
#endif
            return load_flac(x, path, decoded);
        case AudioFormat::Vorbis:
#ifdef X_MAR_HAVE_SNDFILE
            if (load_sndfile(x, path, decoded, SF_FORMAT_OGG | SF_FORMAT_VORBIS, "OGG (Vorbis)")) {
                return true;
            }
#endif
            return load_ogg(x, path, decoded);
        case AudioFormat::Mp3:
#ifdef X_MAR_HAVE_SNDFILE_MPEG
            if (load_sndfile(x, path, decoded, SF_FORMAT_MPEG | SF_FORMAT_MPEG_LAYER_III, "MP3")) {
                return true;
            }
#endif
            return load_mp3(x, path, decoded);
        case AudioFormat::Unknown:
            pd_error(x, "[x.play.file~] Supported formats: .mp3, .wav, .aiff, .aif, .ogg, .flac");
            return false;
    }
    return false;
}

static bool mar_tilde_load(t_mar_tilde *x, t_symbol *filename, AudioFormat format) {
    char dirbuf[MAXPDSTRING], *nameptr;
    char fullpath[MAXPDSTRING];

    const int fd = canvas_open(x->canvas, filename->s_name, "", dirbuf, &nameptr, MAXPDSTRING, 1);
    if (fd < 0) {
        pd_error(x, "[x.play.file~]: %s: No such file or directory", filename->s_name);
        return false;
    }
    sys_close(fd);
    snprintf(fullpath, sizeof(fullpath), "%s/%s", dirbuf, nameptr);

#ifndef __EMSCRIPTEN__
    const auto start = std::chrono::steady_clock::now();
#endif

    AudioBuffer decoded;
    try {
        if (!decode_audio(x, fullpath, format, decoded)) {
            return false;
        }
    } catch (const std::exception &error) {
        pd_error(x, "[x.play.file~] Cannot load %s: %s", filename->s_name, error.what());
        return false;
    }

#ifndef __EMSCRIPTEN__
    const auto decoded_at = std::chrono::steady_clock::now();
#endif

    const int target_sr = static_cast<int>(sys_getsr());
    if (x->resample && target_sr > 0 && decoded.samplerate != target_sr) {
        AudioBuffer converted;
        if (resample_audio(decoded, converted, target_sr)) {
            decoded = std::move(converted);
        } else {
            pd_error(x, "[x.play.file~] Resampling failed, using original sample rate");
        }
    }

#ifndef __EMSCRIPTEN__
    const auto finished_at = std::chrono::steady_clock::now();
    const double decode_ms = std::chrono::duration<double, std::milli>(decoded_at - start).count();
    const double resample_ms =
        std::chrono::duration<double, std::milli>(finished_at - decoded_at).count();
    logpost(x, 3, "[x.play.file~] decode %.2f ms, resample %.2f ms, total %.2f ms", decode_ms,
            resample_ms, decode_ms + resample_ms);
#endif

    // Pd runs message handlers between DSP ticks, so the buffer can be swapped here.
    x->audio = std::move(decoded);
    x->current_frame = 0;
    x->playing = false;
    if (x->out_channels > 0 && x->audio.channels != x->out_channels) {
        canvas_update_dsp();
    }
    return true;
}

// ─────────────────────────────────────
static void mar_tilde_open(t_mar_tilde *x, t_symbol *, int argc, t_atom *argv) {
    if (argc < 1 || argv[0].a_type != A_SYMBOL) {
        pd_error(x, "[x.play.file~] open: missing filename");
        return;
    }
    t_symbol *filename = atom_getsymbol(argv);
    mar_tilde_load(x, filename, audio_format(filename->s_name));
}

// ─────────────────────────────────────
static void mar_tilde_array(t_mar_tilde *x, t_symbol *, int argc, t_atom *argv) {
    if (argc != 2 || argv[0].a_type != A_SYMBOL || argv[1].a_type != A_SYMBOL) {
        pd_error(x, "[x.play.file~] array: expected <file> <array>");
        return;
    }

    t_symbol *filename = atom_getsymbol(argv);
    t_symbol *arrayname = atom_getsymbol(argv + 1);
    if (!mar_tilde_load(x, filename, audio_format(filename->s_name))) {
        return;
    }
    const AudioBuffer &buf = x->audio;
    t_garray *pdarray = (t_garray *)pd_findbyclass(arrayname, garray_class);
    if (!pdarray) {
        pd_error(x, "[x.play.file~] array not found");
        return;
    }

    int vecsize;
    t_word *vec;
    size_t total = buf.data.size();
    garray_resize_long(pdarray, total);

    if (!garray_getfloatwords(pdarray, &vecsize, &vec)) {
        pd_error(x, "[x.play.file~] bad array");
        return;
    }

    size_t copy = (total < (size_t)vecsize) ? total : (size_t)vecsize;

    for (size_t i = 0; i < copy; i++) {
        vec[i].w_float = buf.data[i];
    }

    garray_redraw(pdarray);
}

// ─────────────────────────────────────
static void mar_tilde_bang(t_mar_tilde *x) {
    x->playing = 1;
    x->current_frame = 0;
}

// ─────────────────────────────────────
static void mar_tilde_float(t_mar_tilde *x, t_sample f) {
    x->playing = (f != 0);
    x->current_frame = 0;
}

// ─────────────────────────────────────
static void mar_tilde_loop(t_mar_tilde *x, t_floatarg f) {
    x->loop = (f != 0);
}

// ─────────────────────────────────────
static t_int *mar_tilde_perform(t_int *w) {
    t_mar_tilde *x = (t_mar_tilde *)(w[1]);
    t_sample *out = (t_sample *)(w[2]);
    const size_t n = static_cast<size_t>(w[3]);

    const AudioBuffer &buf = x->audio;
    const int channels = x->out_channels;

    if (!x->playing || buf.frames == 0 || buf.channels != channels) {
        std::fill_n(out, channels * n, 0.0f);
        return w + 4;
    }

    size_t frame = x->current_frame;
    size_t out_pos = 0;
    bool finished = false;
    while (out_pos < n) {
        const size_t count = std::min(n - out_pos, buf.frames - frame);
        for (int c = 0; c < channels; ++c) {
            std::memcpy(out + c * n + out_pos, buf.channel_ptr(c) + frame, count * sizeof(t_sample));
        }
        frame += count;
        out_pos += count;

        if (frame == buf.frames) {
            finished = true;
            frame = 0;
            if (!x->loop) {
                x->playing = false;
                for (int c = 0; c < channels; ++c) {
                    std::fill_n(out + c * n + out_pos, n - out_pos, 0.0f);
                }
                break;
            }
        }
    }

    x->current_frame = frame;
    if (finished) {
        clock_delay(x->clock, 0);
    }
    return w + 4;
}

// ─────────────────────────────────────
static void mar_tilde_dsp(t_mar_tilde *x, t_signal **sp) {
    const int ch = std::max(1, x->audio.channels);
    signal_setmultiout(&sp[0], ch);
    x->out_channels = ch;
    dsp_add(mar_tilde_perform, 3, x, sp[0]->s_vec, sp[0]->s_n);
}

// ─────────────────────────────────────
static void mar_tilde_free(t_mar_tilde *x) {
    if (x->clock) {
        clock_free(x->clock);
    }
    x->audio.~AudioBuffer();
}

// ─────────────────────────────────────
static void *mar_tilde_new(t_symbol *, int argc, t_atom *argv) {
    t_mar_tilde *x = (t_mar_tilde *)pd_new(mar_tilde_class);

    // pd_new allocates raw storage and does not run C++ constructors.
    new (&x->audio) AudioBuffer();

    x->playing = false;
    x->loop = false;
    x->current_frame = 0;
    x->out_channels = 0;
    x->canvas = canvas_getcurrent();
    x->clock = clock_new(x, (t_method)mar_clock_bang);
    x->resample = true;

    outlet_new(&x->x_obj, &s_signal);
    x->bang_out = outlet_new(&x->x_obj, &s_bang);

    int i = 0;
    while (i < argc) {
        if (argv[i].a_type == A_SYMBOL) {
            t_symbol *sym = atom_getsymbol(&argv[i]);
            if (strcmp("-loop", sym->s_name) == 0) {
                x->loop = true;
            } else if (strcmp("-nor", sym->s_name) == 0) {
                x->resample = false;
            } else {
                const AudioFormat format = audio_format(sym->s_name);
                if (format != AudioFormat::Unknown) {
                    mar_tilde_load(x, sym, format);
                }
            }
        } else if (argv[i].a_type == A_FLOAT) {
            x->playing = atom_getfloat(&argv[i]) == 1;
        }

        i++;
    }

    return (void *)x;
}

// ─────────────────────────────────────
extern "C" void setup_x0x2eplay0x2efile_tilde(void) {
    mar_tilde_class =
        class_new(gensym("x.play.file~"), (t_newmethod)mar_tilde_new, (t_method)mar_tilde_free,
                  sizeof(t_mar_tilde), CLASS_DEFAULT | CLASS_MULTICHANNEL, A_GIMME, 0);

    class_addmethod(mar_tilde_class, (t_method)mar_tilde_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(mar_tilde_class, (t_method)mar_tilde_open, gensym("open"), A_GIMME, 0);
    class_addmethod(mar_tilde_class, (t_method)mar_tilde_array, gensym("array"), A_GIMME, 0);
    class_addmethod(mar_tilde_class, (t_method)mar_tilde_loop, gensym("loop"), A_FLOAT, 0);
    class_addfloat(mar_tilde_class, (t_method)mar_tilde_float);
    class_addbang(mar_tilde_class, (t_method)mar_tilde_bang);
    logpost(nullptr, 3, "[x.play.file~] version 0.1.0");
}
