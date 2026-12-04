#include <m_pd.h>
#include <math.h>
#include <stddef.h>

static t_class *euclidean_class;
static t_class *euclidean_tilde_class;

typedef struct _euclidean {
    t_object obj;
    t_float f;

    t_float *reference;
    int reference_size;
    int normalize;

    t_float distance;
    t_clock *clock;
    t_outlet *out;
} t_euclidean;

// ─────────────────────────────────────
static void euclidean_norm(t_euclidean *x, t_floatarg f) {
    x->normalize = (f != 0);
}

// ─────────────────────────────────────
static void euclidean_bang(t_euclidean *x) {
    outlet_float(x->out, x->distance);
}

// ─────────────────────────────────────
static void euclidean_storelist(t_euclidean *x, t_symbol *s, int argc, t_atom *argv) {
    (void)s;

    if (argc <= 0) {
        pd_error(x, "[x.euclidean] reference list must not be empty");
        return;
    }

    for (int i = 0; i < argc; i++) {
        if (argv[i].a_type != A_FLOAT) {
            pd_error(x, "[x.euclidean] reference list must contain only numbers");
            return;
        }
    }

    if (argc != x->reference_size) {
        t_float *reference = (t_float *)getbytes((size_t)argc * sizeof(t_float));

        if (!reference) {
            pd_error(x, "[x.euclidean] could not allocate reference list");
            return;
        }

        if (x->reference)
            freebytes(x->reference, (size_t)x->reference_size * sizeof(t_float));

        x->reference = reference;
        x->reference_size = argc;
    }

    for (int i = 0; i < argc; i++)
        x->reference[i] = atom_getfloat(argv + i);
}

// ─────────────────────────────────────
static void euclidean_list(t_euclidean *x, t_symbol *s, int argc, t_atom *argv) {
    (void)s;

    if (!x->reference || argc <= 0 || argc != x->reference_size) {
        pd_error(x, "[x.euclidean] lists must have the same nonzero size");
        return;
    }

    double sum = 0.0;

    for (int i = 0; i < argc; i++) {
        if (argv[i].a_type != A_FLOAT) {
            pd_error(x, "[x.euclidean] list must contain only numbers");
            return;
        }

        double diff = (double)atom_getfloat(argv + i) - x->reference[i];
        sum += diff * diff;
    }

    if (x->normalize)
        sum /= argc;

    x->distance = (t_float)sqrt(sum);
    outlet_float(x->out, x->distance);
}

// ─────────────────────────────────────
static void euclidean_tick(t_euclidean *x) {
    outlet_float(x->out, x->distance);
}

// ─────────────────────────────────────
static t_int *euclidean_perform(t_int *w) {
    t_euclidean *x = (t_euclidean *)w[1];
    const t_sample *in1 = (const t_sample *)w[2];
    const t_sample *in2 = (const t_sample *)w[3];
    int n = (int)w[4];

    double sum = 0.0;

    for (int i = 0; i < n; i++) {
        double diff = (double)in1[i] - in2[i];
        sum += diff * diff;
    }

    if (x->normalize && n > 0)
        sum /= n;

    x->distance = (t_float)sqrt(sum);
    clock_delay(x->clock, 0);

    return w + 5;
}

// ─────────────────────────────────────
static void euclidean_dsp(t_euclidean *x, t_signal **sp) {
    dsp_add(euclidean_perform, 4, x,
            sp[0]->s_vec, sp[1]->s_vec, sp[0]->s_n);
}

// ─────────────────────────────────────
static void *euclidean_create(t_class *cls, int signal_mode) {
    t_euclidean *x = (t_euclidean *)pd_new(cls);

    x->f = 0;
    x->reference = NULL;
    x->reference_size = 0;
    x->normalize = !signal_mode;
    x->distance = 0;
    x->clock = NULL;

    if (signal_mode) {
        signalinlet_new(&x->obj, 0);
        x->clock = clock_new(x, (t_method)euclidean_tick);
    } else {
        inlet_new(&x->obj, &x->obj.ob_pd, &s_list, gensym("_storelist"));
    }

    x->out = outlet_new(&x->obj, &s_float);
    return x;
}

// ─────────────────────────────────────
static void *euclidean_new(void) {
    return euclidean_create(euclidean_class, 0);
}

// ─────────────────────────────────────
static void *euclidean_tilde_new(void) {
    return euclidean_create(euclidean_tilde_class, 1);
}

// ─────────────────────────────────────
static void euclidean_free(t_euclidean *x) {
    if (x->clock) {
        clock_unset(x->clock);
        clock_free(x->clock);
    }

    if (x->reference)
        freebytes(x->reference, (size_t)x->reference_size * sizeof(t_float));
}

// ─────────────────────────────────────
#ifdef __cplusplus
extern "C" {
#endif

void setup_x0x2eeuclidean(void) {
    if (euclidean_class)
        return;

    euclidean_class = class_new(
        gensym("x.euclidean"),
        (t_newmethod)euclidean_new,
        (t_method)euclidean_free,
        sizeof(t_euclidean),
        CLASS_DEFAULT,
        A_NULL
    );

    class_addlist(euclidean_class, (t_method)euclidean_list);
    class_addbang(euclidean_class, (t_method)euclidean_bang);
    class_addmethod(euclidean_class, (t_method)euclidean_storelist,
                    gensym("_storelist"), A_GIMME, 0);
    class_addmethod(euclidean_class, (t_method)euclidean_norm,
                    gensym("norm"), A_FLOAT, 0);

    euclidean_tilde_class = class_new(
        gensym("x.euclidean~"),
        (t_newmethod)euclidean_tilde_new,
        (t_method)euclidean_free,
        sizeof(t_euclidean),
        CLASS_DEFAULT,
        A_NULL
    );

    CLASS_MAINSIGNALIN(euclidean_tilde_class, t_euclidean, f);

    class_addbang(euclidean_tilde_class, (t_method)euclidean_bang);
    class_addmethod(euclidean_tilde_class, (t_method)euclidean_norm,
                    gensym("norm"), A_FLOAT, 0);
    class_addmethod(euclidean_tilde_class, (t_method)euclidean_dsp,
                    gensym("dsp"), A_CANT, 0);
}

// Also supports a separately built x.euclidean~ binary.
void setup_x0x2eeuclidean_tilde(void) {
    setup_x0x2eeuclidean();
}

#ifdef __cplusplus
}
#endif
