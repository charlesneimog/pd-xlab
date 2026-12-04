#include <m_pd.h>

static t_class *samp2ms_class;

typedef struct _samp2ms {
    t_object obj;
    t_outlet *out;
} t_samp2ms;

// ─────────────────────────────────────
static void samp2ms_float(t_samp2ms *x, t_floatarg f) {
    t_float sr = sys_getsr();

    if (sr <= 0) {
        pd_error(x, "[x.samp2ms] Invalid sample rate");
        return;
    }

    outlet_float(x->out, f * 1000.0 / sr);
}

// ─────────────────────────────────────
static void *samp2ms_new(void) {
    t_samp2ms *x = (t_samp2ms *)pd_new(samp2ms_class);
    x->out = outlet_new(&x->obj, &s_float);
    return x;
}

// ─────────────────────────────────────
void setup_x0x2esamp2ms(void) {
    samp2ms_class = class_new(gensym("x.samp2ms"), (t_newmethod)samp2ms_new, 0, sizeof(t_samp2ms),
                              CLASS_DEFAULT, 0);
    class_addfloat(samp2ms_class, samp2ms_float);
}
