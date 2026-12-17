#include <m_pd.h>
#include <g_canvas.h>

#include "xprocess_engine.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static t_class *xprocess_class;

typedef struct {
    t_object object;
    t_canvas *canvas;
    t_float signal;
    void *engine;
    int sample_rate;
    int cursor;
    float input[XPROCESS_ENGINE_BLOCK_SIZE];
    float output[XPROCESS_ENGINE_BLOCK_SIZE];
} t_xprocess;

typedef struct {
    const char **paths;
    size_t count;
    size_t capacity;
    int failed;
} t_xprocess_paths;

static void xprocess_print(void *user, const char *text) {
    (void)user;
    startpost("%s", text);
}

static void xprocess_reset_buffers(t_xprocess *x) {
    x->cursor = 0;
    memset(x->input, 0, sizeof(x->input));
    memset(x->output, 0, sizeof(x->output));
}

static int xprocess_collect_path(const char *path, void *user) {
    t_xprocess_paths *list = user;
    if (list->count == list->capacity) {
        if (list->capacity > SIZE_MAX / 2 / sizeof(*list->paths)) {
            list->failed = 1;
            return 0;
        }
        size_t capacity = list->capacity ? 2 * list->capacity : 8;
        const char **paths = realloc(list->paths, capacity * sizeof(*paths));
        if (!paths) {
            list->failed = 1;
            return 0;
        }
        list->paths = paths;
        list->capacity = capacity;
    }

    size_t length = strlen(path) + 1;
    char *copy = malloc(length);
    if (!copy) {
        list->failed = 1;
        return 0;
    }
    memcpy(copy, path, length);
    list->paths[list->count++] = copy;
    return 1;
}

static void xprocess_open(t_xprocess *x, t_symbol *filename) {
    char directory[MAXPDSTRING];
    char *basename;
    int fd =
        canvas_open(x->canvas, filename->s_name, "", directory, &basename, sizeof(directory), 1);
    if (fd < 0) {
        pd_error(x, "[x.process~] File not found: %s", filename->s_name);
        return;
    }
    sys_close(fd);

    t_xprocess_paths list = {0};
    canvas_path_iterate(x->canvas, xprocess_collect_path, &list);
    if (list.failed) {
        pd_error(x, "[x.process~] Could not copy the host's search paths");
    } else {
        xprocess_reset_buffers(x);
        if (xprocess_engine_open(x->engine, basename, directory, list.count, list.paths) != 0) {
            pd_error(x, "[x.process~] Could not open patch: %s", filename->s_name);
        }
    }
    for (size_t i = 0; i < list.count; ++i) {
        free((void *)list.paths[i]);
    }
    free(list.paths);
}

static void xprocess_close(t_xprocess *x) {
    xprocess_engine_close(x->engine);
    xprocess_reset_buffers(x);
}

static void xprocess_send(t_xprocess *x, t_symbol *message, int argc, t_atom *argv) {
    (void)message;
    if (argc == 0 || argv[0].a_type != A_SYMBOL) {
        pd_error(x, "[x.process~] send requires a receiver name");
        return;
    }

    const char *receiver = atom_getsymbol(argv++)->s_name;
    --argc;
    const char *selector = "bang";
    if (argc && argv[0].a_type == A_SYMBOL) {
        selector = atom_getsymbol(argv++)->s_name;
        --argc;
    } else if (argc) {
        selector = (argc == 1 ? "float" : "list");
    }

    xprocess_engine_atom *atoms = NULL;
    if (argc) {
        if ((size_t)argc > SIZE_MAX / sizeof(*atoms) ||
            !(atoms = getbytes((size_t)argc * sizeof(*atoms)))) {
            pd_error(x, "[x.process~] Could not allocate message");
            return;
        }
    }
    for (int i = 0; i < argc; ++i) {
        if (argv[i].a_type == A_FLOAT) {
            atoms[i].type = XPROCESS_ENGINE_FLOAT;
            atoms[i].value.number = (float)atom_getfloat(argv + i);
        } else if (argv[i].a_type == A_SYMBOL) {
            atoms[i].type = XPROCESS_ENGINE_SYMBOL;
            atoms[i].value.symbol = atom_getsymbol(argv + i)->s_name;
        } else {
            pd_error(x, "[x.process~] send accepts floats and symbols");
            freebytes(atoms, (size_t)argc * sizeof(*atoms));
            return;
        }
    }

    if (xprocess_engine_send(x->engine, receiver, selector, argc, atoms) != 0) {
        pd_error(x, "[x.process~] Could not send to %s", receiver);
    }
    if (atoms) {
        freebytes(atoms, (size_t)argc * sizeof(*atoms));
    }
}

static t_int *xprocess_perform(t_int *w) {
    t_xprocess *x = (t_xprocess *)w[1];
    const t_sample *input = (const t_sample *)w[2];
    t_sample *output = (t_sample *)w[3];
    int frames = (int)w[4];
    const int block_size = XPROCESS_ENGINE_BLOCK_SIZE;

    if (frames % block_size) {
        /* Buffer sub-blocks to one libpd tick. This path adds one tick of delay. */
        for (int i = 0; i < frames; ++i) {
            x->input[x->cursor] = (float)input[i];
            output[i] = (t_sample)x->output[x->cursor++];
            if (x->cursor == block_size) {
                if (xprocess_engine_process(x->engine, x->sample_rate, 1, x->input, x->output) !=
                    0) {
                    memset(x->output, 0, sizeof(x->output));
                }
                x->cursor = 0;
            }
        }
    } else {
#if PD_FLOATSIZE == 32
        if (xprocess_engine_process(x->engine, x->sample_rate, frames / block_size, input,
                                    output) != 0) {
            memset(output, 0, (size_t)frames * sizeof(*output));
        }
#else
        for (int offset = 0; offset < frames; offset += block_size) {
            for (int i = 0; i < block_size; ++i) {
                x->input[i] = (float)input[offset + i];
            }
            if (xprocess_engine_process(x->engine, x->sample_rate, 1, x->input, x->output) != 0) {
                memset(x->output, 0, sizeof(x->output));
            }
            for (int i = 0; i < block_size; ++i) {
                output[offset + i] = (t_sample)x->output[i];
            }
        }
#endif
    }
    return w + 5;
}

static void xprocess_dsp(t_xprocess *x, t_signal **signals) {
    x->sample_rate = (int)signals[0]->s_sr;
    xprocess_reset_buffers(x);
    if (xprocess_engine_process(x->engine, x->sample_rate, 0, NULL, NULL) != 0) {
        pd_error(x, "[x.process~] Could not configure audio");
        dsp_add_zero(signals[1]->s_vec, signals[1]->s_n);
        return;
    }
    dsp_add(xprocess_perform, 4, (t_int)x, (t_int)signals[0]->s_vec, (t_int)signals[1]->s_vec,
            (t_int)signals[0]->s_n);
}

static void xprocess_free(t_xprocess *x) {
    xprocess_engine_free(x->engine);
}

static void *xprocess_new(t_symbol *name, int argc, t_atom *argv) {
    (void)name;
    t_xprocess *x = (t_xprocess *)pd_new(xprocess_class);
    x->canvas = canvas_getcurrent();
    x->engine = xprocess_engine_new(1, 1, xprocess_print, NULL);
    x->sample_rate = (int)sys_getsr();
    if (x->sample_rate <= 0) {
        x->sample_rate = DEFAULTSRATE;
    }
    if (!x->engine || xprocess_engine_process(x->engine, x->sample_rate, 0, NULL, NULL) != 0) {
        pd_error(x, "[x.process~] Could not create private Pd instance");
        pd_free((t_pd *)x);
        return NULL;
    }

    outlet_new(&x->object, &s_signal);
    if (argc > 0 && argv[0].a_type == A_SYMBOL) {
        xprocess_open(x, atom_getsymbol(argv));
    }
    return x;
}

void setup_x0x2eprocess_tilde(void) {
    t_class *c = class_new(gensym("x.process~"), (t_newmethod)xprocess_new, (t_method)xprocess_free,
                           sizeof(t_xprocess), CLASS_DEFAULT, A_GIMME, 0);
    xprocess_class = c;
    CLASS_MAINSIGNALIN(c, t_xprocess, signal);
    class_addmethod(c, (t_method)xprocess_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(c, (t_method)xprocess_open, gensym("open"), A_SYMBOL, 0);
    class_addmethod(c, (t_method)xprocess_close, gensym("close"), 0);
    class_addmethod(c, (t_method)xprocess_send, gensym("send"), A_GIMME, 0);
}
