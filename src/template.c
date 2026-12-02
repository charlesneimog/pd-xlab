#include <m_pd.h>

static t_class *myobject_class;

typedef struct _myobject {
    t_object obj;
    t_sample s;
} t_myobject;

// ╭─────────────────────────────────────╮
// │               Methods               │
// ╰─────────────────────────────────────╯

// ╭─────────────────────────────────────╮
// │                 DSP                 │
// ╰─────────────────────────────────────╯
static void myobject_perform(t_int *w) {
}

// ─────────────────────────────────────
static void myobject_dsp(t_myobject *x, t_signal **sp) {
}

// ╭─────────────────────────────────────╮
// │            Instanciation            │
// ╰─────────────────────────────────────╯
void myobject_new(t_myobject *x) {
}

// ─────────────────────────────────────
void myobject_free(t_myobject *x) {
}

// ─────────────────────────────────────
void myobject_setup(void) {
    myobject_class =
        class_new(gensym("myobject"), (t_newmethod)myobject_new, (t_method)myobject_free,
                  sizeof(t_myobject), CLASS_DEFAULT, A_NULL, 0);
}
