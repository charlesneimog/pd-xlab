#include <m_pd.h>
#include <z_libpd.h>

static t_class *xprocess_class;

typedef struct _xprocess {
    t_object x_obj;
    t_pdinstance *pd;
    t_canvas *canvas;

    void *patch;

} t_xprocess;

// ─────────────────────────────────────
static void xprocess_printhook(const char *s) {
    post(s);
}

// ─────────────────────────────────────
static void xprocess_open(t_xprocess *x, t_symbol *filename) {
    if (!x->pd) {
        return;
    }

    char directory[MAXPDSTRING];
    char *basename = NULL;
    int fd = canvas_open(x->canvas, filename->s_name, "", directory, &basename, MAXPDSTRING, 0);
    if (fd < 0) {
        pd_error(x, "[x.process] File not found: %s", filename->s_name);
        return;
    }
    sys_close(fd);
    t_pdinstance *parent = libpd_this_instance();
    libpd_set_instance(x->pd);
    if (x->patch) {
        libpd_closefile(x->patch);
    }

    // x->patch = libpd_openfile(basename, directory);
    // libpd_set_instance(parent);
    // if (!x->patch) {
    //     pd_error(x, "[x.process] Failed to open patch");
    // }
}

// ─────────────────────────────────────
static void *xprocess_new(t_symbol *s, int argc, t_atom *argv) {
    t_pdinstance *host = libpd_this_instance();
    t_xprocess *x = (t_xprocess *)pd_new(xprocess_class);
    x->pd = libpd_new_instance();
    if (!x->pd) {
        pd_error(x, "[x.process] Failed to create instance");
        return nullptr;
    }

    // open patch
    if (argc > 0 && argv->a_type == A_SYMBOL) {
        t_symbol *patchname = atom_getsymbol(argv);
        xprocess_open(x, patchname);
    }

    libpd_set_instance(host);
    return x;
}

// ─────────────────────────────────────
static void xprocess_free(t_xprocess *x) {
    t_pdinstance *host = libpd_this_instance();
    if (x->pd) {
        libpd_free_instance(x->pd);
        libpd_set_instance(host);
    }
}

// ─────────────────────────────────────
extern "C" void setup_x0x2eprocess(void) {
    xprocess_class =
        class_new(gensym("x.process"), (t_newmethod)xprocess_new, (t_method)xprocess_free,
                  sizeof(t_xprocess), CLASS_DEFAULT, A_GIMME, 0);
}
