#include "m_pd.h"

#include "Analyzer.h"

#include <cmath>
#include <exception>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

static t_class *loris_anal_class;

// ─────────────────────────────────────
typedef struct _loris_anal {
    t_object x_obj;

    Loris::Analyzer *analyzer;
    std::thread *worker;

    t_outlet *out;

} t_loris_anal;

// ─────────────────────────────────────
enum t_loris_message_type {
    LORIS_BEGIN,
    LORIS_PARTIAL,
    LORIS_POINTS,
    LORIS_FINISH,
    LORIS_ERROR
};

// ─────────────────────────────────────
typedef struct _loris_message {
    t_loris_message_type type;
    std::vector<t_atom> atoms;
    std::string error;

} t_loris_message;

// ─────────────────────────────────────
// Executed on the Pd scheduler thread
static void loris_anal_output(t_pd *obj, void *data) {
    std::unique_ptr<t_loris_message> msg(static_cast<t_loris_message *>(data));

    // Message canceled by pd_queue_cancel()
    if (!obj) {
        return;
    }

    auto *x = reinterpret_cast<t_loris_anal *>(obj);

    if (msg->type == LORIS_FINISH || msg->type == LORIS_ERROR) {
        if (x->worker->joinable()) {
            x->worker->join();
        }
    }

    t_symbol *selector = nullptr;

    switch (msg->type) {
    case LORIS_BEGIN:
        selector = gensym("begin");
        break;

    case LORIS_PARTIAL:
        selector = gensym("partial");
        break;

    case LORIS_POINTS:
        selector = gensym("points");
        break;

    case LORIS_FINISH:
        selector = gensym("finish");
        break;

    case LORIS_ERROR:
        pd_error(x, "[x.loris.analyzer] %s", msg->error.c_str());
        return;
    }

    outlet_anything(x->out, selector, static_cast<int>(msg->atoms.size()), msg->atoms.data());
}

// ─────────────────────────────────────
// Called from the worker thread
static void loris_anal_queue(t_pdinstance *instance, t_pd *obj, t_loris_message_type type,
                             int argc = 0, const t_atom *argv = nullptr,
                             const char *error = nullptr) {
    std::unique_ptr<t_loris_message> msg(new t_loris_message);

    msg->type = type;

    if (argc > 0 && argv) {
        msg->atoms.assign(argv, argv + argc);
    }

    if (error) {
        msg->error = error;
    }

    pd_queue_mess(instance, obj, msg.release(), loris_anal_output);
}

// ─────────────────────────────────────
// Executed entirely on the worker thread
static void loris_anal_worker(t_pdinstance *instance, t_pd *obj,
                              std::unique_ptr<Loris::Analyzer> analyzer, std::vector<double> audio,
                              double sr) {
    try {
        Loris::PartialList partials = analyzer->analyze(audio, sr);

        // Start transfer
        loris_anal_queue(instance, obj, LORIS_BEGIN);

        for (Loris::PartialList::const_iterator p = partials.begin(); p != partials.end(); ++p) {

            t_atom label;
            SETFLOAT(&label, p->label());

            loris_anal_queue(instance, obj, LORIS_PARTIAL, 1, &label);

            t_atom atoms[64 * 5];
            int count = 0;

            for (Loris::Partial::const_iterator b = p->begin(); b != p->end(); ++b) {

                const Loris::Breakpoint &bp = b.breakpoint();

                int i = count * 5;

                SETFLOAT(&atoms[i + 0], b.time());
                SETFLOAT(&atoms[i + 1], bp.frequency());
                SETFLOAT(&atoms[i + 2], bp.amplitude());
                SETFLOAT(&atoms[i + 3], bp.phase());
                SETFLOAT(&atoms[i + 4], bp.bandwidth());

                count++;

                if (count == 64) {
                    loris_anal_queue(instance, obj, LORIS_POINTS, count * 5, atoms);

                    count = 0;
                }
            }

            if (count > 0) {
                loris_anal_queue(instance, obj, LORIS_POINTS, count * 5, atoms);
            }
        }

        // Finish transfer
        loris_anal_queue(instance, obj, LORIS_FINISH);

    } catch (const std::exception &e) {
        loris_anal_queue(instance, obj, LORIS_ERROR, 0, nullptr, e.what());

    } catch (...) {
        loris_anal_queue(instance, obj, LORIS_ERROR, 0, nullptr, "unknown analysis error");
    }
}

// ─────────────────────────────────────
static bool loris_anal_positive(t_loris_anal *x, t_floatarg f) {
    if (!std::isfinite(f) || f <= 0) {
        pd_error(x, "[x.loris.analyzer] expected positive value");
        return false;
    }

    return true;
}

// ─────────────────────────────────────
static void loris_anal_configure(t_loris_anal *x, t_floatarg f) {
    if (loris_anal_positive(x, f)) {
        x->analyzer->configure(f);
    }
}

// ─────────────────────────────────────
static void loris_anal_resolution(t_loris_anal *x, t_floatarg f) {
    if (loris_anal_positive(x, f)) {
        x->analyzer->setFreqResolution(f);
    }
}

// ─────────────────────────────────────
static void loris_anal_windowwidth(t_loris_anal *x, t_floatarg f) {
    if (loris_anal_positive(x, f)) {
        x->analyzer->setWindowWidth(f);
    }
}

// ─────────────────────────────────────
static void loris_anal_ampfloor(t_loris_anal *x, t_floatarg f) {
    if (!std::isfinite(f) || f >= 0) {
        pd_error(x, "[x.loris.analyzer] expected negative amplitude floor");
        return;
    }

    x->analyzer->setAmpFloor(f);
}

// ─────────────────────────────────────
static void loris_anal_freqfloor(t_loris_anal *x, t_floatarg f) {
    if (loris_anal_positive(x, f)) {
        x->analyzer->setFreqFloor(f);
    }
}

// ─────────────────────────────────────
static void loris_anal_freqdrift(t_loris_anal *x, t_floatarg f) {
    if (loris_anal_positive(x, f)) {
        x->analyzer->setFreqDrift(f);
    }
}

// ─────────────────────────────────────
static void loris_anal_hoptime(t_loris_anal *x, t_floatarg f) {
    if (loris_anal_positive(x, f)) {
        x->analyzer->setHopTime(f);
    }
}

// ─────────────────────────────────────
static void loris_anal_croptime(t_loris_anal *x, t_floatarg f) {
    if (loris_anal_positive(x, f)) {
        x->analyzer->setCropTime(f);
    }
}

// ─────────────────────────────────────
static void loris_anal_sidelobelevel(t_loris_anal *x, t_floatarg f) {
    if (loris_anal_positive(x, f)) {
        x->analyzer->setSidelobeLevel(f);
    }
}

// ─────────────────────────────────────
static void loris_anal_phasecorrect(t_loris_anal *x, t_floatarg f) {
    if (f != 0 && f != 1) {
        pd_error(x, "[x.loris.analyzer] expected 0 or 1");
        return;
    }

    x->analyzer->setPhaseCorrect(f != 0);
}

// ─────────────────────────────────────
static void loris_anal_residuebandwidth(t_loris_anal *x, t_floatarg f) {
    if (loris_anal_positive(x, f)) {
        x->analyzer->storeResidueBandwidth(f);
    }
}

// ─────────────────────────────────────
static void loris_anal_convergencebandwidth(t_loris_anal *x, t_floatarg f) {
    if (!std::isfinite(f) || f <= 0 || f > 1) {
        pd_error(x, "[x.loris.analyzer] expected tolerance between 0 and 1");
        return;
    }

    x->analyzer->storeConvergenceBandwidth(f);
}

// ─────────────────────────────────────
static void loris_anal_bwregionwidth(t_loris_anal *x, t_floatarg f) {
    if (!std::isfinite(f) || f < 0) {
        pd_error(x, "[x.loris.analyzer] expected non-negative bandwidth");
        return;
    }

    if (f == 0) {
        x->analyzer->storeNoBandwidth();
    } else {
        x->analyzer->storeResidueBandwidth(f);
    }
}

// ─────────────────────────────────────
static void loris_anal_anal(t_loris_anal *x, t_symbol *s, int argc, t_atom *argv) {
    if (x->worker->joinable()) {
        pd_error(x, "[x.loris.analyzer] analysis already running");
        return;
    }

    if (argc < 1 || argv[0].a_type != A_SYMBOL) {
        pd_error(x, "[x.loris.analyzer] expected array name");
        return;
    }

    t_symbol *name = atom_getsymbol(argv);
    auto *array = reinterpret_cast<t_garray *>(pd_findbyclass(name, garray_class));
    if (!array) {
        pd_error(x, "[x.loris.analyzer] array '%s' not found", name->s_name);
        return;
    }

    int size = 0;
    t_word *samples = nullptr;

    if (!garray_getfloatwords(array, &size, &samples) || size <= 0) {
        pd_error(x, "[x.loris.analyzer] invalid array '%s'", name->s_name);
        return;
    }

    double sr = sys_getsr();

    if (sr <= 0) {
        pd_error(x, "[x.loris.analyzer] invalid sample rate");
        return;
    }

    try {
        // Copy Pd array on the scheduler thread
        std::vector<double> audio(size);

        for (int i = 0; i < size; i++) {
            audio[i] = samples[i].w_float;
        }

        // Create an independent analyzer configuration
        std::unique_ptr<Loris::Analyzer> analyzer(new Loris::Analyzer(*x->analyzer));

        // Capture the current Pd instance
        t_pdinstance *instance = pd_this;

        // Start background analysis
        *x->worker = std::thread(loris_anal_worker, instance, &x->x_obj.ob_pd, std::move(analyzer),
                                 std::move(audio), sr);

    } catch (const std::exception &e) {
        pd_error(x, "[x.loris.analyzer] %s", e.what());
    }
}

// ─────────────────────────────────────
static void loris_anal_free(t_loris_anal *x) {
    // Wait until the worker stops producing messages
    if (x->worker->joinable()) {
        x->worker->join();
    }

    // Cancel pending scheduler messages
    pd_queue_cancel(&x->x_obj.ob_pd);

    delete x->worker;
    delete x->analyzer;
}

// ─────────────────────────────────────
static void *loris_anal_new(t_symbol *, int argc, t_atom *argv) {
    auto *x = reinterpret_cast<t_loris_anal *>(pd_new(loris_anal_class));

    x->analyzer = new Loris::Analyzer(50.0, 80.0);
    x->worker = new std::thread();

    x->out = outlet_new(&x->x_obj, gensym("anything"));

    return x;
}

// ─────────────────────────────────────
extern "C" void setup_x0x2eloris0x2eanalyzer(void) {
    loris_anal_class =
        class_new(gensym("x.loris.analyzer"), (t_newmethod)loris_anal_new,
                  (t_method)loris_anal_free, sizeof(t_loris_anal), CLASS_DEFAULT, A_GIMME, 0);

    class_addmethod(loris_anal_class, (t_method)loris_anal_anal, gensym("analyzer"), A_GIMME, 0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_configure, gensym("configure"), A_FLOAT,
                    0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_resolution, gensym("resolution"),
                    A_FLOAT, 0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_windowwidth, gensym("windowwidth"),
                    A_FLOAT, 0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_ampfloor, gensym("ampfloor"), A_FLOAT,
                    0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_freqfloor, gensym("freqfloor"), A_FLOAT,
                    0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_freqdrift, gensym("freqdrift"), A_FLOAT,
                    0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_hoptime, gensym("hoptime"), A_FLOAT, 0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_croptime, gensym("croptime"), A_FLOAT,
                    0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_sidelobelevel, gensym("sidelobelevel"),
                    A_FLOAT, 0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_phasecorrect, gensym("phasecorrect"),
                    A_FLOAT, 0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_residuebandwidth,
                    gensym("residuebandwidth"), A_FLOAT, 0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_convergencebandwidth,
                    gensym("convergencebandwidth"), A_FLOAT, 0);
    class_addmethod(loris_anal_class, (t_method)loris_anal_bwregionwidth, gensym("bwregionwidth"),
                    A_FLOAT, 0);
}
