#ifndef XPROCESS_ENGINE_H
#define XPROCESS_ENGINE_H

#include <stddef.h>

#if defined(_WIN32)
/* The DLL's definition file supplies the export list. */
#if !defined(xprocess_engine_EXPORTS)
#define XPROCESS_ENGINE_API __declspec(dllimport)
#else
#define XPROCESS_ENGINE_API
#endif
#else
#define XPROCESS_ENGINE_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum { XPROCESS_ENGINE_BLOCK_SIZE = 64 };
typedef enum { XPROCESS_ENGINE_FLOAT, XPROCESS_ENGINE_SYMBOL } xprocess_engine_atom_type;

typedef struct {
    xprocess_engine_atom_type type;
    union {
        float number;
        const char *symbol;
    } value;
} xprocess_engine_atom;

/* Called synchronously during engine calls. The callback must not reenter the engine. */
typedef void (*xprocess_engine_print_hook)(void *user, const char *text);

/* Status functions return 0 on success and -1 on failure. */
XPROCESS_ENGINE_API int xprocess_engine_init(void);

/* Serialize calls on each handle, including free. Distinct handles own distinct Pd instances. */
XPROCESS_ENGINE_API void *xprocess_engine_new(int inputs, int outputs, xprocess_engine_print_hook print, void *user);

/* Replace the current patch and search paths. Pd searches the patch's own directory
 * and the supplied paths. The engine copies the paths during this call. */
XPROCESS_ENGINE_API int xprocess_engine_open(void *engine, const char *filename, const char *directory,
                                            size_t path_count, const char *const *paths);
XPROCESS_ENGINE_API void xprocess_engine_close(void *engine);
XPROCESS_ENGINE_API void xprocess_engine_free(void *engine);

XPROCESS_ENGINE_API int xprocess_engine_send(void *engine, const char *receiver, const char *selector, int argc,
                                            const xprocess_engine_atom *argv);

/* Each tick is 64 frames of interleaved float audio. Pass zero ticks to configure
 * the sample rate without advancing the engine. Configure audio before opening a
 * patch if its loadbang needs the sample rate or channel counts. */
XPROCESS_ENGINE_API int xprocess_engine_process(void *engine, int sample_rate, int ticks, const float *input,
                                               float *output);

#ifdef __cplusplus
}
#endif

#endif
