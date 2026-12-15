#include "m_pd.h"
#include <fftw3.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* vb.freezer~ by Volker Boehm, 2011, version 1.1.2.
 * Pure Data port: mono garray, pthread worker and Pd clock.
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
    float *ringbuf, *wind;
    float *in, *out;
    fftwf_complex *spec;
    fftwf_plan pIN, pOUT;
    float thresh, bgain, fgain;

    /* The worker owns the FFT workspace until it signals completion. */
    pthread_t thread;
    atomic_int done;
    int busy;
    float job_thresh, job_bgain, job_fgain;
    t_symbol *job_bufname;
    uint32_t rng;
} t_xvb_freeze_class;

// ─────────────────────────────────────
/* Serialize FFTW planning/destruction between instances of this external. */
static pthread_mutex_t planner_mutex = PTHREAD_MUTEX_INITIALIZER;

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
    pthread_mutex_lock(&planner_mutex);
    if (x->pIN) {
        fftwf_destroy_plan(x->pIN);
    }
    if (x->pOUT) {
        fftwf_destroy_plan(x->pOUT);
    }
    pthread_mutex_unlock(&planner_mutex);
    fftwf_free(x->in);
    fftwf_free(x->out);
    fftwf_free(x->spec);
    x->pIN = x->pOUT = NULL;
    x->in = x->out = NULL;
    x->spec = NULL;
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
    if (n == x->n && x->pIN && x->pOUT) {
        return 1;
    }

    freeFFT(x);
    x->in = fftwf_malloc((size_t)n * sizeof(*x->in));
    x->out = fftwf_malloc((size_t)n * sizeof(*x->out));
    x->spec = fftwf_malloc((size_t)(n / 2 + 1) * sizeof(*x->spec));
    if (!x->in || !x->out || !x->spec) {
        goto fail;
    }

    pthread_mutex_lock(&planner_mutex);
    x->pIN = fftwf_plan_dft_r2c_1d(n, x->in, x->spec, FFTW_ESTIMATE);
    x->pOUT = fftwf_plan_dft_c2r_1d(n, x->spec, x->out, FFTW_ESTIMATE);
    pthread_mutex_unlock(&planner_mutex);
    if (!x->pIN || !x->pOUT) {
        goto fail;
    }
    x->n = n;
    return 1;

fail:
    freeFFT(x);
    pd_error(x, "vb.freezer~: could not allocate FFT workspace");
    return 0;
}

// ─────────────────────────────────────
static int allocRecMem(t_xvb_freeze_class *x, double sr) {
    double samples = x->rec_ms * .001 * sr;
    int n = samples < 2000 ? 2000 : (samples > MAXFFTSIZE ? MAXFFTSIZE : (int)samples);
    if (n == x->nrec && x->ringbuf && x->wind) {
        x->sr = sr;
        return 1;
    }
    float *ring = (float *)calloc((size_t)n, sizeof(*ring));
    float *wind = (float *)malloc((size_t)n * sizeof(*wind));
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
/* Worker thread: only private buffers, FFTW and atomic completion flag. */
static void *do_freeze(void *arg) {
    t_xvb_freeze_class *x = (t_xvb_freeze_class *)arg;
    int n = x->n;
    int last = (n - 1) / 2;
    fftwf_complex *spec = x->spec;

    fftwf_execute(x->pIN);
    for (int i = 1; i <= last; ++i) {
        float re = spec[i][0], im = spec[i][1];
        float mag = sqrtf(re * re + im * im);
        float rnd = getRand(x) * MY_PI;
        if (mag < x->job_thresh) {
            mag = 0;
        }
        spec[i][0] = mag * fastCosine(rnd);
        spec[i][1] = mag * fastSine(rnd);
    }
    spec[0][0] = spec[0][1] = 0;
    if (!(n & 1)) {
        spec[n / 2][0] = spec[n / 2][1] = 0;
    }
    fftwf_execute(x->pOUT);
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

    int frames;
    t_word *vec;
    t_garray *a = get_array(x, x->job_bufname, &frames, &vec);
    int n = x->n;
    if (a) {
        int count = frames < n ? frames : n;
        float scale = 1.f / n;
        for (int i = 0; i < count; ++i) {
            vec[i].w_float = vec[i].w_float * x->job_bgain + x->out[i] * scale * x->job_fgain;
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
    memset(x->in, 0, (size_t)x->n * sizeof(*x->in));
    int index = x->index;
    for (int i = 0; i < x->nrec; ++i) {
        x->in[i] = x->wind[i] * x->ringbuf[index];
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
    memset(x->in, 0, (size_t)x->n * sizeof(*x->in));
    int count = frames < x->n ? frames : x->n;
    for (int i = 0; i < count; ++i) {
        x->in[i] = vec[i].w_float;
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
        x->ringbuf[index] = (float)*in++;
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
