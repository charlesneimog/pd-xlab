#include "m_pd.h"

#include <Analyzer.h>
#include <Channelizer.h>
#include <Dilator.h>
#include <Distiller.h>
#include <Fundamental.h>
#include <LinearEnvelope.h>
#include <Morpher.h>
#include <PartialList.h>
#include <PartialUtils.h>
#include <Synthesizer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

static t_class *loris_morph_class;
static t_class *loris_morph_inlet_class;

// ─────────────────────────────────────
struct LorisMorphEnvelopes {
    Loris::LinearEnvelope frequency{0.5};
    Loris::LinearEnvelope amplitude{0.5};
    Loris::LinearEnvelope bandwidth{0.5};
};

struct LorisMorphInput {
    std::shared_ptr<Loris::PartialList> incoming;
    std::shared_ptr<const Loris::PartialList> partials;
    Loris::Partial *current{nullptr};
};

struct LorisMorphReference {
    double min_hz{40};
    double max_hz{2000};
    double interval{0.01};
    bool specified{false};
};

struct LorisMorphPreparation {
    LorisMorphReference reference;
    double cents{0};
    std::vector<double> original_times;
    std::vector<double> aligned_times;
};

struct LorisMorphState {
    LorisMorphInput inputs[2];
    LorisMorphPreparation preparation[2];
    LorisMorphEnvelopes envelopes;
    std::shared_ptr<const Loris::PartialList> last_morph;
    std::thread worker;
};

struct LorisMorphInlet;

typedef struct _loris_morph {
    t_object obj;
    t_symbol *arrays[2];
    t_symbol *destination;
    t_float samplerate;
    t_float resolution;
    LorisMorphState *state;
    LorisMorphInlet *inlets[2];
    t_outlet *out;
} t_loris_morph;

struct LorisMorphInlet {
    t_pd pd;
    t_loris_morph *owner;
    t_inlet *inlet;
    int index;
};

struct LorisMorphSource {
    std::shared_ptr<const Loris::PartialList> partials;
    std::vector<double> samples;
    LorisMorphPreparation preparation;
};

enum class LorisMorphAction {
    Morph,
    Distill,
    Synthesize
};

struct LorisMorphJob {
    LorisMorphAction action;
    t_symbol *destination{&s_};
    double samplerate;
    double resolution;
    LorisMorphEnvelopes envelopes;
    LorisMorphSource inputs[2];
    int inspect_input{0};
    std::shared_ptr<const Loris::PartialList> partials;
    std::vector<double> output;
    char error[256]{};
};

// ─────────────────────────────────────
static bool loris_morph_is_number(const t_atom &atom) {
    return atom.a_type == A_FLOAT && std::isfinite(atom_getfloat(&atom));
}

static void loris_morph_receive(LorisMorphInlet *proxy, t_symbol *selector, int argc,
                                t_atom *argv) {
    auto &input = proxy->owner->state->inputs[proxy->index];

    try {
        if (selector == gensym("clear")) {
            input = {};
        } else if (selector == gensym("begin")) {
            input.incoming = std::make_shared<Loris::PartialList>();
            input.current = nullptr;
        } else if (input.incoming && selector == gensym("partial")) {
            const bool numeric = argc == 1 && loris_morph_is_number(argv[0]);
            const double label = numeric ? atom_getfloat(argv) : 0;
            if (argc != 1 || (!numeric && argv[0].a_type != A_SYMBOL) ||
                label != std::floor(label) || label < std::numeric_limits<int>::min() ||
                label > std::numeric_limits<int>::max()) {
                throw std::invalid_argument("expected an integer partial label or a track name");
            }
            input.incoming->push_back(Loris::Partial());
            input.current = &input.incoming->back();
            input.current->setLabel(static_cast<int>(label));
        } else if (input.incoming && selector == gensym("points")) {
            if (!input.current || argc % 5 != 0) {
                throw std::invalid_argument(
                    "expected breakpoint groups of time, frequency, amplitude, phase, bandwidth");
            }
            for (int i = 0; i < argc; i += 5) {
                if (!std::all_of(argv + i, argv + i + 5, loris_morph_is_number)) {
                    throw std::invalid_argument("expected finite breakpoint values");
                }
                const double time = atom_getfloat(argv + i);
                const double frequency = atom_getfloat(argv + i + 1);
                const double amplitude = atom_getfloat(argv + i + 2);
                const double phase = atom_getfloat(argv + i + 3);
                const double bandwidth = atom_getfloat(argv + i + 4);
                if (time < 0 || frequency < 0 || amplitude < 0 || bandwidth < 0 || bandwidth > 1) {
                    throw std::invalid_argument("invalid breakpoint values");
                }
                input.current->insert(time,
                                      Loris::Breakpoint(frequency, amplitude, bandwidth, phase));
            }
        } else if (input.incoming && selector == gensym("finish")) {
            auto &partials = *input.incoming;
            for (auto it = partials.begin(); it != partials.end();) {
                if (it->numBreakpoints() == 0) {
                    it = partials.erase(it);
                } else {
                    ++it;
                }
            }
            input.partials = std::move(input.incoming);
            input.current = nullptr;
        }
    } catch (const std::exception &e) {
        input.incoming.reset();
        input.current = nullptr;
        pd_error(proxy->owner, "[x.loris.morph] inlet %d: %s", proxy->index + 2, e.what());
    }
}

// ─────────────────────────────────────
static void loris_morph_assign_channels(Loris::PartialList &partials,
                                        const LorisMorphReference &settings, int index) {
    const auto &input = partials;
    if (input.empty() ||
        (!settings.specified && std::any_of(input.begin(), input.end(), [](const auto &partial) {
            return partial.label() != 0;
        }))) {
        return;
    }

    Loris::LinearEnvelope reference;
    if (settings.min_hz == settings.max_hz) {
        reference.insert(0, settings.min_hz);
    } else {
        const auto span = Loris::PartialUtils::timeSpan(input.begin(), input.end());
        const double end = std::max(
            span.second, std::nextafter(span.first, std::numeric_limits<double>::infinity()));
        if (end + settings.interval == end) {
            throw std::invalid_argument("F0 interval is too small for the analysis timeline");
        }
        // The precision and confidence threshold used by Loris createF0Estimate.
        Loris::FundamentalFromPartials estimator(0.1);
        const auto estimate = [&](double minimum, double maximum) {
            return estimator.buildEnvelope(input.begin(), input.end(), span.first, end,
                                           settings.interval, minimum, maximum, 0.9);
        };
        if (settings.specified) {
            reference = estimate(settings.min_hz, settings.max_hz);
        } else {
            // A wide search can favor a subharmonic. Keep the highest confident
            // estimate at each sample time when no instrument range was supplied.
            for (double minimum = settings.min_hz; minimum < settings.max_hz; minimum *= 2) {
                const auto octave = estimate(minimum, std::min(2 * minimum, settings.max_hz));
                for (const auto &point : octave) {
                    reference.insert(point.first, point.second);
                }
            }
        }
    }

    if (reference.empty()) {
        if (settings.specified) {
            throw std::runtime_error(index == 0 ? "no source F0 found in the channelize range"
                                                : "no target F0 found in the channelize range");
        }
        return;
    }
    Loris::Channelizer::channelize(partials, reference, 1);
}

// ─────────────────────────────────────
static void loris_morph_add_envelope_points(Loris::PartialList &partials,
                                            const Loris::LinearEnvelope &envelope) {
    if (envelope.size() < 2) {
        return;
    }

    // Morpher evaluates its envelopes at partial breakpoints. Include the
    // envelope's own times so sparse partials can follow its changes too.
    for (auto &partial : partials) {
        const double start = partial.startTime();
        const double end = partial.endTime();
        for (const auto &point : envelope) {
            if (point.first >= end) {
                break;
            }
            if (point.first > start) {
                partial.insert(point.first, partial.parametersAt(point.first));
            }
        }
    }
}

// ─────────────────────────────────────
static void loris_morph_output(t_outlet *out, const Loris::PartialList &partials) {
    auto *partial_selector = gensym("partial");
    auto *point_selector = gensym("points");
    outlet_anything(out, gensym("begin"), 0, nullptr);
    for (const auto &partial : partials) {
        t_atom label;
        SETFLOAT(&label, partial.label());
        outlet_anything(out, partial_selector, 1, &label);

        t_atom atoms[64 * 5];
        int count = 0;
        for (auto point = partial.begin(); point != partial.end(); ++point) {
            const auto &bp = point.breakpoint();
            SETFLOAT(&atoms[count + 0], point.time());
            SETFLOAT(&atoms[count + 1], bp.frequency());
            SETFLOAT(&atoms[count + 2], bp.amplitude());
            SETFLOAT(&atoms[count + 3], bp.phase());
            SETFLOAT(&atoms[count + 4], bp.bandwidth());
            count += 5;
            if (count == 64 * 5) {
                outlet_anything(out, point_selector, count, atoms);
                count = 0;
            }
        }
        if (count > 0) {
            outlet_anything(out, point_selector, count, atoms);
        }
    }
    outlet_anything(out, gensym("finish"), 0, nullptr);
}

// ─────────────────────────────────────
static void loris_morph_deliver(t_pd *object, void *data) {
    std::unique_ptr<LorisMorphJob> job(static_cast<LorisMorphJob *>(data));
    if (!object) {
        return;
    }

    auto *x = reinterpret_cast<t_loris_morph *>(object);
    x->state->worker.join();

    if (job->error[0]) {
        pd_error(x, "[x.loris.morph] %s", job->error);
        return;
    }

    if (job->destination != &s_) {
        auto *array = reinterpret_cast<t_garray *>(pd_findbyclass(job->destination, garray_class));
        if (!array) {
            pd_error(x, "[x.loris.morph] destination '%s' not found", job->destination->s_name);
            return;
        }
        garray_resize_long(array, static_cast<long>(job->output.size()));

        int size = 0;
        t_word *samples = nullptr;
        if (!garray_getfloatwords(array, &size, &samples)) {
            pd_error(x, "[x.loris.morph] invalid destination '%s'", job->destination->s_name);
            return;
        }

        const int count = std::min(size, static_cast<int>(job->output.size()));
        for (int i = 0; i < count; ++i) {
            samples[i].w_float = static_cast<t_float>(job->output[static_cast<size_t>(i)]);
        }
        garray_redraw(array);
        post("[x.loris.morph] rendered '%s'", job->destination->s_name);
    }

    if (job->action == LorisMorphAction::Morph) {
        x->state->last_morph = job->partials;
    }
    if (job->action != LorisMorphAction::Synthesize) {
        loris_morph_output(x->out, *job->partials);
    }
}

// ─────────────────────────────────────
static Loris::PartialList loris_morph_load(const LorisMorphJob &job,
                                           const LorisMorphSource &input) {
    if (input.partials) {
        // Loris PartialList's internal reference count is not atomic.
        return Loris::PartialList(input.partials->begin(), input.partials->end());
    }
    Loris::Analyzer analyzer(job.resolution, 2.0 * job.resolution);
    return analyzer.analyze(input.samples, job.samplerate);
}

// ─────────────────────────────────────
static Loris::PartialList loris_morph_distilled(const LorisMorphJob &job, int index) {
    const auto &input = job.inputs[index];
    auto partials = loris_morph_load(job, input);
    loris_morph_assign_channels(partials, input.preparation.reference, index);
    // The procedural Loris distill function uses a 1 ms fade.
    Loris::Distiller::distill(partials, 0.001);
    return partials;
}

// ─────────────────────────────────────
static void loris_morph_align(Loris::PartialList &partials, const LorisMorphPreparation &settings) {
    if (settings.cents != 0) {
        const Loris::LinearEnvelope pitch(settings.cents);
        Loris::PartialUtils::shiftPitch(partials.begin(), partials.end(), pitch);
    }
    if (!settings.original_times.empty()) {
        Loris::Dilator dilator(settings.original_times.data(),
                               settings.original_times.data() + settings.original_times.size(),
                               settings.aligned_times.data());
        dilator.dilate(partials.begin(), partials.end());
    }
}

// ─────────────────────────────────────
static void loris_morph_compute(LorisMorphJob &job) {
    auto source = loris_morph_distilled(job, 0);
    auto target = loris_morph_distilled(job, 1);
    loris_morph_align(source, job.inputs[0].preparation);
    loris_morph_align(target, job.inputs[1].preparation);

    const auto &envelopes = job.envelopes;
    loris_morph_add_envelope_points(source, envelopes.frequency);
    loris_morph_add_envelope_points(target, envelopes.frequency);

    Loris::Morpher morpher(envelopes.frequency, envelopes.amplitude, envelopes.bandwidth);
    morpher.morph(source.begin(), source.end(), target.begin(), target.end());
    job.partials = std::make_shared<const Loris::PartialList>(morpher.partials());
}

// ─────────────────────────────────────
static void loris_morph_render_samples(LorisMorphJob &job) {
    const auto &partials = *job.partials;
    if (!partials.empty()) {
        Loris::Synthesizer synthesizer(job.samplerate, job.output);
        const auto times = Loris::PartialUtils::timeSpan(partials.begin(), partials.end());
        const double samples = (times.second + synthesizer.fadeTime()) * job.samplerate;
        if (!std::isfinite(samples) || samples >= std::numeric_limits<int>::max() - 2) {
            throw std::length_error("output exceeds the maximum Pd array size");
        }
        synthesizer.synthesize(partials.begin(), partials.end());
    }
    const auto &source = job.inputs[0];
    const auto &target = job.inputs[1];
    // The array-to-array morph uses the longer original duration without dilation.
    if (!source.samples.empty() && !target.samples.empty() &&
        source.preparation.original_times.empty() && target.preparation.original_times.empty()) {
        job.output.resize(std::max(source.samples.size(), target.samples.size()));
    }
    if (job.output.empty()) {
        job.output.push_back(0);
    }
}

// ─────────────────────────────────────
static void loris_morph_worker(t_pdinstance *instance, t_pd *owner,
                               std::unique_ptr<LorisMorphJob> job) {
    try {
        if (job->action == LorisMorphAction::Morph) {
            loris_morph_compute(*job);
        } else if (job->action == LorisMorphAction::Distill) {
            job->partials = std::make_shared<const Loris::PartialList>(
                loris_morph_distilled(*job, job->inspect_input));
        }
        if (job->destination != &s_) {
            loris_morph_render_samples(*job);
        }
    } catch (const std::exception &e) {
        std::snprintf(job->error, sizeof(job->error), "%s", e.what());
    } catch (...) {
        std::snprintf(job->error, sizeof(job->error), "Loris processing failed");
    }
    pd_queue_mess(instance, owner, job.release(), loris_morph_deliver);
}

// ─────────────────────────────────────
static bool loris_morph_snapshot(t_loris_morph *x, int index, LorisMorphSource &input) {
    input.partials = x->state->inputs[index].partials;
    input.preparation = x->state->preparation[index];
    if (input.partials) {
        return true;
    }

    auto *name = x->arrays[index];
    if (name == &s_) {
        pd_error(x, "[x.loris.morph] send a partial stream to inlet %d or set the %s array",
                 index + 2, index == 0 ? "source" : "target");
        return false;
    }
    auto *array = reinterpret_cast<t_garray *>(pd_findbyclass(name, garray_class));
    int size = 0;
    t_word *samples = nullptr;
    if (!array || !garray_getfloatwords(array, &size, &samples) || size <= 0) {
        pd_error(x, "[x.loris.morph] expected a nonempty Pd array named '%s'", name->s_name);
        return false;
    }
    input.samples.resize(static_cast<size_t>(size));
    for (int i = 0; i < size; ++i) {
        input.samples[i] = samples[i].w_float;
    }
    return true;
}

// ─────────────────────────────────────
static std::unique_ptr<LorisMorphJob> loris_morph_job(t_loris_morph *x, LorisMorphAction action) {
    if (x->state->worker.joinable()) {
        throw std::runtime_error("busy, wait for processing to finish");
    }
    auto job = std::make_unique<LorisMorphJob>();
    job->action = action;
    job->samplerate = x->samplerate;
    job->resolution = x->resolution;
    return job;
}

// ─────────────────────────────────────
static void loris_morph_start(t_loris_morph *x, std::unique_ptr<LorisMorphJob> job) {
    if (job->destination != &s_ && !pd_findbyclass(job->destination, garray_class)) {
        throw std::runtime_error(std::string("destination array '") + job->destination->s_name +
                                 "' not found");
    }
    x->state->worker = std::thread(loris_morph_worker, pd_this, &x->obj.ob_pd, std::move(job));
}

// ─────────────────────────────────────
static void loris_morph_render(t_loris_morph *x) {
    try {
        auto job = loris_morph_job(x, LorisMorphAction::Morph);
        job->destination = x->destination;
        job->envelopes = x->state->envelopes;
        if (!loris_morph_snapshot(x, 0, job->inputs[0]) ||
            !loris_morph_snapshot(x, 1, job->inputs[1])) {
            return;
        }
        loris_morph_start(x, std::move(job));
    } catch (const std::exception &e) {
        pd_error(x, "[x.loris.morph] %s", e.what());
    }
}

// ─────────────────────────────────────
static bool loris_morph_is_amount(const t_atom &atom) {
    return loris_morph_is_number(atom) && atom_getfloat(&atom) >= 0 && atom_getfloat(&atom) <= 1;
}

static void loris_morph_amounts(t_loris_morph *x, t_symbol *, int argc, t_atom *argv) {
    if ((argc != 1 && argc != 3) || !std::all_of(argv, argv + argc, loris_morph_is_amount)) {
        pd_error(x, "[x.loris.morph] expected one amount or frequency, amplitude, bandwidth "
                    "amounts between 0 and 1");
        return;
    }

    try {
        const auto frequency = Loris::LinearEnvelope(atom_getfloat(argv));
        x->state->envelopes = {
            frequency,
            argc == 1 ? frequency : Loris::LinearEnvelope(atom_getfloat(argv + 1)),
            argc == 1 ? frequency : Loris::LinearEnvelope(atom_getfloat(argv + 2)),
        };
        loris_morph_render(x);
    } catch (const std::exception &e) {
        pd_error(x, "[x.loris.morph] %s", e.what());
    }
}

static void loris_morph_float(t_loris_morph *x, t_floatarg amount) {
    t_atom atom;
    SETFLOAT(&atom, amount);
    loris_morph_amounts(x, &s_float, 1, &atom);
}

static void loris_morph_envelope(t_loris_morph *x, t_symbol *, int argc, t_atom *argv) {
    if (argc == 0 || argc % 2 != 0) {
        pd_error(x, "[x.loris.morph] expected one or more time and amount pairs");
        return;
    }

    try {
        Loris::LinearEnvelope envelope;
        double previous = -1;
        for (int i = 0; i < argc; i += 2) {
            if (!loris_morph_is_number(argv[i]) || !loris_morph_is_amount(argv[i + 1])) {
                pd_error(x,
                         "[x.loris.morph] expected times in seconds and amounts between 0 and 1");
                return;
            }
            const double time = atom_getfloat(argv + i);
            if (time < 0 || time <= previous) {
                pd_error(
                    x,
                    "[x.loris.morph] envelope times must be nonnegative and strictly increasing");
                return;
            }
            envelope.insert(time, atom_getfloat(argv + i + 1));
            previous = time;
        }
        x->state->envelopes = {envelope, envelope, envelope};
        loris_morph_render(x);
    } catch (const std::exception &e) {
        pd_error(x, "[x.loris.morph] %s", e.what());
    }
}

// ─────────────────────────────────────
static int loris_morph_side(t_loris_morph *x, t_symbol *method, int argc, const t_atom *argv) {
    const auto *side = atom_getsymbolarg(0, argc, argv);
    if (side == gensym("source")) {
        return 0;
    }
    if (side == gensym("target")) {
        return 1;
    }
    pd_error(x, "[x.loris.morph] %s expects source or target as its first argument",
             method->s_name);
    return -1;
}

// ─────────────────────────────────────
static void loris_morph_channelize(t_loris_morph *x, t_symbol *method, int argc, t_atom *argv) {
    const int index = loris_morph_side(x, method, argc, argv);
    if (index < 0) {
        return;
    }
    if (argc > 4 || !std::all_of(argv + 1, argv + argc, loris_morph_is_number)) {
        pd_error(x, "[x.loris.morph] channelize expects a reference in Hz or minimum, maximum, and "
                    "optional interval");
        return;
    }

    LorisMorphReference settings;
    if (argc > 1) {
        settings.specified = true;
        settings.min_hz = atom_getfloat(argv + 1);
        settings.max_hz = argc > 2 ? atom_getfloat(argv + 2) : settings.min_hz;
        if (argc == 4) {
            settings.interval = atom_getfloat(argv + 3);
        }
        if (settings.min_hz < 1 || settings.max_hz < settings.min_hz || settings.interval <= 0) {
            pd_error(x, "[x.loris.morph] channelize expects ordered frequencies at or above 1 Hz "
                        "and a positive interval");
            return;
        }
    }
    x->state->preparation[index].reference = settings;
}

// ─────────────────────────────────────
static void loris_morph_distill(t_loris_morph *x, t_symbol *method, int argc, t_atom *argv) {
    const int index = loris_morph_side(x, method, argc, argv);
    if (index < 0) {
        return;
    }
    if (argc != 1) {
        pd_error(x, "[x.loris.morph] distill expects one input name");
        return;
    }

    try {
        auto job = loris_morph_job(x, LorisMorphAction::Distill);
        job->inspect_input = index;
        if (loris_morph_snapshot(x, index, job->inputs[index])) {
            loris_morph_start(x, std::move(job));
        }
    } catch (const std::exception &e) {
        pd_error(x, "[x.loris.morph] %s", e.what());
    }
}

// ─────────────────────────────────────
static void loris_morph_shiftpitch(t_loris_morph *x, t_symbol *method, int argc, t_atom *argv) {
    const int index = loris_morph_side(x, method, argc, argv);
    if (index < 0) {
        return;
    }
    if (argc != 2 || !loris_morph_is_number(argv[1])) {
        pd_error(x, "[x.loris.morph] shiftpitch expects an amount in cents");
        return;
    }
    const double cents = atom_getfloat(argv + 1);
    const double ratio = std::exp2(cents / 1200);
    if (!std::isfinite(ratio) || ratio <= 0) {
        pd_error(x, "[x.loris.morph] pitch shift is too large");
        return;
    }
    x->state->preparation[index].cents = cents;
}

// ─────────────────────────────────────
static void loris_morph_dilate(t_loris_morph *x, t_symbol *method, int argc, t_atom *argv) {
    const int index = loris_morph_side(x, method, argc, argv);
    if (index < 0) {
        return;
    }
    if ((argc - 1) % 2 != 0 || !std::all_of(argv + 1, argv + argc, loris_morph_is_number)) {
        pd_error(x, "[x.loris.morph] dilate expects pairs of original and aligned times");
        return;
    }

    try {
        std::vector<double> original;
        std::vector<double> aligned;
        double previous_original = -1;
        double previous_aligned = -1;
        for (int i = 1; i < argc; i += 2) {
            const double before = atom_getfloat(argv + i);
            const double after = atom_getfloat(argv + i + 1);
            if (before < 0 || after < 0 || before <= previous_original ||
                after <= previous_aligned) {
                pd_error(x, "[x.loris.morph] both sets of dilation times must be nonnegative and "
                            "strictly increasing");
                return;
            }
            original.push_back(before);
            aligned.push_back(after);
            previous_original = before;
            previous_aligned = after;
        }
        auto &settings = x->state->preparation[index];
        settings.original_times = std::move(original);
        settings.aligned_times = std::move(aligned);
    } catch (const std::exception &e) {
        pd_error(x, "[x.loris.morph] %s", e.what());
    }
}

// ─────────────────────────────────────
static void loris_morph_synthesize(t_loris_morph *x, t_symbol *array) {
    if (array == &s_) {
        pd_error(x, "[x.loris.morph] synthesize expects a destination array");
        return;
    }
    try {
        auto job = loris_morph_job(x, LorisMorphAction::Synthesize);
        job->partials = x->state->last_morph;
        if (!job->partials) {
            pd_error(x, "[x.loris.morph] run a morph first");
            return;
        }
        job->destination = array;
        loris_morph_start(x, std::move(job));
    } catch (const std::exception &e) {
        pd_error(x, "[x.loris.morph] %s", e.what());
    }
}

// ─────────────────────────────────────
static void loris_morph_source(t_loris_morph *x, t_symbol *name) {
    x->arrays[0] = name;
}

static void loris_morph_target(t_loris_morph *x, t_symbol *name) {
    x->arrays[1] = name;
}

static void loris_morph_destination(t_loris_morph *x, t_symbol *name) {
    x->destination = name;
}

static void loris_morph_samplerate(t_loris_morph *x, t_floatarg value) {
    if (std::isfinite(value) && value > 0) {
        x->samplerate = value;
    } else {
        pd_error(x, "[x.loris.morph] samplerate must be positive");
    }
}

static void loris_morph_resolution(t_loris_morph *x, t_floatarg value) {
    if (std::isfinite(value) && value > 0) {
        x->resolution = value;
    } else {
        pd_error(x, "[x.loris.morph] resolution must be positive");
    }
}

// ─────────────────────────────────────
static void loris_morph_free(t_loris_morph *x) {
    if (x->state->worker.joinable()) {
        x->state->worker.join();
    }
    pd_queue_cancel(&x->obj.ob_pd);
    for (auto *proxy : x->inlets) {
        inlet_free(proxy->inlet);
        pd_free(&proxy->pd);
    }
    delete x->state;
}

static void *loris_morph_new(t_symbol *, int argc, t_atom *argv) {
    std::unique_ptr<LorisMorphState> state;
    try {
        state = std::make_unique<LorisMorphState>();
    } catch (const std::exception &e) {
        pd_error(nullptr, "[x.loris.morph] %s", e.what());
        return nullptr;
    }

    auto *x = reinterpret_cast<t_loris_morph *>(pd_new(loris_morph_class));
    x->state = state.release();
    x->arrays[0] = argc > 0 ? atom_getsymbolarg(0, argc, argv) : &s_;
    x->arrays[1] = argc > 1 ? atom_getsymbolarg(1, argc, argv) : &s_;
    x->destination = argc > 2 ? atom_getsymbolarg(2, argc, argv) : &s_;
    x->samplerate = sys_getsr();
    if (x->samplerate <= 0) {
        x->samplerate = 48000.0;
    }
    x->resolution = 60.0;

    for (int i = 0; i < 2; ++i) {
        auto *proxy = reinterpret_cast<LorisMorphInlet *>(pd_new(loris_morph_inlet_class));
        proxy->owner = x;
        proxy->index = i;
        proxy->inlet = inlet_new(&x->obj, &proxy->pd, nullptr, nullptr);
        x->inlets[i] = proxy;
    }
    x->out = outlet_new(&x->obj, &s_anything);
    return x;
}

// ─────────────────────────────────────
extern "C" void setup_x0x2eloris0x2emorph(void) {
    loris_morph_class =
        class_new(gensym("x.loris.morph"), (t_newmethod)loris_morph_new, (t_method)loris_morph_free,
                  sizeof(t_loris_morph), CLASS_DEFAULT, A_GIMME, 0);

    loris_morph_inlet_class = class_new(gensym("x.loris.morph inlet"), nullptr, nullptr,
                                        sizeof(LorisMorphInlet), CLASS_PD | CLASS_NOINLET, A_NULL);
    class_addanything(loris_morph_inlet_class, (t_method)loris_morph_receive);

    class_addbang(loris_morph_class, (t_method)loris_morph_render);
    class_addfloat(loris_morph_class, (t_method)loris_morph_float);
    class_addlist(loris_morph_class, (t_method)loris_morph_envelope);
    class_addmethod(loris_morph_class, (t_method)loris_morph_envelope, gensym("envelope"), A_GIMME,
                    0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_amounts, gensym("morph"), A_GIMME, 0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_channelize, gensym("channelize"),
                    A_GIMME, 0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_distill, gensym("distill"), A_GIMME,
                    0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_shiftpitch, gensym("shiftpitch"),
                    A_GIMME, 0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_dilate, gensym("dilate"), A_GIMME, 0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_synthesize, gensym("synthesize"),
                    A_SYMBOL, 0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_source, gensym("source"), A_SYMBOL, 0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_target, gensym("target"), A_SYMBOL, 0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_destination, gensym("destination"),
                    A_DEFSYM, 0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_samplerate, gensym("samplerate"),
                    A_FLOAT, 0);
    class_addmethod(loris_morph_class, (t_method)loris_morph_resolution, gensym("resolution"),
                    A_FLOAT, 0);
}
