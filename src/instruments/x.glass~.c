#include "../xlab.h"
#include <math.h>
#include <string.h>

#define GLASS_MAX_MODES 32
#define GLASS_MAX_PARTIALS (GLASS_MAX_MODES * 2)

static t_class *glass_class;

// ─────────────────────────────────────
typedef struct _glass_mode {
    double ratio;
    double gain;
    double t60;
    double split;
} t_glass_mode;

// ─────────────────────────────────────
typedef struct _glass_partial {
    double a;
    double b;
    double re;
    double im;
    double excitation;
    double pickup;
    int active;
} t_glass_partial;

// ─────────────────────────────────────
typedef struct _glass {
    t_object obj;
    t_float f;

    double sr;
    double frequency;
    double hardness;
    double position;
    double angle;
    double damping;
    double gain;
    double input_gain;

    int nmodes;
    t_glass_mode modes[GLASS_MAX_MODES];
    t_glass_partial partials[GLASS_MAX_PARTIALS];

    int strike_length;
    int strike_index;
    double strike_gain;
} t_glass;

// ─────────────────────────────────────
/* Illustrative glass modes, not measured Cloud-Chamber Bowls data.
   ratio, relative amplitude, T60 (seconds), mode splitting (Hz at 220 Hz).
   A split of zero produces one resonator instead of an orthogonal pair. */
static const t_glass_mode glass_default_modes[] = {
    {1.00, 1.00, 8.0, 0.8},
    {2.32, 0.65, 5.0, 1.4},
    {4.25, 0.35, 3.5, 2.2},
    {6.63, 0.20, 2.0, 3.4},
    {9.38, 0.10, 1.0, 5.0},
};

// ╭─────────────────────────────────────╮
// │               Methods               │
// ╰─────────────────────────────────────╯
static void glass_clear(t_glass *x) {
    for (int i = 0; i < GLASS_MAX_PARTIALS; ++i) {
        x->partials[i].re = 0.0;
        x->partials[i].im = 0.0;
    }

    x->strike_length = 0;
    x->strike_index = 0;
}

// ─────────────────────────────────────
static void glass_update(t_glass *x) {
    const double theta = x->angle * M_PI / 180.0;
    const double mic = 18.0 * M_PI / 180.0;

    for (int i = 0; i < x->nmodes; ++i) {
        const t_glass_mode *m = &x->modes[i];
        const double center = m->ratio * x->frequency;
        const double split = m->split * x->frequency / 220.0;
        const double t60 = m->t60 / (1.0 + 19.0 * x->damping);
        const double r = exp(-log(1000.0) / (t60 * x->sr));
        const double order = i + 2.0;

        /* Approximate modal shape: top strikes favor higher modes.
           Angular coupling uses orthogonal standing-wave patterns. */
        const double top = 0.08 + 0.92 * (1.0 - exp(-0.55 * i));
        const double height = xlab_lerp(1.0, top, x->position);

        for (int j = 0; j < 2; ++j) {
            t_glass_partial *p = &x->partials[2 * i + j];
            const double f = center + (j ? 0.5 : -0.5) * split;

            if ((j && split == 0.0) || f <= 0.0 || f >= 0.48 * x->sr) {
                p->active = 0;
                p->re = p->im = 0.0;
                continue;
            }

            const double w = 2.0 * M_PI * f / x->sr;
            p->a = r * cos(w);
            p->b = r * sin(w);

            if (split == 0.0) {
                p->excitation = height;
                p->pickup = m->gain;
            } else {
                p->excitation = height * (j ? sin(order * theta) : cos(order * theta));
                p->pickup = m->gain * (j ? sin(order * mic) : cos(order * mic));
            }

            p->active = 1;
        }
    }
}

// ─────────────────────────────────────
static void glass_strike(t_glass *x, t_floatarg velocity) {
    if (!isfinite(velocity) || velocity <= 0.0) {
        return;
    }

    /* A softer mallet has a longer contact time. This raised-cosine
       force pulse has unit area, before applying the strike velocity. */
    const double duration = 0.00015 + 0.00585 * (1.0 - x->hardness);
    x->strike_length = (int)fmax(2.0, round(duration * x->sr));
    x->strike_index = 0;
    x->strike_gain = 2.0 * xlab_clamp(velocity, 0.0, 1.0) / x->strike_length;
}

// ─────────────────────────────────────
static void glass_bang(t_glass *x) {
    glass_strike(x, 1.0);
}

// ─────────────────────────────────────
static void glass_frequency(t_glass *x, t_floatarg f) {
    if (!isfinite(f) || f <= 0.0) {
        return;
    }
    x->frequency = xlab_clamp(f, 20.0, 12000.0);
    glass_update(x);
}

// ─────────────────────────────────────
static void glass_hardness(t_glass *x, t_floatarg f) {
    if (isfinite(f)) {
        x->hardness = xlab_clamp(f, 0.0, 1.0);
    }
}

// ─────────────────────────────────────
static void glass_position(t_glass *x, t_floatarg f) {
    if (!isfinite(f)) {
        return;
    }
    x->position = xlab_clamp(f, 0.0, 1.0);
    glass_update(x);
}

// ─────────────────────────────────────
static void glass_angle(t_glass *x, t_floatarg f) {
    if (!isfinite(f)) {
        return;
    }
    x->angle = fmod(f, 360.0);
    glass_update(x);
}

// ─────────────────────────────────────
static void glass_damping(t_glass *x, t_floatarg f) {
    if (!isfinite(f)) {
        return;
    }
    x->damping = xlab_clamp(f, 0.0, 1.0);
    glass_update(x);
}

// ─────────────────────────────────────
static void glass_gain(t_glass *x, t_floatarg f) {
    if (isfinite(f)) {
        x->gain = xlab_clamp(f, 0.0, 10.0);
    }
}

// ─────────────────────────────────────
static void glass_input_gain(t_glass *x, t_floatarg f) {
    if (isfinite(f)) {
        x->input_gain = xlab_clamp(f, 0.0, 100.0);
    }
}

// ─────────────────────────────────────
static void glass_modes(t_glass *x, t_symbol *s, int argc, t_atom *argv) {
    (void)s;

    /* Replacement model: ratio gain T60 split, repeated per mode.
       The first ratio should normally be 1. A zero split disables
       the second resonator (useful for individual measured modes). */
    if (argc < 4 || argc % 4 || argc / 4 > GLASS_MAX_MODES) {
        pd_error(x, "[x.glass~] expected 1-32 groups of ratio gain T60 split");
        return;
    }

    t_glass_mode modes[GLASS_MAX_MODES];
    for (int i = 0; i < argc; i += 4) {
        for (int j = 0; j < 4; ++j) {
            if (argv[i + j].a_type != A_FLOAT || !isfinite(atom_getfloat(argv + i + j))) {
                pd_error(x, "[x.glass~] modal parameters must be finite numbers");
                return;
            }
        }

        t_glass_mode *m = &modes[i / 4];
        m->ratio = atom_getfloat(argv + i);
        m->gain = atom_getfloat(argv + i + 1);
        m->t60 = atom_getfloat(argv + i + 2);
        m->split = atom_getfloat(argv + i + 3);

        if (m->ratio <= 0.0 || m->ratio > 1000.0 || m->gain < 0.0 || m->gain > 10.0 ||
            m->t60 < 0.001 || m->t60 > 120.0 || m->split < 0.0 || m->split >= 440.0 * m->ratio) {
            pd_error(x, "[x.glass~] invalid modal parameters");
            return;
        }
    }

    glass_clear(x);
    memset(x->partials, 0, sizeof(x->partials));
    x->nmodes = argc / 4;
    memcpy(x->modes, modes, x->nmodes * sizeof(*modes));
    glass_update(x);
}

// ─────────────────────────────────────
static void glass_reset(t_glass *x) {
    glass_clear(x);
    memset(x->partials, 0, sizeof(x->partials));
    x->nmodes = sizeof(glass_default_modes) / sizeof(*glass_default_modes);
    memcpy(x->modes, glass_default_modes, sizeof(glass_default_modes));
    glass_update(x);
}

// ╭─────────────────────────────────────╮
// │                 DSP                 │
// ╰─────────────────────────────────────╯
static t_int *glass_perform(t_int *w) {
    t_glass *x = (t_glass *)w[1];
    const t_sample *in = (const t_sample *)w[2];
    t_sample *out = (t_sample *)w[3];
    const int n = (int)w[4];
    const int npartials = 2 * x->nmodes;
    const double input_scale = x->input_gain / x->sr;

    for (int i = 0; i < n; ++i) {
        double force = in[i] * input_scale;
        double sum = 0.0;

        if (!isfinite(force)) {
            force = 0.0;
        }

        if (x->strike_index < x->strike_length) {
            const double phase = M_PI * (x->strike_index + 0.5) / x->strike_length;
            const double envelope = sin(phase);
            force += x->strike_gain * envelope * envelope;
            ++x->strike_index;
        }

        for (int j = 0; j < npartials; ++j) {
            t_glass_partial *p = &x->partials[j];
            if (!p->active) {
                continue;
            }

            /* Damped complex oscillator (two-pole modal resonator).
               Inject force into one quadrature and read displacement
               from the other. The pole radius is always below one. */
            const double re = p->re + force * p->excitation;
            const double im = p->im;

            p->re = p->a * re - p->b * im;
            p->im = p->b * re + p->a * im;

            sum += p->pickup * p->im;
        }

        out[i] = (t_sample)(sum * x->gain);
    }

    /* Prevent denormal arithmetic after long periods of silence. */
    for (int j = 0; j < npartials; ++j) {
        t_glass_partial *p = &x->partials[j];
        if (fabs(p->re) + fabs(p->im) < 1e-20) {
            p->re = p->im = 0.0;
        }
    }

    return w + 5;
}

// ─────────────────────────────────────
static void glass_dsp(t_glass *x, t_signal **sp) {
    if (x->sr != sp[0]->s_sr) {
        x->sr = sp[0]->s_sr;
        glass_clear(x);
    }

    glass_update(x);
    dsp_add(glass_perform, 4, x, sp[0]->s_vec, sp[1]->s_vec, sp[0]->s_n);
}

// ╭─────────────────────────────────────╮
// │            Instanciation            │
// ╰─────────────────────────────────────╯
static void *glass_new(t_floatarg f) {
    t_glass *x = (t_glass *)pd_new(glass_class);

    x->f = 0;
    x->sr = sys_getsr();
    if (x->sr <= 0.0) {
        x->sr = 48000.0;
    }

    x->frequency = isfinite(f) && f > 0.0 ? xlab_clamp(f, 20.0, 12000.0) : 220.0;
    x->hardness = 0.8;
    x->position = 0.0;
    x->angle = 30.0;
    x->damping = 0.0;
    x->gain = 0.5;
    x->input_gain = 1.0;

    glass_reset(x);
    outlet_new(&x->obj, &s_signal);

    return x;
}

// ─────────────────────────────────────
static void glass_free(t_glass *x) {
    (void)x;
}

// ─────────────────────────────────────
void setup_x0x2eglass_tilde(void) {
    glass_class = class_new(gensym("x.glass~"), (t_newmethod)glass_new, (t_method)glass_free,
                            sizeof(t_glass), CLASS_DEFAULT, A_DEFFLOAT, A_NULL);

    CLASS_MAINSIGNALIN(glass_class, t_glass, f);
    class_addmethod(glass_class, (t_method)glass_dsp, gensym("dsp"), A_CANT, A_NULL);
    class_addbang(glass_class, (t_method)glass_bang);
    class_addmethod(glass_class, (t_method)glass_strike, gensym("strike"), A_FLOAT, A_NULL);
    class_addmethod(glass_class, (t_method)glass_frequency, gensym("frequency"), A_FLOAT, A_NULL);
    class_addmethod(glass_class, (t_method)glass_hardness, gensym("hardness"), A_FLOAT, A_NULL);
    class_addmethod(glass_class, (t_method)glass_position, gensym("position"), A_FLOAT, A_NULL);
    class_addmethod(glass_class, (t_method)glass_angle, gensym("angle"), A_FLOAT, A_NULL);
    class_addmethod(glass_class, (t_method)glass_damping, gensym("damping"), A_FLOAT, A_NULL);
    class_addmethod(glass_class, (t_method)glass_gain, gensym("gain"), A_FLOAT, A_NULL);
    class_addmethod(glass_class, (t_method)glass_input_gain, gensym("input_gain"), A_FLOAT, A_NULL);
    class_addmethod(glass_class, (t_method)glass_modes, gensym("modes"), A_GIMME, A_NULL);
    class_addmethod(glass_class, (t_method)glass_clear, gensym("clear"), A_NULL);
    class_addmethod(glass_class, (t_method)glass_reset, gensym("reset"), A_NULL);
}

// /* Convenient entry point for a statically linked external collection. */
// void x_glass_tilde_setup(void) {
//     setup_x0x2eglass_tilde();
// }
