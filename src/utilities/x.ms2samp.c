#include <m_pd.h>

static t_class *ms2samp_class;

typedef struct _ms2samp {
    t_object obj;
    t_outlet *out;
} t_ms2samp;

// ─────────────────────────────────────
static void ms2samp_float(t_ms2samp *x, t_floatarg f) {
    t_float sr = sys_getsr();

    if (sr <= 0) {
        pd_error(x, "[x.ms2samp] Invalid sample rate");
        return;
    }

    outlet_float(x->out, f * sr / 1000.0);
}

// ─────────────────────────────────────
static void *ms2samp_new(void) {
    t_ms2samp *x = (t_ms2samp *)pd_new(ms2samp_class);
    x->out = outlet_new(&x->obj, &s_float);
    return x;
}

// ─────────────────────────────────────
void setup_x0x2ems2samp(void) {
    ms2samp_class = class_new(gensym("x.ms2samp"), (t_newmethod)ms2samp_new, 0, sizeof(t_ms2samp),
                              CLASS_DEFAULT, 0);

    class_addfloat(ms2samp_class, ms2samp_float);
}
