#include "../xlab.h"
#include <math.h>
#include <limits.h>

// ─────────────────────────────────────
static t_class *depth_class;

// ─────────────────────────────────────
typedef struct _depth_params {
    double gain;
    double pole;
    double send;
} t_depth_params;

// ─────────────────────────────────────
typedef struct _depth {
    t_object obj;
    t_sample s;
    t_inlet *control_inlet;

    double sr;
    double state;
    double target_depth;
    int remaining;

    t_depth_params current;
    t_depth_params target;
    t_depth_params step;
} t_depth;

// ╭─────────────────────────────────────╮
// │               Methods               │
// ╰─────────────────────────────────────╯
static t_depth_params depth_params(double d, double sr) {
    t_depth_params p;

    double cutoff = 20000.0 * pow(0.25, d);
    cutoff = fmin(cutoff, sr * 0.45);

    // One-pole low-pass with the requested -3 dB frequency.
    double b = 2.0 - cos(6.283185307179586 * cutoff / sr);

    p.pole = 1.0 / (b + sqrt(b * b - 1.0));
    p.gain = xlab_db_to_gain(-6.0 * d);
    p.send = 0.1 + 0.5 * d;

    return p;
}

// ─────────────────────────────────────
static void depth_set(t_depth *x, double d, double ms) {
    x->target_depth = xlab_clip_nan_high(d, 0.0, 1.0);
    x->target = depth_params(x->target_depth, x->sr);

    if (ms <= 0.0) {
        x->current = x->target;
        x->remaining = 0;
        return;
    }

    double samples = ceil(ms * x->sr * 0.001);
    x->remaining = (int)fmin(samples, (double)INT_MAX);

    double n = x->remaining;

    x->step.gain = (x->target.gain - x->current.gain) / n;
    x->step.pole = (x->target.pole - x->current.pole) / n;
    x->step.send = (x->target.send - x->current.send) / n;
}

// ─────────────────────────────────────
static void depth_message(t_depth *x, t_symbol *s, int argc, t_atom *argv) {
    (void)s;

    if (argc < 1 || argc > 2 || argv[0].a_type != A_FLOAT ||
        (argc == 2 && argv[1].a_type != A_FLOAT)) {
        pd_error(x, "[x.depth~] expected: depth [time in ms]");
        return;
    }

    double d = atom_getfloat(argv);
    double ms = argc == 2 ? atom_getfloat(argv + 1) : 20.0;

    if (!isfinite(d) || !isfinite(ms)) {
        pd_error(x, "[x.depth~] depth and time must be finite");
        return;
    }

    depth_set(x, d, ms);
}

// ╭─────────────────────────────────────╮
// │                 DSP                 │
// ╰─────────────────────────────────────╯
static t_int *depth_perform(t_int *w) {
    t_depth *x = (t_depth *)w[1];
    t_sample *in = (t_sample *)w[2];
    t_sample *direct = (t_sample *)w[3];
    t_sample *reverb = (t_sample *)w[4];
    int n = (int)w[5];

    double state = x->state;
    t_depth_params p = x->current;
    int remaining = x->remaining;

    for (int i = 0; i < n; i++) {
        if (remaining > 0) {
            p.gain += x->step.gain;
            p.pole += x->step.pole;
            p.send += x->step.send;
            if (--remaining == 0) {
                p = x->target;
            }
        }

        double input = in[i];
        state += (1.0 - p.pole) * (input - state);
        direct[i] = (t_sample)(state * p.gain);
        reverb[i] = (t_sample)(input * p.send);
    }

    x->current = p;
    x->remaining = remaining;
    x->state = fabs(state) < 1e-20 ? 0.0 : state;
    return w + 6;
}

// ─────────────────────────────────────
static void depth_dsp(t_depth *x, t_signal **sp) {
    double sr = sp[0]->s_sr;
    if (sr > 0.0 && sr != x->sr) {
        double ms = 1000.0 * x->remaining / x->sr;
        double d = (x->current.send - 0.1) / 0.5;
        x->sr = sr;
        x->current.pole = depth_params(d, sr).pole;
        depth_set(x, x->target_depth, ms);
    }
    dsp_add(depth_perform, 5, x, sp[0]->s_vec, sp[1]->s_vec, sp[2]->s_vec, sp[0]->s_n);
}

// ╭─────────────────────────────────────╮
// │            Instanciation            │
// ╰─────────────────────────────────────╯
static void *depth_new(t_floatarg d) {
    t_depth *x = (t_depth *)pd_new(depth_class);
    x->s = 0;
    x->sr = sys_getsr();
    if (x->sr <= 0.0) {
        x->sr = 48000.0;
    }
    x->state = 0.0;
    depth_set(x, isfinite(d) ? d : 0.0, 0.0);
    x->control_inlet = inlet_new(&x->obj, &x->obj.ob_pd, &s_list, gensym("depth"));
    outlet_new(&x->obj, &s_signal);
    outlet_new(&x->obj, &s_signal);
    return x;
}

// ─────────────────────────────────────
static void depth_free(t_depth *x) {
    inlet_free(x->control_inlet);
}

// ─────────────────────────────────────
void setup_x0x2edepth_tilde(void) {
    depth_class = class_new(gensym("x.depth~"), (t_newmethod)depth_new, (t_method)depth_free,
                            sizeof(t_depth), CLASS_DEFAULT, A_DEFFLOAT, 0);

    CLASS_MAINSIGNALIN(depth_class, t_depth, s);
    class_addmethod(depth_class, (t_method)depth_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(depth_class, (t_method)depth_message, gensym("depth"), A_GIMME, 0);
}
