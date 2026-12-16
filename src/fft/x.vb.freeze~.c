#include "m_pd.h"
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* vb.freezer~ by Volker Boehm, 2011, version 1.1.2.
 * Pure Data port: mono garray, native Pd real FFT, pthread worker and Pd clock.
 */
#define MAXFFTSIZE 16777216
#define MY_PI 3.14159265f
#define VERSION "1.1.2"

static t_class *xvb_freeze_class;

typedef struct _xvb_freeze_class {
    t_object l_obj;
    t_float x_f;
    t_symbol *bufname;
    t_outlet *outA, *outB;
    t_clock *clock;

    int n, nrec, index;
    double rec_ms, sr;
    t_sample *ringbuf, *wind;
    t_sample *fft;
    float thresh, bgain, fgain;

    /* Only phase randomization runs in the worker. Pd FFT calls run on
       the scheduler because the backend may use shared workspaces. */
    pthread_t thread;
    atomic_int done;
    int busy;
    float job_thresh, job_bgain, job_fgain;
    t_symbol *job_bufname;
    uint32_t rng;
} t_xvb_freeze_class;

// ─────────────────────────────────────
static float clamp_gain(float f) {
    return f > 1.f ? 1.f : (f > 0.f ? f : 0.f);
}

// ─────────────────────────────────────
static float getRand(t_xvb_freeze_class *x) {
    uint32_t r = x->rng;
    r ^= r << 13;
    r ^= r >> 17;
    r ^= r << 5;
    x->rng = r;
    return (float)(r >> 8) * (2.f / 16777215.f) - 1.f;
}

// ─────────────────────────────────────
/* Original approximate trigonometric functions, input in [-pi, pi]. */
static float fastSine(float x) {
    return 1.27323954f * x - .405284735f * x * fabsf(x);
}

// ─────────────────────────────────────
static float fastCosine(float x) {
    x += MY_PI * .5f;
    if (x > MY_PI) {
        x -= 2.f * MY_PI;
    }
    return fastSine(x);
}

// ─────────────────────────────────────
/* All Pd API calls, including garray access, stay on Pd's scheduler. */
static t_garray *get_array(t_xvb_freeze_class *x, t_symbol *name, int *frames, t_word **vec) {
    t_garray *a;
    if (!name || name == &s_ || !(a = (t_garray *)pd_findbyclass(name, garray_class))) {
        pd_error(x, "vb.freezer~: no such array '%s'", name ? name->s_name : "");
        return NULL;
    }
    if (!garray_getfloatwords(a, frames, vec)) {
        pd_error(x, "vb.freezer~: bad array template");
        return NULL;
    }
    return a;
}

// ─────────────────────────────────────
static void freeFFT(t_xvb_freeze_class *x) {
    free(x->fft);
    x->fft = NULL;
    x->n = 0;
}

// ─────────────────────────────────────
static int allocMem(t_xvb_freeze_class *x, int n) {
    if (n < x->nrec) {
        n = x->nrec;
    }
    if (n > MAXFFTSIZE) {
        n = MAXFFTSIZE;
    }

    /* Pd's native FFT requires a power-of-two size (minimum 4). */
    int size = 4;
    while (size < n) {
        size <<= 1;
    }
    if (size == x->n && x->fft) {
        return 1;
    }

    t_sample *fft = realloc(x->fft, (size_t)size * sizeof(*fft));
    if (!fft) {
        pd_error(x, "vb.freezer~: could not allocate FFT workspace");
        return 0;
    }
    x->fft = fft;
    x->n = size;
    return 1;
}

// ─────────────────────────────────────
static int allocRecMem(t_xvb_freeze_class *x, double sr) {
    double samples = x->rec_ms * .001 * sr;
    int n = samples < 2000 ? 2000 : (samples > MAXFFTSIZE ? MAXFFTSIZE : (int)samples);
    if (n == x->nrec && x->ringbuf && x->wind) {
        x->sr = sr;
        return 1;
    }
    t_sample *ring = calloc((size_t)n, sizeof(*ring));
    t_sample *wind = malloc((size_t)n * sizeof(*wind));
    if (!ring || !wind) {
        free(ring);
        free(wind);
        pd_error(x, "vb.freezer~: could not allocate recording buffer");
        return 0;
    }
    for (int i = 0; i < n; ++i) {
        int d = i < n - 1 - i ? i : n - 1 - i;
        wind[i] = d < 1000 ? d * .001f : 1.f;
    }
    free(x->ringbuf);
    free(x->wind);
    x->ringbuf = ring;
    x->wind = wind;
    x->nrec = n;
    x->sr = sr;
    x->index = 0;
    return 1;
}

// ─────────────────────────────────────
static void vbfreeze_info(t_xvb_freeze_class *x) {
    post("vb.freezer~: FFT size: %d, recording size: %d, array: %s", x->n, x->nrec,
         x->bufname->s_name);
}

// ─────────────────────────────────────
static void vbfreeze_bgain(t_xvb_freeze_class *x, t_floatarg f) {
    x->bgain = clamp_gain(f);
}

// ─────────────────────────────────────
static void vbfreeze_fgain(t_xvb_freeze_class *x, t_floatarg f) {
    x->fgain = clamp_gain(f);
}

// ─────────────────────────────────────
static void vbfreeze_thresh(t_xvb_freeze_class *x, t_floatarg f) {
    x->thresh = f > 0 ? f : 0;
}

// ─────────────────────────────────────
static void vbfreeze_setBuf(t_xvb_freeze_class *x, t_symbol *s) {
    if (x->busy) {
        pd_error(x, "vb.freezer~: busy");
        return;
    }
    x->bufname = s;
    /* Resolve lazily: the array may be created after this object. */
}

// ─────────────────────────────────────
static void vbfreeze_clear(t_xvb_freeze_class *x) {
    int frames;
    t_word *vec;
    if (x->busy) {
        pd_error(x, "vb.freezer~: busy");
        return;
    }
    t_garray *a = get_array(x, x->bufname, &frames, &vec);
    if (!a) {
        return;
    }
    for (int i = 0; i < frames; ++i) {
        vec[i].w_float = 0;
    }
    garray_redraw(a);
}

// ─────────────────────────────────────
/* Worker thread: only private buffers and atomic completion flag.
   Pd's packed real FFT stores Re[k] at k and -Im[k] at N-k. */
static void *do_freeze(void *arg) {
    t_xvb_freeze_class *x = (t_xvb_freeze_class *)arg;
    int n = x->n;
    t_sample *fft = x->fft;

    for (int i = 1; i < n / 2; ++i) {
        t_sample re = fft[i];
        t_sample im = -fft[n - i];
        t_sample mag = (t_sample)sqrt((double)re * re + (double)im * im);
        float rnd = getRand(x) * MY_PI;

        if (mag < x->job_thresh) {
            mag = 0;
        }
        fft[i] = mag * fastCosine(rnd);
        fft[n - i] = -mag * fastSine(rnd);
    }

    /* DC and Nyquist must be purely real; remove both as before. */
    fft[0] = 0;
    fft[n / 2] = 0;

    atomic_store_explicit(&x->done, 1, memory_order_release);
    return NULL;
}

// ─────────────────────────────────────
static void output_info(t_xvb_freeze_class *x) {
    if (!x->busy) {
        return;
    }
    if (!atomic_load_explicit(&x->done, memory_order_acquire)) {
        clock_delay(x->clock, 5);
        return;
    }
    pthread_join(x->thread, NULL);

    /* Pd's inverse real FFT is unnormalized and operates in place. */
    mayer_realifft(x->n, x->fft);

    int frames;
    t_word *vec;
    t_garray *a = get_array(x, x->job_bufname, &frames, &vec);
    int n = x->n;
    if (a) {
        int count = frames < n ? frames : n;
        t_sample scale = (t_sample)1 / n;
        for (int i = 0; i < count; ++i) {
            vec[i].w_float = vec[i].w_float * x->job_bgain + x->fft[i] * scale * x->job_fgain;
        }
        garray_redraw(a);
    }
    x->busy = 0;
    if (!a) {
        return;
    }
    /* Right-to-left outlet order, matching the Max original. */
    outlet_bang(x->outB);
    outlet_float(x->outA, (t_float)n);
}

// ─────────────────────────────────────
static void start_thread(t_xvb_freeze_class *x) {
    /* Transform on Pd's scheduler, not on the worker. */
    mayer_realfft(x->n, x->fft);

    x->job_bufname = x->bufname;
    x->job_thresh = x->thresh;
    x->job_bgain = x->bgain;
    x->job_fgain = x->fgain;
    atomic_store_explicit(&x->done, 0, memory_order_relaxed);
    x->busy = 1;
    if (pthread_create(&x->thread, NULL, do_freeze, x)) {
        x->busy = 0;
        pd_error(x, "vb.freezer~: could not start worker thread");
        return;
    }
    clock_delay(x->clock, 5);
}

// ─────────────────────────────────────
/* Bang freezes the most recent recording, oldest sample first. */
static void vbfreeze_bang(t_xvb_freeze_class *x) {
    int frames;
    t_word *vec;
    if (x->busy) {
        pd_error(x, "vb.freezer~: busy");
        return;
    }
    if (!x->ringbuf || !get_array(x, x->bufname, &frames, &vec)) {
        return;
    }
    if (!allocMem(x, frames)) {
        return;
    }
    memset(x->fft, 0, (size_t)x->n * sizeof(*x->fft));
    int index = x->index;
    for (int i = 0; i < x->nrec; ++i) {
        x->fft[i] = x->wind[i] * x->ringbuf[index];
        if (++index == x->nrec) {
            index = 0;
        }
    }
    start_thread(x);
}

// ─────────────────────────────────────
/* freeze_buf freezes the complete mono Pd array without a window. */
static void vbfreeze_freezeBuf(t_xvb_freeze_class *x) {
    int frames;
    t_word *vec;
    if (x->busy) {
        pd_error(x, "vb.freezer~: busy");
        return;
    }
    if (!get_array(x, x->bufname, &frames, &vec)) {
        return;
    }
    if (!allocMem(x, frames)) {
        return;
    }
    memset(x->fft, 0, (size_t)x->n * sizeof(*x->fft));
    int count = frames < x->n ? frames : x->n;
    for (int i = 0; i < count; ++i) {
        x->fft[i] = vec[i].w_float;
    }
    start_thread(x);
}

// ─────────────────────────────────────
static t_int *vbfreeze_perform(t_int *w) {
    t_xvb_freeze_class *x = (t_xvb_freeze_class *)w[1];
    const t_sample *in = (const t_sample *)w[2];
    int n = (int)w[3];
    int index = x->index;
    while (n--) {
        x->ringbuf[index] = *in++;
        if (++index == x->nrec) {
            index = 0;
        }
    }
    x->index = index;
    return w + 4;
}

// ─────────────────────────────────────
static void vbfreeze_dsp(t_xvb_freeze_class *x, t_signal **sp) {
    if (!allocRecMem(x, sp[0]->s_sr)) {
        return;
    }
    dsp_add(vbfreeze_perform, 3, x, sp[0]->s_vec, (t_int)sp[0]->s_n);
}

// ─────────────────────────────────────
static void vbfreeze_free(t_xvb_freeze_class *x) {
    if (x->clock) {
        clock_unset(x->clock);
    }
    if (x->busy) {
        pthread_join(x->thread, NULL);
    }
    if (x->clock) {
        clock_free(x->clock);
    }
    freeFFT(x);
    free(x->ringbuf);
    free(x->wind);
}

// ─────────────────────────────────────
static void *vbfreeze_new(t_symbol *s, t_floatarg rec_ms) {
    t_xvb_freeze_class *x = (t_xvb_freeze_class *)pd_new(xvb_freeze_class);
    x->bufname = s;
    x->clock = NULL;
    x->fft = NULL;
    x->ringbuf = x->wind = NULL;
    x->n = x->nrec = x->index = x->busy = 0;
    x->thresh = 0;
    x->rec_ms = isfinite(rec_ms) && rec_ms > 0 ? rec_ms : 250.;
    x->bgain = x->fgain = 1.f;
    x->rng = (uint32_t)(uintptr_t)x ^ UINT32_C(0x9e3779b9);
    if (!x->rng) {
        x->rng = 1;
    }
    atomic_init(&x->done, 0);
    double sr = sys_getsr();
    if (!allocRecMem(x, sr > 0 ? sr : 44100.)) {
        pd_free((t_pd *)x);
        return NULL;
    }
    x->outA = outlet_new(&x->l_obj, &s_float);
    x->outB = outlet_new(&x->l_obj, &s_bang);
    x->clock = clock_new(x, (t_method)output_info);
    return x;
}

// ─────────────────────────────────────
/* Pd encodes the dot in an external filename as 0x2e. */
void setup_x0x2evb0x2efreeze_tilde(void) {
    t_class *c =
        class_new(gensym("x.vb.freeze~"), (t_newmethod)vbfreeze_new, (t_method)vbfreeze_free,
                  sizeof(t_xvb_freeze_class), CLASS_DEFAULT, A_DEFSYM, A_DEFFLOAT, 0);
    CLASS_MAINSIGNALIN(c, t_xvb_freeze_class, x_f);
    class_addmethod(c, (t_method)vbfreeze_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(c, (t_method)vbfreeze_setBuf, gensym("set"), A_SYMBOL, 0);
    class_addmethod(c, (t_method)vbfreeze_thresh, gensym("thresh"), A_FLOAT, 0);
    class_addmethod(c, (t_method)vbfreeze_bgain, gensym("bgain"), A_FLOAT, 0);
    class_addmethod(c, (t_method)vbfreeze_fgain, gensym("fgain"), A_FLOAT, 0);
    class_addmethod(c, (t_method)vbfreeze_freezeBuf, gensym("freeze_buf"), A_NULL, 0);
    class_addmethod(c, (t_method)vbfreeze_clear, gensym("clear"), A_NULL, 0);
    class_addmethod(c, (t_method)vbfreeze_info, gensym("info"), A_NULL, 0);
    class_addbang(c, vbfreeze_bang);
    xvb_freeze_class = c;
}
