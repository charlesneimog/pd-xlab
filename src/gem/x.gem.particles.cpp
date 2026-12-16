#include <m_pd.h>

#include "Gem/State.h"
#include "Gem/Image.h"

static t_class *mygem_class;

// ─────────────────────────────────────
typedef struct _mygem {
    t_object x_obj;
    t_outlet *x_out;
} t_mygem;

// ─────────────────────────────────────
static void mygem_render(t_mygem *x, GemState *state) {
    pixBlock *pixels = nullptr;

    if (state->get(GemState::_PIX, pixels) && pixels) {
        imageStruct *image = &pixels->image;

        // Process image here.
    }
}

// ─────────────────────────────────────
static void mygem_state(t_mygem *x, t_symbol *s, int argc, t_atom *argv) {
    if (argc == 2 && argv[0].a_type == A_POINTER && argv[1].a_type == A_POINTER) {
        GemState *state = (GemState *)argv[1].a_w.w_gpointer;
        if (state) {
            mygem_render(x, state);
        }
    }
    outlet_anything(x->x_out, s, argc, argv);
}

// ─────────────────────────────────────
static void *mygem_new(void) {
    t_mygem *x = (t_mygem *)pd_new(mygem_class);
    x->x_out = outlet_new(&x->x_obj, gensym("gem_state"));
    return x;
}

// ─────────────────────────────────────
extern "C" void setup_x0x2egem0x2etemplate(void) {
    mygem_class = class_new(gensym("x.gem.template"), (t_newmethod)mygem_new, 0, sizeof(t_mygem),
                            CLASS_DEFAULT, A_NULL);
    class_addmethod(mygem_class, (t_method)mygem_state, gensym("gem_state"), A_GIMME, A_NULL);
}
