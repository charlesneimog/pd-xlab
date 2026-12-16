/* x.pvoc.freeze~ — streaming spectral freeze for Pure Data.
 * Algorithmic reference: Victor Lazzarini, Csound mincer (OOps/pvlock.c,
 * 2009), and Paul Batchelor's Soundpipe port (modules/mincer.c).
 * Puckette-style locking combines corrections from adjacent bins.
 * Laroche–Dolson identity locking preserves analysis phase offsets
 * relative to detected spectral peaks.
 */
#include <m_pd.h>
#include <fftw3.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PVOC_PI 3.14159265358979323846
#define PVOC_MIN_N 64
#define PVOC_MAX_N 32768
#define PVOC_EPS 1e-20f

static t_class *xpvoc_class;

typedef struct _xpvoc {
    t_object obj;
    t_float f;
    int n, hop, bins, history_size;
    int write_pos, filled, hop_count, out_pos;
    int requested, active, first_frame, lock;
    int target_gain, fade_count;
    double sr, gain, gain_step;
    t_float fade_ms;
    float *history, *window, *weight, *ola, *time;
    fftwf_complex *front, *back, *prev, *delta, *spectrum;
    fftwf_plan forward, inverse;
} t_xpvoc;

/* ───────────────────────────────────── */
static void xpvoc_free(t_xpvoc *x) {
    if (x->forward) {
        fftwf_destroy_plan(x->forward);
    }
    if (x->inverse) {
        fftwf_destroy_plan(x->inverse);
    }
    fftwf_free(x->time);
    fftwf_free(x->front);
    fftwf_free(x->back);
    fftwf_free(x->prev);
    fftwf_free(x->delta);
    fftwf_free(x->spectrum);
    free(x->history);
    free(x->window);
    free(x->weight);
    free(x->ola);
}

/* ───────────────────────────────────── */
static void xpvoc_reset(t_xpvoc *x) {
    memset(x->history, 0, (size_t)x->history_size * sizeof(float));
    memset(x->ola, 0, (size_t)x->n * sizeof(float));
    x->write_pos = x->filled = x->hop_count = x->out_pos = 0;
    x->requested = x->active = x->first_frame = 0;
    x->target_gain = x->fade_count = 0;
    x->gain = 0.0;
}

/* ───────────────────────────────────── */
static int xpvoc_alloc(t_xpvoc *x) {
    const int N = x->n, H = x->hop, B = x->bins;
    x->history = calloc((size_t)x->history_size, sizeof(float));
    x->window = calloc((size_t)N, sizeof(float));
    x->weight = calloc((size_t)H, sizeof(float));
    x->ola = calloc((size_t)N, sizeof(float));
    x->time = fftwf_alloc_real(N);
    x->front = fftwf_alloc_complex(B);
    x->back = fftwf_alloc_complex(B);
    x->prev = fftwf_alloc_complex(B);
    x->delta = fftwf_alloc_complex(B);
    x->spectrum = fftwf_alloc_complex(B);
    if (!x->history || !x->window || !x->weight || !x->ola || !x->time || !x->front || !x->back ||
        !x->prev || !x->delta || !x->spectrum) {
        return 0;
    }

    /* Buffered FFTW solvers can allocate scratch space during execution. */
    const unsigned flags = FFTW_ESTIMATE | FFTW_NO_BUFFERING;
    x->forward = fftwf_plan_dft_r2c_1d(N, x->time, x->front, flags);
    x->inverse = fftwf_plan_dft_c2r_1d(N, x->spectrum, x->time, flags);
    if (!x->forward || !x->inverse) {
        return 0;
    }

    /* Periodic Hann for both analysis and synthesis. Normalize by the
       sum of squared windows at each hop phase, plus FFTW's 1/N. */
    for (int i = 0; i < N; ++i) {
        float w = (float)(0.5 - 0.5 * cos(2.0 * PVOC_PI * i / N));
        x->window[i] = w;
        x->weight[i % H] += w * w;
    }
    for (int i = 0; i < H; ++i) {
        x->weight[i] = 1.0f / (N * x->weight[i]);
    }
    xpvoc_reset(x);
    return 1;
}

/* ───────────────────────────────────── */
static void xpvoc_unit(float re, float im, float fallback, float *ur, float *ui) {
    const float mag = hypotf(re, im);
    if (mag > PVOC_EPS && isfinite(mag)) {
        *ur = re / mag;
        *ui = im / mag;
    } else {
        *ur = fallback;
        *ui = 0.0f;
    }
}

/* ───────────────────────────────────── */
static void xpvoc_fade_to(t_xpvoc *x, int target) {
    if (target == x->target_gain) {
        return;
    }
    x->target_gain = target;
    const double samples = ceil(x->fade_ms * 0.001 * x->sr);
    x->fade_count = (int)fmin(samples, INT_MAX);
    if (x->fade_count) {
        x->gain_step = (target - x->gain) / x->fade_count;
    } else {
        x->gain = target;
    }
}

/* ───────────────────────────────────── */
static void xpvoc_analyze(t_xpvoc *x, int pos, fftwf_complex *frame) {
    for (int i = 0; i < x->n; ++i) {
        x->time[i] = x->history[pos] * x->window[i];
        if (++pos == x->history_size) {
            pos = 0;
        }
    }
    fftwf_execute_dft_r2c(x->forward, x->time, frame);
}

/* ───────────────────────────────────── */
static void xpvoc_capture(t_xpvoc *x) {
    /* The oldest sample starts the back frame. The front frame ends at the
       latest recorded sample. */
    const int front_pos = (x->write_pos + x->hop) % x->history_size;
    xpvoc_analyze(x, x->write_pos, x->back);
    xpvoc_analyze(x, front_pos, x->front);
    x->requested = 0;
    x->first_frame = 1;

    if (!x->active) {
        memset(x->ola, 0, (size_t)x->n * sizeof(*x->ola));
        x->out_pos = x->hop_count = 0;
        x->active = 1;
    }
    /* On recapture, the existing overlap fades under the new frames. */
    xpvoc_fade_to(x, 1);
}

/* ───────────────────────────────────── */
static void xpvoc_propagate(t_xpvoc *x) {
    const int last = x->bins - 1;
    for (int k = 0; k <= last; ++k) {
        float re, im;
        xpvoc_unit(x->prev[k][0], x->prev[k][1], 0.0f, &re, &im);
        /* Unit synthesis phase times the conjugated back-frame coefficient. */
        x->delta[k][0] = re * x->back[k][0] + im * x->back[k][1];
        x->delta[k][1] = im * x->back[k][0] - re * x->back[k][1];
    }
    for (int k = 0; k <= last; ++k) {
        float re = x->delta[k][0];
        float im = x->delta[k][1];
        if (x->lock) {
            if (k > 0) {
                re += x->delta[k - 1][0];
                im += x->delta[k - 1][1];
            }
            if (k < last) {
                re += x->delta[k + 1][0];
                im += x->delta[k + 1][1];
            }
        }
        if (k == 0 || k == last) {
            im = 0.0f; /* DC and Nyquist are real. */
        }
        xpvoc_unit(re, im, 1.0f, &re, &im);
        x->prev[k][0] = x->front[k][0] * re - x->front[k][1] * im;
        x->prev[k][1] = x->front[k][0] * im + x->front[k][1] * re;
    }
}

/* ───────────────────────────────────── */
static void xpvoc_synthesize(t_xpvoc *x) {
    const size_t spectrum_bytes = (size_t)x->bins * sizeof(*x->prev);
    if (x->first_frame) {
        memcpy(x->prev, x->front, spectrum_bytes);
        x->first_frame = 0;
    } else {
        xpvoc_propagate(x);
    }
    /* The inverse FFT can overwrite its input. Keep the propagated phase. */
    memcpy(x->spectrum, x->prev, spectrum_bytes);
    fftwf_execute(x->inverse);

    int pos = x->out_pos;
    for (int i = 0; i < x->n; ++i) {
        x->ola[pos] += x->time[i] * x->window[i];
        if (++pos == x->n) {
            pos = 0;
        }
    }
}

/* ───────────────────────────────────── */
static t_int *xpvoc_perform(t_int *w) {
    t_xpvoc *x = (t_xpvoc *)w[1];
    const t_sample *in = (const t_sample *)w[2];
    t_sample *out = (t_sample *)w[3];
    const int count = (int)w[4];

    for (int i = 0; i < count; ++i) {
        if (x->requested && x->filled == x->history_size) {
            xpvoc_capture(x);
        }
        const t_sample sample = in[i];
        x->history[x->write_pos] = sample >= -FLT_MAX && sample <= FLT_MAX ? (float)sample : 0.0f;
        if (++x->write_pos == x->history_size) {
            x->write_pos = 0;
        }
        if (x->filled < x->history_size) {
            ++x->filled;
        }

        if (!x->active) {
            out[i] = 0;
            continue;
        }
        if (x->fade_count > 0) {
            --x->fade_count;
            x->gain = x->fade_count > 0 ? x->gain + x->gain_step : x->target_gain;
        }
        if (!x->target_gain && x->gain == 0.0) {
            x->active = 0;
            out[i] = 0;
            continue;
        }

        if (x->hop_count == 0) {
            xpvoc_synthesize(x);
            x->hop_count = x->hop;
        }
        const float normalization = x->weight[x->hop - x->hop_count];
        out[i] = (t_sample)(x->ola[x->out_pos] * normalization * x->gain);
        x->ola[x->out_pos] = 0.0f;
        if (++x->out_pos == x->n) {
            x->out_pos = 0;
        }
        --x->hop_count;
    }
    return w + 5;
}

/* ───────────────────────────────────── */
static void xpvoc_dsp(t_xpvoc *x, t_signal **sp) {
    x->sr = sp[0]->s_sr;
    dsp_add(xpvoc_perform, 4, x, sp[0]->s_vec, sp[1]->s_vec, sp[0]->s_n);
}

/* ───────────────────────────────────── */
static void xpvoc_freeze(t_xpvoc *x, t_floatarg enabled) {
    if (enabled == 1) {
        x->requested = 1;
    } else if (enabled == 0) {
        x->requested = 0;
        xpvoc_fade_to(x, 0);
    } else {
        pd_error(x, "[x.pvoc.freeze~] freeze expects 0 or 1");
    }
}

/* ───────────────────────────────────── */
static void xpvoc_lock(t_xpvoc *x, t_floatarg enabled) {
    if (enabled != 0 && enabled != 1) {
        pd_error(x, "[x.pvoc.freeze~] lock expects 0 or 1");
        return;
    }
    x->lock = (int)enabled;
}

/* ───────────────────────────────────── */
static void xpvoc_fade(t_xpvoc *x, t_floatarg milliseconds) {
    if (!isfinite(milliseconds) || milliseconds < 0) {
        pd_error(x, "[x.pvoc.freeze~] fade expects a finite nonnegative duration in milliseconds");
        return;
    }
    x->fade_ms = milliseconds;
}

/* ───────────────────────────────────── */
static int xpvoc_power_of_two(t_float value, int min, int max) {
    if (!(value >= min && value <= max)) {
        return 0;
    }
    const int n = (int)value;
    return value == n && !(n & (n - 1)) ? n : 0;
}

/* ───────────────────────────────────── */
static void *xpvoc_new(t_symbol *s, int argc, t_atom *argv) {
    (void)s;
    if (argc > 2) {
        pd_error(NULL, "[x.pvoc.freeze~] expected up to two arguments (FFT size and overlap)");
        return NULL;
    }
    const int n = xpvoc_power_of_two(argc > 0 ? atom_getfloat(argv) : 4096, PVOC_MIN_N, PVOC_MAX_N);
    if (!n) {
        pd_error(NULL, "[x.pvoc.freeze~] FFT size must be a power of two from %d to %d", PVOC_MIN_N,
                 PVOC_MAX_N);
        return NULL;
    }
    const int overlap = xpvoc_power_of_two(argc > 1 ? atom_getfloat(argv + 1) : 4, 2, n);
    if (!overlap) {
        pd_error(NULL, "[x.pvoc.freeze~] overlap must be a power of two from 2 to %d", n);
        return NULL;
    }

    t_xpvoc *x = (t_xpvoc *)pd_new(xpvoc_class);
    x->f = 0;
    x->n = n;
    x->hop = n / overlap;
    x->history_size = n + x->hop;
    x->bins = n / 2 + 1;
    x->lock = 1;
    x->sr = 0;
    x->fade_ms = 20;
    x->forward = x->inverse = NULL;
    if (!xpvoc_alloc(x)) {
        pd_error(x, "[x.pvoc.freeze~] could not allocate or plan the FFT buffers");
        pd_free(&x->obj.ob_pd);
        return NULL;
    }

    outlet_new(&x->obj, &s_signal);
    return x;
}

/* ───────────────────────────────────── */
void setup_x0x2epvoc0x2efreeze_tilde(void) {
    xpvoc_class = class_new(gensym("x.pvoc.freeze~"), (t_newmethod)xpvoc_new, (t_method)xpvoc_free,
                            sizeof(t_xpvoc), CLASS_DEFAULT, A_GIMME, 0);
    CLASS_MAINSIGNALIN(xpvoc_class, t_xpvoc, f);
    class_addmethod(xpvoc_class, (t_method)xpvoc_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(xpvoc_class, (t_method)xpvoc_freeze, gensym("freeze"), A_FLOAT, 0);
    class_addmethod(xpvoc_class, (t_method)xpvoc_lock, gensym("lock"), A_FLOAT, 0);
    class_addmethod(xpvoc_class, (t_method)xpvoc_fade, gensym("fade"), A_FLOAT, 0);
    class_addmethod(xpvoc_class, (t_method)xpvoc_reset, gensym("clear"), 0);
}
