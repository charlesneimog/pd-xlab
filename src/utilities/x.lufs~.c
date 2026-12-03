#include <m_pd.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define LUFS_WINDOW_MS 400.0
#define LUFS_DEFAULT_INTERVAL_MS 40.0
#define LUFS_FLOOR (-100.0)

static t_class *lufs_class;

typedef struct _lufs_biquad {
    double b[3];
    double a[3];
} t_lufs_biquad;

typedef struct _lufs_filter_state {
    double x1, x2;
    double y1, y2;
} t_lufs_filter_state;

typedef struct _lufs_channel {
    t_lufs_filter_state s1;
    t_lufs_filter_state s2;
    double energy;
    double measurement;
} t_lufs_channel;

typedef struct _lufs {
    t_object obj;
    t_float f;

    t_outlet *out_lufs;
    t_outlet *out_channels;
    t_clock *clock;

    t_lufs_biquad stage1;
    t_lufs_biquad stage2;

    t_lufs_channel *channels;
    double *history;

    int nchannels;
    double sr;

    size_t window;
    size_t position;
    size_t filled;
    size_t period;
    size_t elapsed;

    double interval_ms;
    int ready;
} t_lufs;

// ╭─────────────────────────────────────╮
// │            K-weighting              │
// ╰─────────────────────────────────────╯

// ITU-R BS.1770 reference coefficients at 48 kHz.
static const double lufs_48k_b1[3] = {
    1.53512485958697, -2.69169618940638, 1.19839281085285
};
static const double lufs_48k_a1[3] = {
    1.0, -1.69065929318241, 0.73248077421585
};
static const double lufs_48k_b2[3] = {
    1.0, -2.0, 1.0
};
static const double lufs_48k_a2[3] = {
    1.0, -1.99004745483398, 0.99007225036621
};

// Adapt the reference biquad to the current sample rate.
// Equivalent to the supplied MIR::InitITURFilters().
static void lufs_init_filter(t_lufs_biquad *filter,
                            const double *b, const double *a, double sr) {
    double denominator = a[2] - a[1] + 1.0;

    double k_over_q = (2.0 - 2.0 * a[2]) / denominator;
    double k = sqrt((a[1] + a[2] + 1.0) / denominator);
    double q = k / k_over_q;

    double vb = (b[0] - b[2]) / (1.0 - a[2]);
    double vh = (b[0] - b[1] + b[2]) / denominator;
    double vl = (b[0] + b[1] + b[2]) /
                (a[1] + a[2] + 1.0);

    double knew = tan(atan(k) * 48000.0 / sr);
    double k2 = knew * knew;
    double kq = knew / q;
    double factor = 1.0 / (1.0 + kq + k2);

    filter->b[0] = (vh + vb * kq + vl * k2) * factor;
    filter->b[1] = 2.0 * (vl * k2 - vh) * factor;
    filter->b[2] = (vh - vb * kq + vl * k2) * factor;

    filter->a[0] = 1.0;
    filter->a[1] = 2.0 * (k2 - 1.0) * factor;
    filter->a[2] = (1.0 - kq + k2) * factor;
}

// ─────────────────────────────────────
static inline double lufs_filter(const t_lufs_biquad *filter,
                                 t_lufs_filter_state *state, double input) {
    double output = filter->b[0] * input
                  + filter->b[1] * state->x1
                  + filter->b[2] * state->x2
                  - filter->a[1] * state->y1
                  - filter->a[2] * state->y2;

    state->x2 = state->x1;
    state->x1 = input;
    state->y2 = state->y1;
    state->y1 = output;

    return output;
}

// ─────────────────────────────────────
static void lufs_flush_denormals(t_lufs_filter_state *state) {
    if (fabs(state->x1) < 1e-20) state->x1 = 0.0;
    if (fabs(state->x2) < 1e-20) state->x2 = 0.0;
    if (fabs(state->y1) < 1e-20) state->y1 = 0.0;
    if (fabs(state->y2) < 1e-20) state->y2 = 0.0;
}

// ╭─────────────────────────────────────╮
// │               Methods               │
// ╰─────────────────────────────────────╯

static void lufs_tick(t_lufs *x) {
    // Send the number of channels before the index/value pairs.
    outlet_float(x->out_channels, (t_float)x->nchannels);

    if (!x->ready)
        return;

    for (int ch = 0; ch < x->nchannels; ++ch) {
        double mean_square = x->channels[ch].measurement;
        double value = LUFS_FLOOR;

        if (isfinite(mean_square) && mean_square > 0.0) {
            value = -0.691 + 10.0 * log10(mean_square);

            if (value < LUFS_FLOOR)
                value = LUFS_FLOOR;
        }

        t_atom atoms[2];
        SETFLOAT(&atoms[0], (t_float)ch);
        SETFLOAT(&atoms[1], (t_float)value);

        outlet_list(x->out_lufs, &s_list, 2, atoms);
    }
}

// ─────────────────────────────────────
static void lufs_interval(t_lufs *x, t_floatarg ms) {
    if (!isfinite(ms) || ms <= 0.0) {
        pd_error(x, "[x.lufs~] interval must be greater than zero");
        return;
    }

    double interval = ms;
    if (interval < 1.0) interval = 1.0;
    if (interval > 60000.0) interval = 60000.0;

    x->interval_ms = interval;

    if (x->sr > 0.0) {
        x->period = (size_t)fmax(1.0, round(x->sr * interval / 1000.0));
        x->elapsed = 0;
    }
}

// ─────────────────────────────────────
static void lufs_reset(t_lufs *x) {
    clock_unset(x->clock);

    if (x->channels) {
        memset(x->channels, 0,
               (size_t)x->nchannels * sizeof(*x->channels));
    }

    if (x->history) {
        memset(x->history, 0,
               (size_t)x->nchannels * x->window * sizeof(*x->history));
    }

    x->position = 0;
    x->filled = 0;
    x->elapsed = 0;
    x->ready = 0;
}

// ─────────────────────────────────────
static void lufs_free_buffers(t_lufs *x) {
    free(x->channels);
    free(x->history);

    x->channels = NULL;
    x->history = NULL;
    x->nchannels = 0;
    x->window = 0;
    x->sr = 0.0;
    x->ready = 0;
}

// ╭─────────────────────────────────────╮
// │                 DSP                 │
// ╰─────────────────────────────────────╯

static t_int *lufs_perform(t_int *w) {
    t_lufs *x = (t_lufs *)w[1];
    const t_sample *in = (const t_sample *)w[2];
    int n = (int)w[3];

    // Pd multichannel samples are planar:
    // channel 0 [n samples], channel 1 [n samples], ...
    for (int ch = 0; ch < x->nchannels; ++ch) {
        t_lufs_channel *channel = &x->channels[ch];

        const t_sample *input = in + (size_t)ch * (size_t)n;
        double *history = x->history + (size_t)ch * x->window;

        size_t position = x->position;
        double energy = channel->energy;

        for (int i = 0; i < n; ++i) {
            double sample = input[i];

            if (!isfinite(sample))
                sample = 0.0;

            double s1 = lufs_filter(&x->stage1, &channel->s1, sample);
            double s2 = lufs_filter(&x->stage2, &channel->s2, s1);
            double square = s2 * s2;

            if (!isfinite(square)) {
                memset(&channel->s1, 0, sizeof(channel->s1));
                memset(&channel->s2, 0, sizeof(channel->s2));
                square = 0.0;
            }

            // Exact sliding rectangular window of K-weighted energy.
            energy += square - history[position];
            history[position] = square;

            if (++position == x->window)
                position = 0;
        }

        channel->energy = fmax(0.0, energy);

        lufs_flush_denormals(&channel->s1);
        lufs_flush_denormals(&channel->s2);
    }

    x->position = (x->position + (size_t)n) % x->window;

    if (x->filled < x->window) {
        size_t remaining = x->window - x->filled;
        x->filled += (size_t)n < remaining ? (size_t)n : remaining;
    }

    // Wait for a complete 400 ms window, then report every interval.
    x->elapsed += (size_t)n;

    if (x->filled == x->window &&
        (!x->ready || x->elapsed >= x->period)) {

        for (int ch = 0; ch < x->nchannels; ++ch) {
            x->channels[ch].measurement =
                x->channels[ch].energy / (double)x->window;
        }

        x->elapsed %= x->period;
        x->ready = 1;

        // No outlet calls from the DSP perform routine.
        clock_delay(x->clock, 0);
    }

    return w + 4;
}

// ─────────────────────────────────────
static void lufs_dsp(t_lufs *x, t_signal **sp) {
    int nchannels = sp[0]->s_nchans;
    int n = sp[0]->s_n;
    double sr = sp[0]->s_sr;

    clock_unset(x->clock);

    if (nchannels < 1 || n < 1 || !isfinite(sr) ||
        sr < 4000.0 || sr > 1000000.0) {
        pd_error(x, "[x.lufs~] invalid DSP configuration");
        lufs_free_buffers(x);
        clock_delay(x->clock, 0);
        return;
    }

    size_t window = (size_t)round(sr * LUFS_WINDOW_MS / 1000.0);

    // Allocate only during DSP graph construction, never in perform().
    if (x->nchannels != nchannels || x->sr != sr ||
        !x->channels || !x->history) {
        lufs_free_buffers(x);

        if ((size_t)nchannels > SIZE_MAX / window / sizeof(double) ||
            (size_t)nchannels > SIZE_MAX / sizeof(t_lufs_channel)) {
            pd_error(x, "[x.lufs~] channel buffer size overflow");
            clock_delay(x->clock, 0);
            return;
        }

        x->channels = calloc((size_t)nchannels, sizeof(t_lufs_channel));
        x->history = calloc((size_t)nchannels * window, sizeof(double));

        if (!x->channels || !x->history) {
            lufs_free_buffers(x);
            pd_error(x, "[x.lufs~] unable to allocate channel buffers");
            clock_delay(x->clock, 0);
            return;
        }

        x->nchannels = nchannels;
        x->sr = sr;
        x->window = window;

        lufs_init_filter(&x->stage1, lufs_48k_b1, lufs_48k_a1, sr);
        lufs_init_filter(&x->stage2, lufs_48k_b2, lufs_48k_a2, sr);
    }

    x->period = (size_t)fmax(1.0, round(sr * x->interval_ms / 1000.0));

    lufs_reset(x);

    // Announce channel count immediately, before loudness is ready.
    clock_delay(x->clock, 0);

    dsp_add(lufs_perform, 3, x, sp[0]->s_vec, (t_int)n);
}

// ╭─────────────────────────────────────╮
// │            Instanciation            │
// ╰─────────────────────────────────────╯

static void *lufs_new(t_floatarg interval) {
    t_lufs *x = (t_lufs *)pd_new(lufs_class);

    x->f = 0;
    x->channels = NULL;
    x->history = NULL;
    x->nchannels = 0;
    x->sr = 0.0;
    x->window = 0;
    x->position = 0;
    x->filled = 0;
    x->period = 1;
    x->elapsed = 0;
    x->ready = 0;
    x->interval_ms = LUFS_DEFAULT_INTERVAL_MS;

    if (isfinite(interval) && interval > 0.0)
        lufs_interval(x, interval);

    x->out_lufs = outlet_new(&x->obj, &s_list);
    x->out_channels = outlet_new(&x->obj, &s_float);

    x->clock = clock_new(x, (t_method)lufs_tick);

    return x;
}

// ─────────────────────────────────────
static void lufs_free(t_lufs *x) {
    clock_unset(x->clock);
    clock_free(x->clock);
    lufs_free_buffers(x);
}

// ─────────────────────────────────────
// Pd mangles the dot in "x.lufs~" to 0x2e.
#ifdef _WIN32
__declspec(dllexport)
#endif
void setup_x0x2elufs_tilde(void) {
    lufs_class = class_new(gensym("x.lufs~"),
        (t_newmethod)lufs_new, (t_method)lufs_free,
        sizeof(t_lufs), CLASS_MULTICHANNEL, A_DEFFLOAT, 0);

    CLASS_MAINSIGNALIN(lufs_class, t_lufs, f);

    class_addmethod(lufs_class, (t_method)lufs_dsp,
                    gensym("dsp"), A_CANT, 0);

    class_addmethod(lufs_class, (t_method)lufs_interval,
                    gensym("interval"), A_FLOAT, 0);

    class_addmethod(lufs_class, (t_method)lufs_reset,
                    gensym("reset"), 0);

    class_addbang(lufs_class, (t_method)lufs_tick);
}
