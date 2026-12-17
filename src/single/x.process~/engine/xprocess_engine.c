#include "xprocess_engine.h"

#include <z_libpd.h>
#include <g_canvas.h>

#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    t_pdinstance *instance;
    t_canvas *patch;
    int inputs;
    int outputs;
    int sample_rate;
    xprocess_engine_print_hook print;
    void *user;
} xprocess_engine;

static pthread_once_t xprocess_init_once = PTHREAD_ONCE_INIT;
static int xprocess_init_result = -1;

static void xprocess_discard_print(const char *text) {
    (void)text;
}

static void xprocess_init_libpd(void) {
    libpd_set_printhook(xprocess_discard_print);
    xprocess_init_result = libpd_init();
    if (libpd_blocksize() != XPROCESS_ENGINE_BLOCK_SIZE) {
        xprocess_init_result = -1;
    }
}

int xprocess_engine_init(void) {
    if (pthread_once(&xprocess_init_once, xprocess_init_libpd) != 0) {
        return -1;
    }
    return xprocess_init_result;
}

static t_pdinstance *xprocess_enter(xprocess_engine *engine) {
    t_pdinstance *previous = libpd_this_instance();
    libpd_set_instance(engine->instance);
    return previous;
}

static void xprocess_print(const char *text) {
    xprocess_engine *engine = libpd_get_instancedata();
    if (engine && engine->print) {
        engine->print(engine->user, text);
    }
}

void *xprocess_engine_new(int inputs, int outputs, xprocess_engine_print_hook print, void *user) {
    const int max_channels = INT_MAX / (XPROCESS_ENGINE_BLOCK_SIZE * sizeof(t_sample));
    if (inputs < 0 || outputs < 0 || inputs > max_channels || outputs > max_channels || xprocess_engine_init() != 0) {
        return NULL;
    }

    xprocess_engine *engine = calloc(1, sizeof(*engine));
    if (!engine) {
        return NULL;
    }

    t_pdinstance *previous = libpd_this_instance();
    engine->instance = libpd_new_instance();
    if (!engine->instance) {
        libpd_set_instance(previous);
        free(engine);
        return NULL;
    }

    engine->inputs = inputs;
    engine->outputs = outputs;
    engine->print = print;
    engine->user = user;
    libpd_set_instancedata(engine, NULL);
    libpd_set_printhook(xprocess_print);
    libpd_set_instance(previous);
    return engine;
}

int xprocess_engine_open(void *handle, const char *filename, const char *directory, size_t path_count,
                         const char *const *paths) {
    xprocess_engine *engine = handle;
    /* Pd's file reader checks the last four characters for legacy file types. */
    if (!engine || !filename || strlen(filename) < 4 || !directory || (path_count && !paths)) {
        return -1;
    }

    xprocess_engine_close(engine);
    t_pdinstance *previous = xprocess_enter(engine);
    libpd_clear_search_path();
    for (size_t i = 0; i < path_count; ++i) {
        if (paths[i]) {
            libpd_add_to_search_path(paths[i]);
        }
    }
    engine->patch = libpd_openfile(filename, directory);
    libpd_set_instance(previous);
    return engine->patch ? 0 : -1;
}

void xprocess_engine_close(void *handle) {
    xprocess_engine *engine = handle;
    if (!engine || !engine->patch) {
        return;
    }

    t_pdinstance *previous = xprocess_enter(engine);
    /* A patch can close itself. Leave Pd's internal canvases to instance cleanup. */
    for (t_canvas *canvas = pd_getcanvaslist(); canvas; canvas = canvas->gl_next) {
        if (canvas == engine->patch) {
            libpd_closefile(canvas);
            break;
        }
    }
    engine->patch = NULL;
    libpd_set_instance(previous);
}

void xprocess_engine_free(void *handle) {
    xprocess_engine *engine = handle;
    if (!engine) {
        return;
    }

    xprocess_engine_close(engine);
    t_pdinstance *previous = xprocess_enter(engine);
    if (previous == engine->instance) {
        previous = libpd_main_instance();
    }
    libpd_set_printhook(xprocess_discard_print);
    libpd_set_instancedata(NULL, NULL);
    libpd_free_instance(engine->instance);
    libpd_set_instance(previous);
    free(engine);
}

int xprocess_engine_send(void *handle, const char *receiver, const char *selector, int argc,
                         const xprocess_engine_atom *argv) {
    xprocess_engine *engine = handle;
    t_atom local[16];
    if (!engine || !receiver || !*receiver || !selector || !*selector || argc < 0 ||
        (argc && !argv) || (size_t)argc > SIZE_MAX / sizeof(t_atom)) {
        return -1;
    }

    t_atom *atoms = local;
    if ((size_t)argc > sizeof(local) / sizeof(*local)) {
        atoms = malloc((size_t)argc * sizeof(*atoms));
        if (!atoms) {
            return -1;
        }
    }

    t_pdinstance *previous = xprocess_enter(engine);
    int result = -1;
    for (int i = 0; i < argc; ++i) {
        if (argv[i].type == XPROCESS_ENGINE_FLOAT) {
            libpd_set_float(atoms + i, argv[i].value.number);
        } else if (argv[i].type == XPROCESS_ENGINE_SYMBOL && argv[i].value.symbol) {
            libpd_set_symbol(atoms + i, argv[i].value.symbol);
        } else {
            goto done;
        }
    }
    result = libpd_message(receiver, selector, argc, atoms);

done:
    libpd_set_instance(previous);
    if (atoms != local) {
        free(atoms);
    }
    return result;
}

int xprocess_engine_process(void *handle, int sample_rate, int ticks, const float *input, float *output) {
    xprocess_engine *engine = handle;
    if (!engine || sample_rate <= 0 || ticks < 0 ||
        (ticks > 0 && ((!input && engine->inputs) || (!output && engine->outputs)))) {
        return -1;
    }

    t_pdinstance *previous = xprocess_enter(engine);
    int result = 0;
    if (engine->sample_rate != sample_rate) {
        result = libpd_init_audio(engine->inputs, engine->outputs, sample_rate);
        if (result == 0 && engine->sample_rate == 0) {
            t_atom enabled;
            libpd_set_float(&enabled, 1);
            result = libpd_message("pd", "dsp", 1, &enabled);
        }
        if (result == 0) {
            engine->sample_rate = sample_rate;
        }
    }
    if (result == 0 && ticks > 0) {
        result = libpd_process_float(ticks, input, output);
    }
    libpd_set_instance(previous);
    return result;
}
