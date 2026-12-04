#include <m_pd.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SM_PI 3.14159265358979323846
#define SM_LINES 16
#define SM_PHASE_MASK UINT32_C(1073741823)

static t_class *supermassive_class;

// ─────────────────────────────────────
typedef struct _sm_line {
    float *buffer;
    int write;
    float previous;
} t_sm_line;

// ─────────────────────────────────────
typedef struct _sm_filter {
    float input_prev;
    float hp_prev;
    float lp_prev;
} t_sm_filter;

// ─────────────────────────────────────
typedef struct _sm_stage {
    float input_prev[4];
    float output_prev[4];
} t_sm_stage;

// ─────────────────────────────────────
typedef struct _supermassive {
    t_object obj;
    t_sample s;
    t_inlet *in_r;
    t_outlet *out_l, *out_r;

    float sr;
    int mode;
    int length;
    float *memory;
    t_sm_line lines[SM_LINES];

    float mix, delay, warp, feedback, density;
    float width, lowcut, highcut, modrate, moddepth;

    uint32_t phase;
    float lfo_input[2], lfo_output[2];
    float input_prev[2];
    float network_prev[SM_LINES];
    t_sm_stage stages[8];
    t_sm_filter filters[4];
    float latency[2][32];
    int latency_pos;
} t_supermassive;

// ─────────────────────────────────────
typedef struct _sm_coeffs {
    float base[SM_LINES];
    float sin_phase[SM_LINES], cos_phase[SM_LINES];
    float g, injection, apgain, feedthrough, feedback;
    float cs, sn, hp, lp, wet, dry, cw, sw;
    float lfo_b, lfo_a, amount;
    uint32_t phase_step;
} t_sm_coeffs;

// ─────────────────────────────────────
static float sm_clamp(float v, float lo, float hi) { return fminf(hi, fmaxf(lo, v)); }
static float sm_flush(float v) { return fabsf(v) < 1e-25f ? 0.0f : v; }
static int sm_valid_mode(int mode) {
    return mode == 0 || mode == 2 || mode == 3 || mode == 4 || mode == 6 || mode == 19;
}

// ─────────────────────────────────────
// Moving first-order Thiran fractional-delay interpolator.
// The enclosing recursive network supplies the extra sample of delay.
static float sm_delay(t_supermassive *x, int i, float d, float input) {
    t_sm_line *line = &x->lines[i];
    d = sm_clamp(d - 1.0f, 2.0f, 2.09f * x->sr);

    int id = (int)(d - 0.49999f);
    float fd = d - (float)id;
    float a = (1.0f - fd) / (1.0f + fd);

    line->buffer[line->write] = sm_flush(input);

    int current = line->write - id;
    if (current < 0)
        current += x->length;

    int previous = current - 1;
    if (previous < 0)
        previous += x->length;

    float output = a * line->buffer[current] + line->buffer[previous] - a * line->previous;
    line->previous = sm_flush(output);

    if (++line->write == x->length)
        line->write = 0;

    return line->previous;
}

// ─────────────────────────────────────
// R(theta) tensor R(theta) for four lanes;
// four butterfly stages for sixteen lanes (Gemini).
static void sm_scatter(float *v, int n, float c, float s) {
    for (int stride = 1; stride < n; stride <<= 1) {
        for (int i = 0; i < n; i += 2 * stride) {
            for (int j = 0; j < stride; ++j) {
                int a = i + j;
                int b = a + stride;
                float u = v[a], w = v[b];
                v[a] = c * u - s * w;
                v[b] = s * u + c * w;
            }
        }
    }
}

// ─────────────────────────────────────
// One-pole highpass followed by a one-pole lowpass.
static float sm_cuts(t_sm_filter *f, float v, const t_sm_coeffs *c) {
    float hp = v - f->input_prev + c->hp * f->hp_prev;
    float lp = (1.0f - c->lp) * hp + c->lp * f->lp_prev;
    f->input_prev = v;
    f->hp_prev = sm_flush(hp);
    f->lp_prev = sm_flush(lp);
    return f->lp_prev;
}

// ─────────────────────────────────────
static void sm_coefficients(t_supermassive *x, t_sm_coeffs *c) {
    float w = x->warp;
    float ratio = 1.0f - w * w * w / sqrtf(8.0f);
    float dsmp = x->delay * 0.001f * x->sr;
    float theta = (float)(SM_PI / 4.0) * x->density;
    float mix = (float)(SM_PI / 2.0) * x->mix;
    float width = (float)(SM_PI / 4.0) * (1.0f - x->width);
    static const int quadrant[16] = {0, 2, 1, 3, 1, 3, 0, 2, 2, 0, 3, 1, 3, 1, 2, 0};

    c->cs = cosf(theta);
    c->sn = sinf(theta);
    c->g = fminf(0.9995f, sqrtf(x->feedback));
    c->injection = sqrtf(fminf(1.0f, 0.2f / fmaxf(0.000001f, c->g)));
    c->feedback = x->feedback;
    c->apgain = 0.91f * x->feedback;
    c->feedthrough = powf(c->apgain, x->mode == 3 ? 8.0f : 4.0f);

    c->hp = expf((float)(-2.0 * SM_PI) * x->lowcut / x->sr);
    c->lp = expf((float)(-2.0 * SM_PI) * x->highcut / x->sr);
    c->dry = cosf(mix);
    c->wet = sinf(mix);
    c->cw = cosf(width);
    c->sw = sinf(width);

    c->phase_step = (uint32_t)(x->modrate * 1073741824.0 / x->sr + 0.5);
    c->amount = (500.0f / 48000.0f) * x->sr * x->moddepth * x->moddepth;

    // Bilinear one-pole lowpass at 0.25 Hz, as in fi.lowpass(1, 0.25).
    double k = tan(SM_PI * 0.25 / x->sr);
    c->lfo_b = (float)(k / (1.0 + k));
    c->lfo_a = (float)((1.0 - k) / (1.0 + k));

    for (int i = 0; i < SM_LINES; ++i) {
        int index = i;
        double phase = quadrant[i] * SM_PI / 2.0;
        switch (x->mode) {
        case 0: // Gemini
            phase = 2.0 * SM_PI * i / 16.0;
            break;
        case 3: // Sagittarius
            phase = SM_PI * (i / 2) / 4.0 + SM_PI * (i % 2);
            break;
        case 6:  // Lyra
        case 19: // Virgo
            index = 4 * i;
            phase = SM_PI * i / 2.0;
            break;
        }
        c->base[i] = dsmp * powf(ratio, (float)index) + 33.0f;
        if (x->mode == 4 && i % 4 == 0)
            c->base[i] += 32.0f;
        c->cos_phase[i] = (float)cos(phase);
        c->sin_phase[i] = (float)sin(phase);
    }
}

// ─────────────────────────────────────
static void sm_modulation(t_supermassive *x, const t_sm_coeffs *c, float *mods) {
    x->phase = (x->phase + c->phase_step) & SM_PHASE_MASK;
    double angle = 2.0 * SM_PI * (double)x->phase / 1073741824.0;
    float input[2] = {(float)sin(angle), (float)cos(angle)};

    for (int j = 0; j < 2; ++j) {
        float v = c->lfo_b * (input[j] + x->lfo_input[j]) + c->lfo_a * x->lfo_output[j];
        x->lfo_input[j] = input[j];
        x->lfo_output[j] = sm_flush(v);
    }

    float msin = c->amount * x->lfo_output[0];
    float mcos = c->amount * x->lfo_output[1];
    int n = (x->mode == 6 || x->mode == 19) ? 4 : 16;
    for (int i = 0; i < n; ++i)
        mods[i] = msin * c->cos_phase[i] + mcos * c->sin_phase[i];
}

// ─────────────────────────────────────
// Matrix allpass: v = S(D(a*y[n-1] + x[n-1]));
// y[n] = v - a*x[n]. Delay index mapping matches the Faust modes.
static void sm_allpass(t_supermassive *x, const t_sm_coeffs *c, float *v, const float *mods,
                       int stage, int lanes, int transposed) {
    t_sm_stage *s = &x->stages[stage];
    float delayed[4];

    for (int i = 0; i < lanes; ++i) {
        int id = transposed ? 4 * i + stage : 2 * stage + i;
        float input = c->apgain * s->output_prev[i] + s->input_prev[i];
        delayed[i] = sm_delay(x, id, c->base[id] + mods[id], input);
    }

    sm_scatter(delayed, lanes, c->cs, c->sn);

    for (int i = 0; i < lanes; ++i) {
        float input = v[i];
        v[i] = sm_flush(delayed[i] - c->apgain * input);
        s->input_prev[i] = input;
        s->output_prev[i] = v[i];
    }
}

// ─────────────────────────────────────
static void sm_tick(t_supermassive *x, const t_sm_coeffs *c, float l, float r, float *out_l,
                    float *out_r) {
    float mods[SM_LINES];
    float v[SM_LINES];
    float wet_l = 0.0f, wet_r = 0.0f;
    sm_modulation(x, c, mods);

    switch (x->mode) {
    case 0:    // Gemini: 16-line FDN
    case 6:    // Lyra: 4-line FDN
    case 19: { // Virgo: 4-line FDN with filtering inside the loop
        int n = x->mode == 0 ? 16 : 4;
        memcpy(v, x->network_prev, (size_t)n * sizeof(float));

        if (x->mode != 19)
            sm_scatter(v, n, c->cs, c->sn);

        for (int i = 0; i < n; ++i) {
            float input = c->g * v[i] + c->injection * x->input_prev[i % 2];
            v[i] = sm_delay(x, i, c->base[i] + mods[i], input);
            if (x->mode == 19)
                v[i] = sm_cuts(&x->filters[i], v[i], c);
        }

        if (x->mode == 19) {
            sm_scatter(v, n, c->cs, c->sn);
            wet_l = v[0];
            wet_r = v[1];
        } else {
            for (int i = 0; i < n; i += 2) {
                wet_l += v[i];
                wet_r += v[i + 1];
            }
            float gain = n == 16 ? 0.3535533905932738f : 0.7071067811865475f;
            wet_l *= gain;
            wet_r *= gain;
        }
        memcpy(x->network_prev, v, (size_t)n * sizeof(float));
        break;
    }

    case 2:   // Centaurus: four serial 4-channel allpasses
    case 3: { // Sagittarius: eight serial stereo allpasses
        int lanes = x->mode == 2 ? 4 : 2;
        int count = x->mode == 2 ? 4 : 8;
        v[0] = l;
        v[1] = r;
        v[2] = l;
        v[3] = r;
        for (int stage = 0; stage < count; ++stage)
            sm_allpass(x, c, v, mods, stage, lanes, x->mode == 2);

        // Remove the instantaneous allpass feedthrough and add 32 samples.
        int p = x->latency_pos;
        wet_l = x->latency[0][p];
        wet_r = x->latency[1][p];
        x->latency[0][p] = v[0] - c->feedthrough * l;
        x->latency[1][p] = v[1] - c->feedthrough * r;
        x->latency_pos = (p + 1) & 31;
        break;
    }

    case 4: // Great Annihilator: plain stage + three matrix allpasses
        for (int i = 0; i < 4; ++i) {
            int id = 4 * i;
            float input = c->feedback * x->network_prev[i] + x->input_prev[i % 2];
            v[i] = sm_delay(x, id, c->base[id] + mods[id], input);
        }
        sm_scatter(v, 4, c->cs, c->sn);
        for (int stage = 1; stage < 4; ++stage)
            sm_allpass(x, c, v, mods, stage, 4, 1);
        memcpy(x->network_prev, v, 4 * sizeof(float));
        wet_l = v[0];
        wet_r = v[1];
        break;
    }

    x->input_prev[0] = l;
    x->input_prev[1] = r;

    if (x->mode != 19) {
        wet_l = sm_cuts(&x->filters[0], wet_l, c);
        wet_r = sm_cuts(&x->filters[1], wet_r, c);
    }

    *out_l = c->dry * l + c->wet * (c->cw * wet_l + c->sw * wet_r);
    *out_r = c->dry * r + c->wet * (c->cw * wet_r + c->sw * wet_l);
}

// ─────────────────────────────────────
static void supermassive_clear(t_supermassive *x) {
    if (x->memory)
        memset(x->memory, 0, (size_t)SM_LINES * x->length * sizeof(float));

    for (int i = 0; i < SM_LINES; ++i) {
        x->lines[i].write = 0;
        x->lines[i].previous = 0.0f;
    }

    memset(x->lfo_input, 0, sizeof(x->lfo_input));
    memset(x->lfo_output, 0, sizeof(x->lfo_output));
    memset(x->input_prev, 0, sizeof(x->input_prev));
    memset(x->network_prev, 0, sizeof(x->network_prev));
    memset(x->stages, 0, sizeof(x->stages));
    memset(x->filters, 0, sizeof(x->filters));
    memset(x->latency, 0, sizeof(x->latency));
    x->phase = 0;
    x->latency_pos = 0;
}

// ─────────────────────────────────────
static void supermassive_mode(t_supermassive *x, t_floatarg f) {
    if (!isfinite(f) || f < 0 || f > 19 || (float)(int)f != f || !sm_valid_mode((int)f)) {
        pd_error(x, "[x.rev.supermassive~] valid modes: 0, 2, 3, 4, 6, 19");
        return;
    }

    int mode = (int)f;
    if (mode != x->mode) {
        x->mode = mode;
        supermassive_clear(x);
    }
}

// ─────────────────────────────────────
#define SM_PARAM(name, lo, hi)                                                                     \
    static void supermassive_##name(t_supermassive *x, t_floatarg f) {                             \
        if (isfinite(f))                                                                           \
            x->name = sm_clamp(f, lo, hi);                                                         \
    }

SM_PARAM(mix, 0, 1)
SM_PARAM(delay, 0, 2000)
SM_PARAM(warp, 0, 1)
SM_PARAM(feedback, 0, 1)
SM_PARAM(density, 0, 1)
SM_PARAM(width, -1, 1)
SM_PARAM(lowcut, 10, 2000)
SM_PARAM(highcut, 200, 20000)
SM_PARAM(modrate, 0.01f, 10)
SM_PARAM(moddepth, 0, 1)

#undef SM_PARAM

// ─────────────────────────────────────
static t_int *supermassive_perform(t_int *w) {
    t_supermassive *x = (t_supermassive *)w[1];
    t_sample *in_l = (t_sample *)w[2];
    t_sample *in_r = (t_sample *)w[3];
    t_sample *out_l = (t_sample *)w[4];
    t_sample *out_r = (t_sample *)w[5];
    int n = (int)w[6];

    if (!x->memory) {
        memset(out_l, 0, (size_t)n * sizeof(t_sample));
        memset(out_r, 0, (size_t)n * sizeof(t_sample));
        return w + 7;
    }

    t_sm_coeffs c;
    sm_coefficients(x, &c);

    for (int i = 0; i < n; ++i) {
        float l, r;
        // Read both inputs before writing either output: Pd may reuse buffers.
        sm_tick(x, &c, in_l[i], in_r[i], &l, &r);
        out_l[i] = l;
        out_r[i] = r;
    }

    return w + 7;
}

// ─────────────────────────────────────
static void supermassive_dsp(t_supermassive *x, t_signal **sp) {
    float sr = sp[0]->s_sr;
    if (sr > 0 && (!x->memory || sr != x->sr)) {
        int length = (int)ceil(2.1 * sr) + 2;
        float *memory = calloc((size_t)SM_LINES * length, sizeof(float));

        free(x->memory);
        x->memory = memory;
        x->sr = sr;
        x->length = length;

        for (int i = 0; i < SM_LINES; ++i)
            x->lines[i].buffer = memory ? memory + (size_t)i * length : NULL;

        supermassive_clear(x);
        if (!memory)
            pd_error(x, "[x.rev.supermassive~] could not allocate delay lines");
    }

    dsp_add(supermassive_perform, 6, x, sp[0]->s_vec, sp[1]->s_vec, sp[2]->s_vec, sp[3]->s_vec,
            sp[0]->s_n);
}

// ─────────────────────────────────────
static void *supermassive_new(t_symbol *s, int argc, t_atom *argv) {
    (void)s;
    t_supermassive *x = (t_supermassive *)pd_new(supermassive_class);

    // Pd initializes the object header; initialize everything after it.
    memset((char *)x + sizeof(t_object), 0, sizeof(*x) - sizeof(t_object));

    x->mode = 6;
    x->mix = 0.5f;
    x->delay = 200.0f;
    x->warp = 0.3f;
    x->feedback = 0.6f;
    x->density = 0.3f;
    x->width = 1.0f;
    x->lowcut = 10.0f;
    x->highcut = 20000.0f;
    x->modrate = 0.5f;
    x->moddepth = 0.2f;

    if (argc > 0)
        supermassive_mode(x, atom_getfloat(argv));

    x->in_r = signalinlet_new(&x->obj, 0);
    x->out_l = outlet_new(&x->obj, &s_signal);
    x->out_r = outlet_new(&x->obj, &s_signal);

    return x;
}

// ─────────────────────────────────────
static void supermassive_free(t_supermassive *x) { free(x->memory); }

// ─────────────────────────────────────
void setup_x0x2erev0x2esupermassive_tilde(void) {
    supermassive_class =
        class_new(gensym("x.rev.supermassive~"), (t_newmethod)supermassive_new,
                  (t_method)supermassive_free, sizeof(t_supermassive), CLASS_DEFAULT, A_GIMME, 0);

    CLASS_MAINSIGNALIN(supermassive_class, t_supermassive, s);

    class_addmethod(supermassive_class, (t_method)supermassive_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(supermassive_class, (t_method)supermassive_clear, gensym("clear"), 0);
    class_addmethod(supermassive_class, (t_method)supermassive_mode, gensym("mode"), A_FLOAT, 0);

#define SM_REGISTER(name)                                                                          \
    class_addmethod(supermassive_class, (t_method)supermassive_##name, gensym(#name), A_FLOAT, 0)

    SM_REGISTER(mix);
    SM_REGISTER(delay);
    SM_REGISTER(warp);
    SM_REGISTER(feedback);
    SM_REGISTER(density);
    SM_REGISTER(width);
    SM_REGISTER(lowcut);
    SM_REGISTER(highcut);
    SM_REGISTER(modrate);
    SM_REGISTER(moddepth);

#undef SM_REGISTER
}
