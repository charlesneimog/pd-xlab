// x.clone-object~ <count> <registered class> [arguments...]
// Build against the matching Pd headers (multichannel API, tested on Pd 0.55.2).
// Inlet 0 accepts indexed messages and the first audio input.
// Each signal outlet packs voices in index order, with native channels adjacent.
// Example: [x.clone-object~ 20 osc~ 440], message [1 880( changes channel 2.
#ifdef __cplusplus
extern "C" {
#endif
#include "m_pd.h"
#include "m_imp.h"
#include "g_canvas.h"
#ifdef __cplusplus
}
#endif
#include <limits.h>
#include <math.h>
#include <stdint.h>

#include <string.h>

typedef struct _xclone_proxy {
    t_object obj;
    t_outlet *out;
    t_object *source;
    int index;
    int port;
    struct _xclone_proxy *next;
} t_xclone_proxy;

static t_class *proxy_class;

typedef struct _xclone_object {
    t_object x_obj;
    t_sample f;
    t_pd **obj;
    int count;
    int nin, nout;
    t_sample *storage;
    size_t storage_bytes;
    t_xclone_proxy *proxies;
} t_xclone_object;

static t_class *xclone_object_class;

// Pd may reuse a connected input as soon as we allocate a new signal.
// Schedule all input snapshots before any output or temporary allocations.
typedef struct _input {
    t_sample *data;
    int channels;
} t_input;

// ─────────────────────────────────────
// CLASS_MAINSIGNALIN supplies signal inlet 0. Only create the remaining inlets.
// Preserve the original interleaving of signal and control outputs.
static int connect_outputs(t_xclone_object *x) {
    t_object *first = pd_checkobject(x->obj[0]);
    if (!first) {
        return 0;
    }
    int ports = obj_noutlets(first);
    x->nin = obj_nsiginlets(first);
    x->nout = obj_nsigoutlets(first);
    if (x->nin && !x->nout) {
        return 0;
    }
    for (int i = 0; i < x->count; ++i) {
        t_object *src = pd_checkobject(x->obj[i]);
        if (!src || obj_noutlets(src) != ports || obj_nsiginlets(src) != x->nin ||
            (x->nout && !zgetfn(x->obj[i], gensym("dsp")))) {
            return 0;
        }
        for (int j = 0; j < ports; ++j) {
            if (obj_issignaloutlet(src, j) != obj_issignaloutlet(first, j)) {
                return 0;
            }
        }
    }
    for (int j = 1; j < x->nin; ++j) {
        signalinlet_new(&x->x_obj, 0);
    }
    for (int j = 0; j < ports; ++j) {
        if (obj_issignaloutlet(first, j)) {
            outlet_new(&x->x_obj, &s_signal);
            continue;
        }
        t_outlet *out = outlet_new(&x->x_obj, &s_list);
        if (!out) {
            return 0;
        }
        for (int i = 0; i < x->count; ++i) {
            t_xclone_proxy *p = (t_xclone_proxy *)pd_new(proxy_class);
            if (!p) {
                return 0;
            }
            p->source = pd_checkobject(x->obj[i]);
            p->port = j;
            p->index = i;
            p->out = out;
            if (!obj_connect(p->source, j, &p->obj, 0)) {
                pd_free(&p->obj.ob_pd);
                return 0;
            }
            p->next = x->proxies;
            x->proxies = p;
        }
    }
    return 1;
}

// ─────────────────────────────────────
// Match clone's index prefix for control messages.
static void proxy_anything(t_xclone_proxy *p, t_symbol *s, int argc, t_atom *argv) {
    int prefix = (s == &s_list || s == &s_bang || s == &s_float || s == &s_symbol) ? 1 : 2;
    if (argc < 0 || argc > INT_MAX - prefix ||
        (size_t)(argc + prefix) > SIZE_MAX / sizeof(t_atom)) {
        return;
    }
    int n = argc + prefix;
    t_atom local[32];
    size_t bytes = n * sizeof(t_atom);
    t_atom *v = n <= 32 ? local : (t_atom *)getbytes(bytes);
    if (!v) {
        pd_error(p, "[x.clone-object~] Allocation failed");
        return;
    }
    SETFLOAT(v, p->index);
    if (prefix == 2) {
        SETSYMBOL(v + 1, s);
    }
    if (argc) {
        memcpy(v + prefix, argv, argc * sizeof(t_atom));
    }
    outlet_list(p->out, &s_list, n, v);
    if (v != local) {
        freebytes(v, bytes);
    }
}
// ─────────────────────────────────────
static void clear_inputs(t_xclone_object *x) {
    if (x->storage) {
        freebytes(x->storage, x->storage_bytes);
    }
    x->storage = NULL;
    x->storage_bytes = 0;
}

// ─────────────────────────────────────
static void silent_outputs(t_xclone_object *x, t_signal **out) {
    for (int j = 0; j < x->nout; ++j) {
        signal_setmultiout(out + j, 1);
        dsp_add_zero(out[j]->s_vec, out[j]->s_length);
    }
}

// ─────────────────────────────────────
static void xclone_object_list(t_xclone_object *x, t_symbol *s, int argc, t_atom *argv) {
    (void)s;
    if (argc < 2 || argv->a_type != A_FLOAT) {
        return;
    }
    double i = atom_getfloat(argv);
    if (!(i >= 0 && i < x->count) || i != floor(i)) {
        pd_error(x, "[x.clone-object~] Invalid instance index");
        return;
    }
    pd_forwardmess(x->obj[(int)i], argc - 1, argv + 1);
}

// ─────────────────────────────────────
static void xclone_object_dsp(t_xclone_object *x, t_signal **sp) {
    int ni = x->nin, no = x->nout;
    if (!no) {
        return;
    }
    clear_inputs(x);
    // Even a source like noise~ has the wrapper main inlet.
    t_signal **out = sp + obj_nsiginlets(&x->x_obj);
    const int len = out[0]->s_length;
    const int overlap = out[0]->s_overlap;
    const t_float sr = out[0]->s_sr;
    size_t samples = 0;
    for (int j = 0; j < ni; ++j) {
        if (sp[j]->s_isscalar) {
            continue;
        }
        int ch = sp[j]->s_nchans;
        if ((ch != 1 && ch != x->count) || sp[j]->s_length != len || ch > INT_MAX / len ||
            samples > SIZE_MAX / sizeof(t_sample) - (size_t)ch * len) {
            pd_error(x, "[x.clone-object~] Input %d requires 1 or %d channels", j + 1, x->count);
            silent_outputs(x, out);
            return;
        }
        samples += (size_t)ch * len;
    }

    size_t insize = (size_t)ni * sizeof(t_input);
    size_t vecsize = ((size_t)ni + no) * sizeof(t_signal *);
    t_input *in = ni ? (t_input *)getbytes(insize) : NULL;
    t_signal **v = (t_signal **)getbytes(vecsize);
    x->storage_bytes = samples * sizeof(t_sample);
    if (samples) {
        x->storage = (t_sample *)getbytes(x->storage_bytes);
    }
    if ((ni && !in) || !v || (samples && !x->storage)) {
        if (in) {
            freebytes(in, insize);
        }
        if (v) {
            freebytes(v, vecsize);
        }
        pd_error(x, "[x.clone-object~] DSP allocation failed");
        silent_outputs(x, out);
        return;
    }

    t_sample *cursor = x->storage;
    for (int j = 0; j < ni; ++j) {
        in[j].channels = sp[j]->s_isscalar ? 0 : sp[j]->s_nchans;
        in[j].data = cursor;
        if (in[j].channels) {
            int n = len * in[j].channels;
            dsp_add_copy(sp[j]->s_vec, cursor, n);
            cursor += n;
        }
    }

    t_symbol *dsp = gensym("dsp");
    for (int i = 0; i < x->count; ++i) {
        t_object *src = pd_checkobject(x->obj[i]);
        t_class *c = pd_class(x->obj[i]);
        for (int j = 0; j < ni; ++j) {
            t_float *scalar = obj_findsignalscalar(src, j);
            if (!in[j].channels && (j ? c->c_nopromotesig : c->c_nopromoteleft)) {
                v[j] = signal_new(1, 1, sr, scalar);
            } else {
                v[j] = signal_new(len, 1, sr, NULL);
                if (in[j].channels) {
                    int offset = in[j].channels == 1 ? 0 : i * len;
                    dsp_add_copy(in[j].data + offset, v[j]->s_vec, len);
                } else {
                    dsp_add_scalarcopy(scalar, v[j]->s_vec, len);
                }
            }
            v[j]->s_overlap = overlap;
        }

        // Multichannel classes replace the placeholder via signal_setmultiout.
        t_signal placeholder;
        memset(&placeholder, 0, sizeof(placeholder));
        placeholder.s_length = len;
        placeholder.s_overlap = overlap;
        placeholder.s_sr = sr;
        placeholder.s_nchans = -1;
        for (int j = 0; j < no; ++j) {
            v[ni + j] = c->c_multichannel ? &placeholder : signal_new(len, 1, sr, NULL);
            v[ni + j]->s_overlap = overlap;
        }
        mess1(x->obj[i], dsp, v);

        for (int j = 0; j < no; ++j) {
            t_signal *sig = v[ni + j];
            int ch = sig->s_nchans;
            int valid = sig != &placeholder && sig->s_vec && sig->s_length == len && ch > 0 &&
                        ch <= (INT_MAX / 2) / len / x->count;
            if (!i) {
                signal_setmultiout(out + j, valid ? ch * x->count : 1);
            }
            if (valid && out[j]->s_nchans == ch * x->count) {
                dsp_add_copy(sig->s_vec, out[j]->s_vec + (size_t)i * ch * len, ch * len);
            } else {
                pd_error(x, "[x.clone-object~] Invalid signal width on voice %d outlet %d", i, j);
                if (!i) {
                    dsp_add_zero(out[j]->s_vec, out[j]->s_nchans * len);
                } else if (out[j]->s_nchans % x->count == 0) {
                    int width = out[j]->s_nchans / x->count * len;
                    dsp_add_zero(out[j]->s_vec + (size_t)i * width, width);
                }
            }
        }
        // Reuse temporary vectors only after the copy operations are scheduled.
        for (int j = 0; j < ni + no; ++j) {
            if (v[j] != &placeholder) {
                signal_makereusable(v[j]);
            }
        }
    }
    if (in) {
        freebytes(in, insize);
    }
    freebytes(v, vecsize);
}

// ─────────────────────────────────────
static void *xclone_object_new(t_symbol *s, int argc, t_atom *argv) {
    (void)s;
    if (argc < 2 || argv[0].a_type != A_FLOAT || argv[1].a_type != A_SYMBOL) {
        pd_error(NULL, "[x.clone-object~] Expected <count> <object> [args...]");
        return NULL;
    }

    double n = atom_getfloat(argv);
    t_symbol *name = atom_getsymbol(argv + 1);
    if (!(n >= 1 && n <= INT_MAX) || n != floor(n) || (size_t)n > SIZE_MAX / sizeof(t_pd *)) {
        pd_error(NULL, "[x.clone-object~] Invalid clone count");
        return NULL;
    }

    if (!zgetfn(&pd_objectmaker, name)) {
        pd_error(NULL, "[x.clone-object~] Unknown object '%s'", name->s_name);
        return NULL;
    }

    t_xclone_object *x = (t_xclone_object *)pd_new(xclone_object_class);
    if (!x) {
        return NULL;
    }

    x->storage = NULL;
    x->proxies = NULL;
    x->count = (int)n;
    x->obj = (t_pd **)getbytes(x->count * sizeof(*x->obj));
    if (!x->obj) {
        pd_error(x, "[x.clone-object~] Allocation failed");
        pd_free(&x->x_obj.ob_pd);
        return NULL;
    }

    for (int i = 0; i < x->count; ++i) {
        x->obj[i] = NULL;
    }

    for (int i = 0; i < x->count; ++i) {
        pd_this->pd_newest = NULL;
        pd_typedmess(&pd_objectmaker, name, argc - 2, argv + 2);
        x->obj[i] = pd_newest();
        if (!x->obj[i]) {
            pd_error(x, "[x.clone-object~] Failed to create '%s' at index %d", name->s_name, i);
            pd_free(&x->x_obj.ob_pd);
            return NULL;
        }
    }
    if (!connect_outputs(x)) {
        pd_error(x,
                 "[x.clone-object~] Cannot connect '%s' (check port layout and DSP method; signal "
                 "sinks unsupported)",
                 name->s_name);
        pd_free(&x->x_obj.ob_pd);
        return NULL;
    }
    return x;
}

// ─────────────────────────────────────
static void xclone_object_free(t_xclone_object *x) {
    clear_inputs(x);
    while (x->proxies) {
        t_xclone_proxy *p = x->proxies;
        x->proxies = p->next;
        obj_disconnect(p->source, p->port, &p->obj, 0);
        pd_free(&p->obj.ob_pd);
    }
    if (!x->obj) {
        return;
    }

    for (int i = x->count; i > 0; --i) {
        if (x->obj[i - 1]) {
            pd_free(x->obj[i - 1]);
        }
    }

    freebytes(x->obj, x->count * sizeof(*x->obj));
}

// ─────────────────────────────────────
extern "C" void setup_x0x2eclone0x2dobject_tilde(void) {
    proxy_class = class_new(gensym("_xclone_object_proxy"), NULL, NULL, sizeof(t_xclone_proxy),
                            CLASS_PD, A_NULL);
    class_addanything(proxy_class, (t_method)proxy_anything);
    xclone_object_class =
        class_new(gensym("x.clone-object~"), (t_newmethod)xclone_object_new,
                  (t_method)xclone_object_free, sizeof(t_xclone_object),
                  CLASS_MULTICHANNEL | CLASS_NOPROMOTESIG | CLASS_NOPROMOTELEFT, A_GIMME, 0);
    CLASS_MAINSIGNALIN(xclone_object_class, t_xclone_object, f);
    class_addmethod(xclone_object_class, (t_method)xclone_object_dsp, gensym("dsp"), A_CANT, 0);
    class_addlist(xclone_object_class, (t_method)xclone_object_list);
}
