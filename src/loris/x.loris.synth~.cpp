#include "m_pd.h"

#include "Breakpoint.h"
#include "Partial.h"
#include "PartialUtils.h"
#include "Synthesizer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

static t_class *loris_synth_class;
static constexpr double playhead_interval_ms = 1000.0 / 30;

using LorisPartials = std::vector<Loris::Partial>;

// ─────────────────────────────────────
struct LorisSelectionRange {
    std::size_t track;
    double first;
    double last;

    bool operator==(const LorisSelectionRange &other) const {
        return track == other.track && first == other.first && last == other.last;
    }
};

// ─────────────────────────────────────
struct LorisSelection {
    std::vector<LorisSelectionRange> ranges;
    double first = std::numeric_limits<double>::infinity();
    double last = 0;
};

// ─────────────────────────────────────
struct LorisSynthAudio {
    std::vector<t_sample> samples;
    double sr = 0;
    double speed = 1;
    double first = 0;
    double last = 0;
};

// ─────────────────────────────────────
struct LorisSynthJob {
    std::shared_ptr<const LorisPartials> partials;
    std::shared_ptr<const LorisSelection> selection;
    LorisSynthAudio audio;
    double fade_time;
    std::string error;
};

// ─────────────────────────────────────
struct LorisPlaybackLink {
    t_symbol *receiver = nullptr;
    t_float revision = 0;
    double speed = 1;
    double cue = 0;
};

// ─────────────────────────────────────
enum class LorisTransport {
    Stopped,
    Playing,
    Paused,
    Ended
};

// ─────────────────────────────────────
struct LorisSynthState {
    LorisPartials incoming;
    Loris::Partial *current_partial = nullptr;
    bool receiving = false;
    LorisPlaybackLink incoming_link;
    double incoming_end = 0;

    std::shared_ptr<const LorisPartials> partials;
    std::shared_ptr<const LorisSelection> selection;
    std::thread worker;
    LorisSynthAudio full_audio;
    LorisSynthAudio selection_audio;
    LorisPlaybackLink link;

    LorisTransport transport = LorisTransport::Stopped;
    double end_time = 0;
    double position = 0;
    double sr = 0;
    double speed = 1;
    double fade_time = 0.001;

    const LorisSynthAudio &audio() const {
        return selection ? selection_audio : full_audio;
    }

    bool needs_render() const {
        const auto &rendered = audio();
        return partials && (rendered.sr <= 0 || rendered.speed != speed);
    }

    double first_time() const {
        return selection ? selection->first : 0;
    }

    double last_time() const {
        return selection ? selection->last : end_time;
    }
};

// ─────────────────────────────────────
typedef struct _loris_synth {
    t_object x_obj;
    LorisSynthState *state;
    t_clock *playhead_clock;
    t_clock *done_clock;
    t_outlet *done_out;
} t_loris_synth;

// ─────────────────────────────────────
static bool loris_synth_valid_speed(double speed) {
    return std::isfinite(speed) && speed > 0;
}

// ─────────────────────────────────────
// Pd's scheduler publishes playback state.
static void loris_synth_report(t_loris_synth *x) {
    clock_unset(x->playhead_clock);
    auto &state = *x->state;
    auto *receiver = state.link.receiver;
    if (!receiver || !receiver->s_thing) {
        return;
    }

    const bool playing =
        state.transport == LorisTransport::Playing && !state.audio().samples.empty();
    const bool synthesizing =
        state.worker.joinable() && state.needs_render() && !state.partials->empty();
    if (playing) {
        clock_delay(x->playhead_clock, playhead_interval_ms);
    }
    t_atom atoms[5];
    SETFLOAT(atoms, state.link.revision);
    SETFLOAT(atoms + 1, static_cast<t_float>(std::min(state.position, state.last_time())));
    SETFLOAT(atoms + 2, playing ? 1 : 0);
    SETFLOAT(atoms + 3, static_cast<t_float>(state.speed));
    SETFLOAT(atoms + 4, synthesizing ? 1 : 0);
    pd_typedmess(receiver->s_thing, gensym("_transport"), 5, atoms);
}

// ─────────────────────────────────────
static void loris_synth_done(t_loris_synth *x) {
    outlet_bang(x->done_out);
}

// ─────────────────────────────────────
static void loris_synth_render_partial(Loris::Synthesizer &synthesizer,
                                       const Loris::Partial &partial, double offset, double speed) {
    if (partial.size() == 0) {
        return;
    }
    if (offset == 0 && speed == 1) {
        synthesizer.synthesize(partial);
        return;
    }
    Loris::Partial stretched;
    stretched.setLabel(partial.label());
    for (auto point = partial.begin(); point != partial.end(); ++point) {
        stretched.insert((point.time() - offset) / speed, point.breakpoint());
    }
    if (speed != 1) {
        Loris::PartialUtils::fixPhaseAfter(stretched, stretched.startTime());
    }
    synthesizer.synthesize(stretched);
}

// ─────────────────────────────────────
static void loris_synth_output(t_pd *obj, void *data);

// ─────────────────────────────────────
// Each worker owns a snapshot of the requested analysis and selection.
static void loris_synth_worker(t_pdinstance *instance, t_pd *obj,
                               std::unique_ptr<LorisSynthJob> job) {
    try {
        auto &audio = job->audio;
        std::vector<double> rendered;
        const double samples =
            ((audio.last - audio.first) / audio.speed + job->fade_time) * audio.sr + 2;
        if (samples >= static_cast<double>(rendered.max_size()) ||
            samples >= static_cast<double>(std::numeric_limits<unsigned long>::max())) {
            throw std::length_error("analysis is too long to render at this speed");
        }
        Loris::Synthesizer synthesizer(audio.sr, rendered, job->fade_time);
        if (job->selection) {
            for (const auto &range : job->selection->ranges) {
                const auto &source = (*job->partials)[range.track];
                auto after_last = source.findNearest(range.last);
                ++after_last;
                Loris::Partial partial(source.findNearest(range.first), after_last);
                partial.setLabel(source.label());
                loris_synth_render_partial(synthesizer, partial, audio.first, audio.speed);
            }
        } else {
            for (const auto &partial : *job->partials) {
                loris_synth_render_partial(synthesizer, partial, 0, audio.speed);
            }
        }
        audio.samples.assign(rendered.begin(), rendered.end());
    } catch (const std::exception &e) {
        job->error = e.what();
    } catch (...) {
        job->error = "unknown synthesis error";
    }
    pd_queue_mess(instance, obj, job.release(), loris_synth_output);
}

// ─────────────────────────────────────
static void loris_synth_render_error(t_loris_synth *x, const char *reason) {
    auto &state = *x->state;
    if (state.audio().sr > 0) {
        state.speed = state.audio().speed;
    } else {
        state.transport = LorisTransport::Stopped;
    }
    pd_error(x, "[x.loris.synth~] %s", reason);
}

// ─────────────────────────────────────
static void loris_synth_request_render(t_loris_synth *x) {
    auto &state = *x->state;
    if (state.worker.joinable() || !state.needs_render()) {
        return;
    }

    const double sr = sys_getsr();
    if (!std::isfinite(sr) || sr <= 0) {
        loris_synth_render_error(x, "invalid sample rate");
        return;
    }
    try {
        auto job = std::make_unique<LorisSynthJob>();
        job->partials = state.partials;
        job->selection = state.selection;
        job->fade_time = state.fade_time;
        job->audio.sr = sr;
        job->audio.speed = state.speed;
        job->audio.first = state.first_time();
        job->audio.last = state.last_time();
        state.worker = std::thread(loris_synth_worker, pd_this, &x->x_obj.ob_pd, std::move(job));
    } catch (const std::exception &e) {
        loris_synth_render_error(x, e.what());
    }
}

// ─────────────────────────────────────
static void loris_synth_output(t_pd *obj, void *data) {
    std::unique_ptr<LorisSynthJob> job(static_cast<LorisSynthJob *>(data));
    if (!obj) {
        return;
    }
    auto *x = reinterpret_cast<t_loris_synth *>(obj);
    auto &state = *x->state;
    state.worker.join();

    if (job->partials != state.partials || job->selection != state.selection ||
        job->audio.speed != state.speed) {
        loris_synth_request_render(x);
    } else if (!job->error.empty()) {
        loris_synth_render_error(x, job->error.c_str());
    } else {
        auto &audio = state.selection ? state.selection_audio : state.full_audio;
        audio = std::move(job->audio);
        if (audio.samples.empty()) {
            state.transport = LorisTransport::Stopped;
        }
    }
    loris_synth_report(x);
}

// ╭─────────────────────────────────────╮
// │               Methods               │
// ╰─────────────────────────────────────╯
static void loris_synth_begin(t_loris_synth *x) {
    auto &state = *x->state;
    state.incoming.clear();
    state.incoming_link = {};
    state.incoming_end = 0;
    state.current_partial = nullptr;
    state.receiving = true;
}

// ─────────────────────────────────────
static void loris_synth_prepare(t_loris_synth *x, t_symbol *, int argc, t_atom *argv) {
    auto &state = *x->state;
    if (!state.receiving || argc != 4 || argv[0].a_type != A_SYMBOL || argv[1].a_type != A_FLOAT ||
        argv[2].a_type != A_FLOAT || argv[3].a_type != A_FLOAT) {
        return;
    }

    const double requested_speed = atom_getfloat(argv + 2);
    const double cue = atom_getfloat(argv + 3);
    if (!std::isfinite(cue) || cue < 0) {
        return;
    }
    const double speed = loris_synth_valid_speed(requested_speed) ? requested_speed : state.speed;
    state.incoming_link = {atom_getsymbol(argv), atom_getfloat(argv + 1), speed, cue};
}

// ─────────────────────────────────────
static void loris_synth_control(t_loris_synth *x, t_symbol *, int argc, t_atom *argv) {
    if (argc < 2 || argv[0].a_type != A_SYMBOL || argv[1].a_type != A_SYMBOL ||
        atom_getsymbol(argv) != x->state->link.receiver) {
        return;
    }
    pd_typedmess(&x->x_obj.ob_pd, atom_getsymbol(argv + 1), argc - 2, argv + 2);
}

// ─────────────────────────────────────
static void loris_synth_input_error(t_loris_synth *x, const char *message) {
    x->state->receiving = false;
    x->state->current_partial = nullptr;
    pd_error(x, "[x.loris.synth~] %s", message);
}

// ─────────────────────────────────────
static void loris_synth_partial(t_loris_synth *x, t_symbol *, int argc, t_atom *argv) {
    auto &state = *x->state;
    if (!state.receiving) {
        return;
    }

    const bool numeric = argc == 1 && argv[0].a_type == A_FLOAT;
    const double label = numeric ? atom_getfloat(argv) : 0;
    const bool valid = numeric && std::isfinite(label) && std::floor(label) == label &&
                       label >= std::numeric_limits<int>::min() &&
                       label <= std::numeric_limits<int>::max();
    if (!valid && !state.incoming_link.receiver) {
        loris_synth_input_error(x, "invalid partial label");
        return;
    }

    try {
        state.incoming.emplace_back();
        state.current_partial = &state.incoming.back();
        // The editor can also name tracks with symbols. Playback uses their order.
        state.current_partial->setLabel(valid ? static_cast<int>(label) : 0);
    } catch (const std::exception &e) {
        loris_synth_input_error(x, e.what());
    }
}

// ─────────────────────────────────────
static void loris_synth_points(t_loris_synth *x, t_symbol *, int argc, t_atom *argv) {
    auto &state = *x->state;
    if (!state.receiving) {
        return;
    }

    if (!state.current_partial || argc % 5 != 0) {
        loris_synth_input_error(x, "invalid breakpoint data");
        return;
    }

    for (int i = 0; i < argc; ++i) {
        if (argv[i].a_type != A_FLOAT || !std::isfinite(atom_getfloat(argv + i))) {
            loris_synth_input_error(x, "expected numeric breakpoint values");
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
                loris_synth_input_error(x, "invalid breakpoint values");
                return;
            }

            state.current_partial->insert(
                time, Loris::Breakpoint(frequency, amplitude, bandwidth, phase));
            state.incoming_end = std::max(state.incoming_end, time);
        }
    } catch (const std::exception &e) {
        loris_synth_input_error(x, e.what());
    }
}

// ─────────────────────────────────────
static void loris_synth_finish(t_loris_synth *x) {
    auto &state = *x->state;
    if (!state.receiving) {
        return;
    }

    state.receiving = false;
    state.current_partial = nullptr;
    try {
        state.partials = std::make_shared<const LorisPartials>(std::move(state.incoming));
    } catch (const std::exception &e) {
        loris_synth_input_error(x, e.what());
        return;
    }

    state.selection.reset();
    state.full_audio = {};
    state.selection_audio = {};
    state.link = state.incoming_link;
    state.end_time = state.incoming_end;
    state.position = std::min(state.link.cue, state.end_time);
    state.transport = state.link.receiver ? LorisTransport::Stopped : LorisTransport::Playing;
    if (state.link.receiver) {
        state.speed = state.link.speed;
    }
    loris_synth_request_render(x);
    loris_synth_report(x);
}

// ─────────────────────────────────────
static void loris_synth_use_full_analysis(LorisSynthState &state) {
    state.selection.reset();
    state.selection_audio = {};
}

// ─────────────────────────────────────
static bool loris_synth_read_time(t_loris_synth *x, t_symbol *method, int argc, const t_atom *argv,
                                  double &time) {
    if (argc == 1 && argv[0].a_type == A_FLOAT) {
        time = atom_getfloat(argv);
        if (std::isfinite(time) && time >= 0) {
            return true;
        }
    }
    pd_error(x, "[x.loris.synth~] %s expects nonnegative seconds", method->s_name);
    return false;
}

// ─────────────────────────────────────
static void loris_synth_play(t_loris_synth *x, t_symbol *method, int argc, t_atom *argv) {
    auto &state = *x->state;
    if (argc > 0) {
        double time;
        if (!loris_synth_read_time(x, method, argc, argv, time)) {
            return;
        }
        loris_synth_use_full_analysis(state);
        state.position = std::min(time, state.end_time);
    } else if (state.transport == LorisTransport::Ended ||
               (!state.link.receiver && state.transport == LorisTransport::Playing)) {
        state.position = state.first_time();
    }
    if (state.partials) {
        state.transport = LorisTransport::Playing;
    }
    loris_synth_request_render(x);
    loris_synth_report(x);
}

// ─────────────────────────────────────
static void loris_synth_bang(t_loris_synth *x) {
    loris_synth_play(x, &s_bang, 0, nullptr);
}

// ─────────────────────────────────────
static void loris_synth_play_selection(t_loris_synth *x, t_symbol *, int argc, t_atom *argv) {
    auto &state = *x->state;
    if (!state.partials || !state.link.receiver || argc == 0 || argc % 3 != 0) {
        return;
    }

    try {
        auto selection = std::make_shared<LorisSelection>();
        selection->ranges.reserve(argc / 3);
        for (int i = 0; i < argc; i += 3) {
            const double track = atom_getfloat(argv + i);
            const double first = atom_getfloat(argv + i + 1);
            const double last = atom_getfloat(argv + i + 2);
            if (argv[i].a_type != A_FLOAT || argv[i + 1].a_type != A_FLOAT ||
                argv[i + 2].a_type != A_FLOAT || !std::isfinite(track) || track < 1 ||
                track > static_cast<double>(state.partials->size()) || std::floor(track) != track ||
                !std::isfinite(first) || !std::isfinite(last) || first < 0 || last < first) {
                return;
            }

            const auto index = static_cast<std::size_t>(track) - 1;
            const auto &partial = (*state.partials)[index];
            if (partial.size() == 0 || first < partial.startTime() || last > partial.endTime() ||
                partial.findNearest(first).time() != first ||
                partial.findNearest(last).time() != last) {
                return;
            }
            selection->ranges.push_back({index, first, last});
            selection->first = std::min(selection->first, first);
            selection->last = std::max(selection->last, last);
        }
        if (!state.selection || selection->ranges != state.selection->ranges) {
            state.selection = std::move(selection);
            state.selection_audio = {};
        }
        state.position = state.selection->first;
        state.transport = LorisTransport::Playing;
        loris_synth_request_render(x);
        loris_synth_report(x);
    } catch (const std::exception &e) {
        pd_error(x, "[x.loris.synth~] %s", e.what());
    }
}

// ─────────────────────────────────────
static void loris_synth_pause(t_loris_synth *x) {
    if (x->state->transport == LorisTransport::Playing) {
        x->state->transport = LorisTransport::Paused;
    }
    loris_synth_report(x);
}

// ─────────────────────────────────────
static void loris_synth_stop(t_loris_synth *x) {
    auto &state = *x->state;
    state.transport = LorisTransport::Stopped;
    state.position = 0;
    loris_synth_use_full_analysis(state);
    loris_synth_request_render(x);
    loris_synth_report(x);
}

// ─────────────────────────────────────
static void loris_synth_seek(t_loris_synth *x, t_symbol *method, int argc, t_atom *argv) {
    double time;
    if (!loris_synth_read_time(x, method, argc, argv, time)) {
        return;
    }

    auto &state = *x->state;
    loris_synth_use_full_analysis(state);
    state.position = std::min(time, state.end_time);
    if (state.transport != LorisTransport::Playing) {
        state.transport = LorisTransport::Paused;
    }
    loris_synth_request_render(x);
    loris_synth_report(x);
}

// ─────────────────────────────────────
static void loris_synth_speed(t_loris_synth *x, t_floatarg speed) {
    if (!loris_synth_valid_speed(speed)) {
        pd_error(x, "[x.loris.synth~] speed expects a positive finite playback multiplier");
        return;
    }
    x->state->speed = speed;
    loris_synth_request_render(x);
    loris_synth_report(x);
}

// ─────────────────────────────────────
static void loris_synth_clear(t_loris_synth *x) {
    auto &state = *x->state;
    loris_synth_begin(x);
    state.receiving = false;
    state.partials.reset();
    state.full_audio = {};
    loris_synth_use_full_analysis(state);
    state.end_time = 0;
    state.position = 0;
    state.transport = LorisTransport::Stopped;
    loris_synth_report(x);
}

// ─────────────────────────────────────
static void loris_synth_fadetime(t_loris_synth *x, t_floatarg f) {
    if (!std::isfinite(f) || f <= 0) {
        pd_error(x, "[x.loris.synth~] expected positive fade time in seconds");
        return;
    }
    x->state->fade_time = f;
}

// ╭─────────────────────────────────────╮
// │                 DSP                 │
// ╰─────────────────────────────────────╯
static t_int *loris_synth_perform(t_int *w) {
    auto *x = reinterpret_cast<t_loris_synth *>(w[1]);
    auto *out = reinterpret_cast<t_sample *>(w[2]);
    const int n = static_cast<int>(w[3]);
    auto &state = *x->state;
    const auto &audio = state.audio();
    const auto size = audio.samples.size();

    if (state.transport != LorisTransport::Playing || size == 0) {
        std::fill_n(out, n, 0);
        return w + 4;
    }

    const double samples_per_source_second = audio.sr / audio.speed;
    double position = std::max(0.0, (state.position - audio.first) * samples_per_source_second);
    const double step = audio.sr / state.sr;
    int i = 0;
    for (; i < n && position < static_cast<double>(size); ++i, position += step) {
        const auto index = static_cast<std::size_t>(position);
        const double fraction = position - static_cast<double>(index);

        // Interpolate if the DSP sample rate has changed since rendering.
        const t_sample a = audio.samples[index];
        const t_sample b = index + 1 < size ? audio.samples[index + 1] : 0;
        out[i] = static_cast<t_sample>(a + fraction * (b - a));
    }
    state.position =
        audio.first + std::min(position, static_cast<double>(size)) / samples_per_source_second;
    if (position >= static_cast<double>(size)) {
        state.transport = LorisTransport::Ended;
        clock_delay(x->playhead_clock, 0);
        clock_delay(x->done_clock, 0);
    }
    std::fill(out + i, out + n, 0);
    return w + 4;
}

// ─────────────────────────────────────
static void loris_synth_dsp(t_loris_synth *x, t_signal **sp) {
    x->state->sr = sp[0]->s_sr;
    dsp_add(loris_synth_perform, 3, x, sp[0]->s_vec, sp[0]->s_n);
}

// ╭─────────────────────────────────────╮
// │            Instantiation            │
// ╰─────────────────────────────────────╯
static void *loris_synth_new(void) {
    auto *x = reinterpret_cast<t_loris_synth *>(pd_new(loris_synth_class));
    x->state = new LorisSynthState;
    x->playhead_clock = clock_new(x, (t_method)loris_synth_report);
    x->done_clock = clock_new(x, (t_method)loris_synth_done);
    outlet_new(&x->x_obj, &s_signal);
    x->done_out = outlet_new(&x->x_obj, &s_bang);
    return x;
}

// ─────────────────────────────────────
static void loris_synth_free(t_loris_synth *x) {
    clock_free(x->done_clock);
    if (x->state->worker.joinable()) {
        x->state->worker.join();
    }
    pd_queue_cancel(&x->x_obj.ob_pd);
    x->state->transport = LorisTransport::Stopped;
    loris_synth_report(x);
    clock_free(x->playhead_clock);
    delete x->state;
}

// ─────────────────────────────────────
extern "C" void setup_x0x2eloris0x2esynth_tilde(void) {
    loris_synth_class =
        class_new(gensym("x.loris.synth~"), (t_newmethod)loris_synth_new,
                  (t_method)loris_synth_free, sizeof(t_loris_synth), CLASS_DEFAULT, A_NULL, 0);

    class_addmethod(loris_synth_class, (t_method)loris_synth_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_begin, gensym("begin"), A_NULL, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_partial, gensym("partial"), A_GIMME,
                    0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_points, gensym("points"), A_GIMME, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_finish, gensym("finish"), A_NULL, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_prepare, gensym("_prepare"), A_GIMME,
                    0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_control, gensym("_control"), A_GIMME,
                    0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_play_selection,
                    gensym("_play_selection"), A_GIMME, 0);
    class_addbang(loris_synth_class, (t_method)loris_synth_bang);
    class_addmethod(loris_synth_class, (t_method)loris_synth_play, gensym("play"), A_GIMME, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_pause, gensym("pause"), A_NULL, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_stop, gensym("stop"), A_NULL, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_seek, gensym("seek"), A_GIMME, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_speed, gensym("speed"), A_FLOAT, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_clear, gensym("clear"), A_NULL, 0);
    class_addmethod(loris_synth_class, (t_method)loris_synth_fadetime, gensym("fadetime"), A_FLOAT,
                    0);
}
