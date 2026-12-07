#include <m_pd.h>
#include <math.h>
#include <string.h>

static t_class *msgafter_class;

typedef struct _msgafter t_msgafter;

// ─────────────────────────────────────
typedef struct _msgafter_event {
    t_msgafter *owner;
    t_clock *clock;
    struct _msgafter_event *next;
    int argc;
    t_atom *argv;
} t_msgafter_event;

// ─────────────────────────────────────
struct _msgafter {
    t_object obj;
    t_outlet *out;
    t_msgafter_event *events;
};

// ╭─────────────────────────────────────╮
// │               Methods               │
// ╰─────────────────────────────────────╯
static void msgafter_event_free(t_msgafter_event *event) {
    clock_free(event->clock);
    if (event->argv) {
        freebytes(event->argv, event->argc * sizeof(t_atom));
    }

    freebytes(event, sizeof(t_msgafter_event));
}

// ─────────────────────────────────────
static void msgafter_tick(t_msgafter_event *event) {
    t_msgafter *x = event->owner;
    t_msgafter_event **current = &x->events;
    while (*current && *current != event) {
        current = &(*current)->next;
    }

    if (*current == event) {
        *current = event->next;
    }

    if (event->argc == 0) {
        outlet_bang(x->out);
    } else if (event->argv[0].a_type == A_SYMBOL) {
        outlet_anything(x->out, atom_getsymbol(event->argv), event->argc - 1, event->argv + 1);
    } else if (event->argc == 1) {
        outlet_float(x->out, atom_getfloat(event->argv));
    } else {
        outlet_list(x->out, &s_list, event->argc, event->argv);
    }
    msgafter_event_free(event);
}

// ─────────────────────────────────────
static void msgafter_list(t_msgafter *x, t_symbol *s, int argc, t_atom *argv) {
    (void)s;
    if (argc < 1 || argv[0].a_type != A_FLOAT) {
        pd_error(x, "[x.message-delay] expected delay followed by message");
        return;
    }

    double delay = atom_getfloat(argv);
    if (!isfinite(delay) || delay < 0) {
        pd_error(x, "[x.message-delay] invalid delay");
        return;
    }

    for (int i = 1; i < argc; i++) {
        if (argv[i].a_type != A_FLOAT && argv[i].a_type != A_SYMBOL) {
            pd_error(x, "[x.message-delay] unsupported atom type");
            return;
        }
    }
    t_msgafter_event *event = getbytes(sizeof(t_msgafter_event));

    if (!event) {
        pd_error(x, "[x.message-delay] allocation failed");
        return;
    }

    event->owner = x;
    event->argc = argc - 1;
    event->argv = NULL;

    if (event->argc > 0) {
        size_t bytes = event->argc * sizeof(t_atom);
        event->argv = getbytes(bytes);
        if (!event->argv) {
            freebytes(event, sizeof(t_msgafter_event));
            pd_error(x, "[x.message-delay] allocation failed");
            return;
        }
        memcpy(event->argv, argv + 1, bytes);
    }

    event->clock = clock_new(event, (t_method)msgafter_tick);
    event->next = x->events;
    x->events = event;
    clock_delay(event->clock, delay);
}

// ─────────────────────────────────────
static void msgafter_float(t_msgafter *x, t_floatarg f) {
    t_atom atom;
    SETFLOAT(&atom, f);
    msgafter_list(x, &s_list, 1, &atom);
}

// ─────────────────────────────────────
static void msgafter_clear(t_msgafter *x) {
    while (x->events) {
        t_msgafter_event *event = x->events;
        x->events = event->next;
        msgafter_event_free(event);
    }
}

// ╭─────────────────────────────────────╮
// │            Instantiation            │
// ╰─────────────────────────────────────╯
static void *msgafter_new(void) {
    t_msgafter *x = (t_msgafter *)pd_new(msgafter_class);
    x->events = NULL;
    x->out = outlet_new(&x->obj, &s_anything);
    return x;
}

// ─────────────────────────────────────
static void msgafter_free(t_msgafter *x) {
    msgafter_clear(x);
}

// ─────────────────────────────────────
void setup_x0x2emessage0x2ddelay(void) {
    msgafter_class = class_new(gensym("x.message-delay"), (t_newmethod)msgafter_new,
                               (t_method)msgafter_free, sizeof(t_msgafter), CLASS_DEFAULT, A_NULL);

    class_addlist(msgafter_class, msgafter_list);
    class_addfloat(msgafter_class, msgafter_float);
    class_addmethod(msgafter_class, (t_method)msgafter_clear, gensym("clear"), A_NULL);
}
