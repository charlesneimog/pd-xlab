#include "m_pd.h"

#include "Breakpoint.h"
#include "PartialList.h"
#include "Synthesizer.h"

#include <cmath>
#include <cstddef>
#include <exception>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

static t_class *loris_synth_class;

// ─────────────────────────────────────
typedef struct _loris_synth {
    t_object x_obj;

    Loris::PartialList *partials;
    Loris::Partial *current_partial;
    std::thread *worker;
    std::vector<t_sample> *audio;

    double sr;
    double render_sr;
    double position;
    double fade_time;

    bool receiving;
    bool playing;
    bool autoplay;
    bool discard_render;

    t_outlet *out;
} t_loris_synth;

// ─────────────────────────────────────
typedef struct _loris_synth_result {
    std::vector<t_sample> audio;
    std::string error;
    double sr;
} t_loris_synth_result;

// ─────────────────────────────────────
// Executed on the Pd scheduler thread.
static void loris_synth_output(t_pd *obj, void *data) {
    std::unique_ptr<t_loris_synth_result> result(static_cast<t_loris_synth_result *>(data));

    // Message canceled by pd_queue_cancel().
    if (!obj) {
        return;
    }

    auto *x = reinterpret_cast<t_loris_synth *>(obj);

    if (x->worker->joinable()) {
        x->worker->join();
    }

    if (x->discard_render) {
        return;
    }

    if (!result->error.empty()) {
        pd_error(x, "[x.loris.synth~] %s", result->error.c_str());
        return;
    }

    x->audio->swap(result->audio);
    x->render_sr = result->sr;
    x->position = 0;
    x->playing = x->autoplay && !x->audio->empty();
}

// ─────────────────────────────────────
// Executed entirely on the worker thread.
static void loris_synth_worker(t_pdinstance *instance, t_pd *obj,
                               std::unique_ptr<Loris::PartialList> partials, double sr,
                               double fade_time) {
    std::unique_ptr<t_loris_synth_result> result(new t_loris_synth_result);
    result->sr = sr;

    try {
        // Remove empty partials before calling Loris.
        for (auto p = partials->begin(); p != partials->end();) {
            if (p->size() == 0) {
                p = partials->erase(p);
            } else {
                ++p;
            }
        }

        if (!partials->empty()) {
            std::vector<double> rendered;
            Loris::Synthesizer synthesizer(sr, rendered, fade_time);
            synthesizer.synthesize(partials->begin(), partials->end());
            // Convert to Pd's sample type outside the DSP thread.
            result->audio.assign(rendered.begin(), rendered.end());
        }

    } catch (const std::exception &e) {
        result->error = e.what();

    } catch (...) {
        result->error = "unknown synthesis error";
    }

    pd_queue_mess(instance, obj, result.release(), loris_synth_output);
}

// ╭─────────────────────────────────────╮
// │               Methods               │
// ╰─────────────────────────────────────╯
static void loris_synth_begin(t_loris_synth *x) {
    x->partials->clear();
    x->current_partial = nullptr;
    x->receiving = false;

    if (x->worker->joinable()) {
        pd_error(x, "[x.loris.synth~] synthesis already running");
        return;
    }

    x->receiving = true;
}

// ─────────────────────────────────────
static void loris_synth_partial(t_loris_synth *x, t_floatarg f) {
    if (!x->receiving) {
        return;
    }

    const double label = f;

    if (!std::isfinite(label) || std::floor(label) != label ||
        label < std::numeric_limits<int>::min() || label > std::numeric_limits<int>::max()) {
        pd_error(x, "[x.loris.synth~] invalid partial label");
        x->receiving = false;
        x->current_partial = nullptr;
        return;
    }

    try {
        x->partials->push_back(Loris::Partial());
        x->current_partial = &x->partials->back();
        x->current_partial->setLabel(static_cast<int>(label));

    } catch (const std::exception &e) {
        x->receiving = false;
        x->current_partial = nullptr;
        pd_error(x, "[x.loris.synth~] %s", e.what());
    }
}

// ─────────────────────────────────────
static void loris_synth_points(t_loris_synth *x, t_symbol *, int argc, t_atom *argv) {
    if (!x->receiving) {
        return;
    }

    if (!x->current_partial || argc % 5 != 0) {
        pd_error(x, "[x.loris.synth~] invalid breakpoint data");
        x->receiving = false;
        x->current_partial = nullptr;
        return;
    }

    for (int i = 0; i < argc; ++i) {
        if (argv[i].a_type != A_FLOAT || !std::isfinite(atom_getfloat(argv + i))) {
            pd_error(x, "[x.loris.synth~] expected numeric breakpoint values");
            x->receiving = false;
            x->current_partial = nullptr;
            return;
        }
    }

    try {
        for (int i = 0; i < argc; i += 5) {
            const double time = atom_getfloat(argv + i);
            const double frequency = atom_getfloat(argv + i + 1);
            const double amplitude = atom_getfloat(argv + i + 2);
            const double phase = atom_getfloat(argv + i + 3);
            const double bandwidth = atom_getfloat(argv + i + 4);

            if (time < 0 || frequency < 0 || amplitude < 0 || bandwidth < 0 || bandwidth > 1) {
                pd_error(x, "[x.loris.synth~] invalid breakpoint values");
                x->receiving = false;
                x->current_partial = nullptr;
                return;
            }

            // Loris constructor order: frequency, amplitude, bandwidth, phase.
            Loris::Breakpoint bp(frequency, amplitude, bandwidth, phase);

            x->current_partial->insert(time, bp);
        }

    } catch (const std::exception &e) {
        x->receiving = false;
        x->current_partial = nullptr;
        pd_error(x, "[x.loris.synth~] %s", e.what());
    }
}

// ─────────────────────────────────────
static void loris_synth_finish(t_loris_synth *x) {
    if (!x->receiving) {
        return;
    }

    x->receiving = false;
    x->current_partial = nullptr;

    if (x->worker->joinable()) {
        pd_error(x, "[x.loris.synth~] synthesis already running");
        return;
    }

    const double sr = sys_getsr();

    if (!std::isfinite(sr) || sr <= 0) {
        pd_error(x, "[x.loris.synth~] invalid sample rate");
        return;
    }

    try {
        Loris::PartialList *next = new Loris::PartialList;
        std::unique_ptr<Loris::PartialList> partials(x->partials);
        x->partials = next;

        x->playing = false;
        x->position = 0;
        x->autoplay = true;
        x->discard_render = false;

        *x->worker = std::thread(loris_synth_worker, pd_this, &x->x_obj.ob_pd, std::move(partials),
                                 sr, x->fade_time);

    } catch (const std::exception &e) {
        pd_error(x, "[x.loris.synth~] %s", e.what());
    }
}

// ─────────────────────────────────────
static void loris_synth_play(t_loris_synth *x) {
    if (x->worker->joinable()) {
        if (!x->discard_render) {
            x->autoplay = true;
        }
        return;
    }

    x->position = 0;
    x->playing = !x->audio->empty();
}

// ─────────────────────────────────────
static void loris_synth_stop(t_loris_synth *x) {
    x->playing = false;
    x->autoplay = false;
    x->position = 0;
}

// ─────────────────────────────────────
static void loris_synth_clear(t_loris_synth *x) {
    loris_synth_stop(x);

    x->discard_render = true;
    x->receiving = false;
    x->current_partial = nullptr;

    x->partials->clear();
    x->audio->clear();
    x->render_sr = 0;
}

// ─────────────────────────────────────
static void loris_synth_fadetime(t_loris_synth *x, t_floatarg f) {
    if (!std::isfinite(f) || f <= 0) {
        pd_error(x, "[x.loris.synth~] expected positive fade time in seconds");
        return;
    }

    x->fade_time = f;
}

// ╭─────────────────────────────────────╮
// │                 DSP                 │
// ╰─────────────────────────────────────╯
static t_int *loris_synth_perform(t_int *w) {
    auto *x = reinterpret_cast<t_loris_synth *>(w[1]);
    auto *out = reinterpret_cast<t_sample *>(w[2]);
    int n = static_cast<int>(w[3]);

    const std::size_t size = x->audio->size();
    const t_sample *audio = x->audio->data();

    double position = x->position;
    const double step = x->render_sr / x->sr;

    for (int i = 0; i < n; ++i) {
        if (!x->playing || position >= static_cast<double>(size)) {
            out[i] = 0;
            x->playing = false;
            continue;
        }

        const std::size_t index = static_cast<std::size_t>(position);
        const double fraction = position - static_cast<double>(index);

        // Interpolate if the DSP sample rate has changed since rendering.
        const t_sample a = audio[index];
        const t_sample b = index + 1 < size ? audio[index + 1] : 0;
        out[i] = static_cast<t_sample>(a + fraction * (b - a));
        position += step;
    }

    x->position = position;

    return w + 4;
}

// ─────────────────────────────────────
static void loris_synth_dsp(t_loris_synth *x, t_signal **sp) {
    x->sr = sp[0]->s_sr;
    dsp_add(loris_synth_perform, 3, x, sp[0]->s_vec, sp[0]->s_n);
}

// ╭─────────────────────────────────────╮
// │            Instantiation            │
// ╰─────────────────────────────────────╯
static void *loris_synth_new(void) {
    auto *x = reinterpret_cast<t_loris_synth *>(pd_new(loris_synth_class));

    x->partials = new Loris::PartialList;
    x->current_partial = nullptr;
    x->worker = new std::thread;
    x->audio = new std::vector<t_sample>;

    x->sr = sys_getsr();
    x->render_sr = 0;
    x->position = 0;
    x->fade_time = 0.001;

    x->receiving = false;
    x->playing = false;
    x->autoplay = true;
    x->discard_render = false;

    x->out = outlet_new(&x->x_obj, &s_signal);

    return x;
}

// ─────────────────────────────────────
static void loris_synth_free(t_loris_synth *x) {
    if (x->worker->joinable()) {
        x->worker->join();
    }

    pd_queue_cancel(&x->x_obj.ob_pd);

    delete x->worker;
    delete x->partials;
    delete x->audio;
}

// ─────────────────────────────────────
extern "C" void setup_x0x2eloris0x2esynth_tilde(void) {
    loris_synth_class =
        class_new(gensym("x.loris.synth~"), (t_newmethod)loris_synth_new,
                  (t_method)loris_synth_free, sizeof(t_loris_synth), CLASS_DEFAULT, A_NULL, 0);

    class_addmethod(loris_synth_class, (t_method)loris_synth_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_begin, gensym("begin"), A_NULL, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_partial, gensym("partial"), A_FLOAT,
                    0);

    class_addmethod(loris_synth_class, (t_method)loris_synth_points, gensym("points"), A_GIMME, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_finish, gensym("finish"), A_NULL, 0);
    class_addbang(loris_synth_class, (t_method)loris_synth_play);
    class_addmethod(loris_synth_class, (t_method)loris_synth_play, gensym("play"), A_NULL, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_stop, gensym("stop"), A_NULL, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_clear, gensym("clear"), A_NULL, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_fadetime, gensym("fadetime"), A_FLOAT,
                    0);
}
