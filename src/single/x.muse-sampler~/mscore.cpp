#include "ipc.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <fcntl.h>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// The generated MuseSampler header uses size_t and std::vector.
#include "apitypes.h"

// MuseSampler 0.106 still exports the legacy live-play entrypoints.
// Their declarations were removed from the current apitypes.h.
struct Api {
    void *lib = nullptr;

    ms_init_3 init = nullptr;
    ms_deinit deinit = nullptr;

    ms_get_instrument_list instruments = nullptr;
    ms_InstrumentList_get_next next = nullptr;
    ms_Instrument_get_id id = nullptr;
    ms_Instrument_get_name name = nullptr;
    ms_Instrument_get_preset_list presets = nullptr;
    ms_PresetList_get_next next_preset = nullptr;
    ms_get_text_articulations text_articulations = nullptr;

    ms_MuseSampler_create create = nullptr;
    ms_MuseSampler_destroy destroy = nullptr;
    ms_MuseSampler_init_2 configure = nullptr;
    ms_MuseSampler_add_track add_track = nullptr;
    ms_MuseSampler_process process = nullptr;
    ms_MuseSampler_all_notes_off all_off = nullptr;

    ms_MuseSampler_start_audition_note_5 start_note = nullptr;
    ms_MuseSampler_stop_audition_note stop_note = nullptr;
};

// ─────────────────────────────────────
template <typename T> static bool load(void *lib, const char *name, T &fn) {
    fn = reinterpret_cast<T>(dlsym(lib, name));
    if (!fn) {
        fprintf(stderr, "[x.muse-sampler~] missing %s\n", name);
    }
    return fn != nullptr;
}

static bool load_api(Api &a, const char *path) {
    a.lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);

    if (!a.lib) {
        fprintf(stderr, "[x.muse-sampler~] dlopen: %s\n", dlerror());
        return false;
    }

    bool ok = true;

#define LOAD(member, symbol) ok = load(a.lib, symbol, a.member) && ok

    LOAD(init, "ms_init_3");
    LOAD(deinit, "ms_deinit");

    LOAD(instruments, "ms_get_instrument_list");
    LOAD(next, "ms_InstrumentList_get_next");
    LOAD(id, "ms_Instrument_get_id");
    LOAD(name, "ms_Instrument_get_name");
    a.presets = reinterpret_cast<ms_Instrument_get_preset_list>(
        dlsym(a.lib, "ms_Instrument_get_preset_list"));
    a.next_preset =
        reinterpret_cast<ms_PresetList_get_next>(dlsym(a.lib, "ms_PresetList_get_next"));
    a.text_articulations =
        reinterpret_cast<ms_get_text_articulations>(dlsym(a.lib, "ms_get_text_articulations"));

    LOAD(create, "ms_MuseSampler_create");
    LOAD(destroy, "ms_MuseSampler_destroy");
    LOAD(configure, "ms_MuseSampler_init_2");
    LOAD(add_track, "ms_MuseSampler_add_track");
    LOAD(process, "ms_MuseSampler_process");
    LOAD(all_off, "ms_MuseSampler_all_notes_off");

    LOAD(start_note, "ms_MuseSampler_start_audition_note_5");
    LOAD(stop_note, "ms_MuseSampler_stop_audition_note");

#undef LOAD

    return ok;
}

struct NoteArticulation {
    std::string_view name;
    uint64_t flags;
    uint64_t flags2 = 0;
};

static constexpr NoteArticulation note_articulations[] = {
    {"staccato", ms_NoteArticulation_Staccato},
    {"staccatissimo", ms_NoteArticulation_Staccatissimo},
    {"accent", ms_NoteArticulation_Accent},
    {"tenuto", ms_NoteArticulation_Tenuto},
    {"marcato", ms_NoteArticulation_Marcato},
    {"harmonics", ms_NoteArticulation_Harmonics},
    {"mute", ms_NoteArticulation_Mute},
    {"trill", ms_NoteArticulation_Trill},
    {"mordent-semi", ms_NoteArticulation_MordentSemi},
    {"mordent-whole", ms_NoteArticulation_MordentWhole},
    {"mordent-inverted-semi", ms_NoteArticulation_MordentInvertedSemi},
    {"mordent-inverted-whole", ms_NoteArticulation_MordentInvertedWhole},
    {"turn-semi-whole", ms_NoteArticulation_TurnSemiWhole},
    {"turn-semi-semi", ms_NoteArticulation_TurnSemiSemi},
    {"turn-whole-whole", ms_NoteArticulation_TurnWholeWhole},
    {"turn-whole-semi", ms_NoteArticulation_TurnWholeSemi},
    {"turn-inverted-semi-whole", ms_NoteArticulation_TurnInvertedSemiWhole},
    {"turn-inverted-semi-semi", ms_NoteArticulation_TurnInvertedSemiSemi},
    {"turn-inverted-whole-whole", ms_NoteArticulation_TurnInvertedWholeWhole},
    {"turn-inverted-whole-semi", ms_NoteArticulation_TurnInvertedWholeSemi},
    {"arpeggio-up", ms_NoteArticulation_ArpeggioUp},
    {"arpeggio-down", ms_NoteArticulation_ArpeggioDown},
    {"tremolo1", ms_NoteArticulation_Tremolo1},
    {"tremolo2", ms_NoteArticulation_Tremolo2},
    {"tremolo3", ms_NoteArticulation_Tremolo3},
    {"buzz-tremolo", ms_NoteArticulation_BuzzTremolo},
    {"scoop", ms_NoteArticulation_Scoop},
    {"plop", ms_NoteArticulation_Plop},
    {"doit", ms_NoteArticulation_Doit},
    {"fall", ms_NoteArticulation_Fall},
    {"appoggiatura", ms_NoteArticulation_Appoggiatura},
    {"acciaccatura", ms_NoteArticulation_Acciaccatura},
    {"open", ms_NoteArticulation_Open},
    {"portamento", ms_NoteArticulation_Portamento},
    {"pizzicato", ms_NoteArticulation_Pizzicato},
    {"glissando", ms_NoteArticulation_Glissando},
    {"slur", ms_NoteArticulation_Slur},
    {"snap-pizzicato", ms_NoteArticulation_SnapPizzicato},
    {"col-legno", ms_NoteArticulation_ColLegno},
    {"sul-tasto", ms_NoteArticulation_SulTasto},
    {"sul-ponticello", ms_NoteArticulation_SulPonticello},
    {"left-hand-tapping", ms_NoteArticulation_LeftHandTapping},
    {"right-hand-tapping", ms_NoteArticulation_RightHandTapping},
    {"palm-mute", ms_NoteArticulation_PalmMute},
    {"pinch-harmonic", ms_NoteArticulation_PinchHarmonic},
    {"martellato", ms_NoteArticulation_Martellato},
    {"martellato-lift", ms_NoteArticulation_MartellatoLift},
    {"hand-martellato", ms_NoteArticulation_HandMartellato},
    {"muted-martellato", ms_NoteArticulation_MutedMartellato},
    {"mallet-bell-suspended", ms_NoteArticulation_MalletBellSuspended},
    {"mallet-bell-on-table", ms_NoteArticulation_MalletBellOnTable},
    {"mallet-lift", ms_NoteArticulation_MalletLift},
    {"pluck-lift", ms_NoteArticulation_PluckLift},
    {"gyro", ms_NoteArticulation_Gyro},
    {"laissez-vibrer", ms_NoteArticulation_LaissezVibrer},
    {"ring", 0, ms_NoteArticulation2_Ring},
    {"thumb-damp", 0, ms_NoteArticulation2_ThumbDamp},
    {"brush-damp", 0, ms_NoteArticulation2_BrushDamp},
    {"ring-touch", 0, ms_NoteArticulation2_RingTouch},
    {"pluck", 0, ms_NoteArticulation2_Pluck},
    {"singing-bell", 0, ms_NoteArticulation2_SingingBell},
    {"singing-vibrate", 0, ms_NoteArticulation2_SingingVibrate},
    {"handbell-swing", 0, ms_NoteArticulation2_HandbellSwing},
    {"echo", 0, ms_NoteArticulation2_Echo},
    {"fall-rough", 0, ms_NoteArticulation2_FallRough},
    {"plop-rough", 0, ms_NoteArticulation2_PlopRough},
    {"doit-rough", 0, ms_NoteArticulation2_DoitRough},
    {"scoop-rough", 0, ms_NoteArticulation2_ScoopRough},
    {"breath-mark", 0, ms_NoteArticulation2_BreathMark},
};

// ─────────────────────────────────────
struct TextArticulation {
    std::string preset;
    std::string name;
};

// ─────────────────────────────────────
struct Articulation {
    uint64_t flags = 0;
    uint64_t flags2 = 0;
    const TextArticulation *text = nullptr;
    bool text_starts_at_note = false;
};

// ─────────────────────────────────────
static std::vector<TextArticulation> read_text_articulations(Api &api, int instrument) {
    std::vector<std::string> presets;
    if (auto instruments = api.presets && api.next_preset ? api.instruments() : nullptr) {
        while (auto inst = api.next(instruments)) {
            if (api.id(inst) != instrument) {
                continue;
            }
            if (auto list = api.presets(inst)) {
                while (const char *preset = api.next_preset(list)) {
                    presets.emplace_back(preset);
                }
            }
        }
    }
    if (presets.empty()) {
        presets.emplace_back();
    }

    std::vector<TextArticulation> articulations;
    for (const auto &preset : presets) {
        const char *text = api.text_articulations(instrument, preset.c_str());
        std::string_view names = text ? text : "";
        while (!names.empty()) {
            const auto separator = names.find('|');
            const auto name = names.substr(0, separator);
            if (!name.empty()) {
                articulations.push_back({preset, std::string(name)});
            }
            if (separator == std::string_view::npos) {
                break;
            }
            names.remove_prefix(separator + 1);
        }
    }
    return articulations;
}

// ─────────────────────────────────────
struct Engine {
    Api &api;
    void *sampler = nullptr;
    void *track = nullptr;
    int instrument = -1;
    Articulation articulation;
    std::optional<std::vector<TextArticulation>> text_articulations;
    long long position = 0;
    int sample_rate;
    explicit Engine(Api &a, int sr) : api(a), sample_rate(sr) {
    }
    void clear() {
        if (sampler) {
            if (track) {
                api.all_off(sampler);
            }

            api.destroy(sampler);
        }

        sampler = nullptr;
        track = nullptr;
        instrument = -1;
        articulation = {};
        text_articulations.reset();
        position = 0;
    }
    ~Engine() {
        clear();
    }
    const std::vector<TextArticulation> &available_text_articulations() {
        if (!text_articulations) {
            text_articulations = read_text_articulations(api, instrument);
        }
        return *text_articulations;
    }
    bool select(int wanted) {
        clear();

        sampler = api.create();

        if (!sampler) {
            return false;
        }

        if (api.configure(sampler, sample_rate, msipc::BLOCK, 2) != ms_Result_OK) {
            clear();
            return false;
        }

        track = api.add_track(sampler, wanted);

        if (!track) {
            clear();
            return false;
        }

        instrument = wanted;

        fprintf(stderr, "[x.muse-sampler~] instrument %d ready\n", wanted);

        return true;
    }
};

// ─────────────────────────────────────
static bool parse_note_articulations(std::string_view names, Articulation &selection) {
    while (!names.empty()) {
        const auto space = names.find(' ');
        const auto name = names.substr(0, space);
        const auto flag = std::ranges::find(note_articulations, name, &NoteArticulation::name);
        if (flag == std::end(note_articulations)) {
            return false;
        }
        selection.flags |= flag->flags;
        selection.flags2 |= flag->flags2;
        if (space == std::string_view::npos) {
            return true;
        }
        names.remove_prefix(space + 1);
    }
    return false;
}

// ─────────────────────────────────────
static void set_articulation(Engine &engine, const char *name) {
    engine.articulation = {};
    std::string_view selection{name};
    if (selection == "none") {
        return;
    }
    if (selection.starts_with("text ")) {
        selection.remove_prefix(sizeof("text ") - 1);
    } else {
        Articulation flags;
        if (parse_note_articulations(selection, flags)) {
            engine.articulation = flags;
            return;
        }
    }

    if (engine.instrument >= 0 && engine.api.text_articulations) {
        const auto separator = selection.find('|');
        const auto technique =
            separator == std::string_view::npos ? selection : selection.substr(separator + 1);
        const auto &available = engine.available_text_articulations();
        const auto match = std::ranges::find_if(available, [&](const TextArticulation &entry) {
            return entry.name == technique && (separator == std::string_view::npos ||
                                               entry.preset == selection.substr(0, separator));
        });
        if (match != available.end()) {
            engine.articulation.text = &*match;
            engine.articulation.text_starts_at_note = true;
            return;
        }
    }
    fprintf(stderr, "[x.muse-sampler~] articulation '%s' unavailable. Using none\n", name);
}

// ─────────────────────────────────────
static void list_articulations(Engine &engine) {
    if (engine.instrument < 0) {
        fprintf(stderr, "[x.muse-sampler~] load an instrument to get articulations\n");
        return;
    }
    if (engine.api.text_articulations) {
        const auto &available = engine.available_text_articulations();
        if (available.empty()) {
            fprintf(stderr, "[x.muse-sampler~] no text articulations for instrument %d\n",
                    engine.instrument);
        } else {
            fprintf(stderr, "[x.muse-sampler~] text articulations for instrument %d\n",
                    engine.instrument);
            for (const auto &entry : available) {
                fprintf(stderr, "[x.muse-sampler~]   set articulation text %s%s%s\n",
                        entry.preset.c_str(), entry.preset.empty() ? "" : "|", entry.name.c_str());
            }
        }
    } else {
        fprintf(stderr,
                "[x.muse-sampler~] this MuseSampler library does not report text articulations\n");
    }

    fprintf(stderr,
            "[x.muse-sampler~] note articulations for 'set articulation' (availability varies by "
            "instrument)\n");
    std::string line = "none";
    for (const auto &flag : note_articulations) {
        if (line.size() + flag.name.size() + 1 > 100) {
            fprintf(stderr, "[x.muse-sampler~]   %s\n", line.c_str());
            line.clear();
        }
        if (!line.empty()) {
            line += ' ';
        }
        line += flag.name;
    }
    fprintf(stderr, "[x.muse-sampler~]   %s\n", line.c_str());
}

// ─────────────────────────────────────
static void handle(Engine &engine, const msipc::Command &cmd) {
    switch (cmd.type) {
    case msipc::SELECT:
        if (!engine.select(cmd.pitch)) {
            fprintf(stderr, "[x.muse-sampler~] could not select instrument %d\n", cmd.pitch);
        }
        break;

    case msipc::NOTE:
        if (!engine.sampler || !engine.track) {
            break;
        }

        if (cmd.velocity > 0) {
            ms_AuditionStartNoteEvent_5 event{};

            event._pitch = cmd.pitch;
            event._offset_cents = cmd.cents;
            event._dynamics = cmd.velocity / 127.0;
            event._articulation = static_cast<ms_NoteArticulation>(engine.articulation.flags);
            event._articulation_2 = static_cast<ms_NoteArticulation2>(engine.articulation.flags2);
            event._notehead = ms_NoteHead_Normal;
            const auto *text = engine.articulation.text;
            event._active_presets = text ? text->preset.c_str() : "";
            event._active_text_articulation = text ? text->name.c_str() : "";
            event._articulation_text_starts_at_note = engine.articulation.text_starts_at_note;
            event._active_syllable = "";

            if (engine.api.start_note(engine.sampler, engine.track, event) == ms_Result_OK) {
                engine.articulation.text_starts_at_note = false;
            }
        } else {
            ms_AuditionStopNoteEvent event{};
            event._pitch = cmd.pitch;

            engine.api.stop_note(engine.sampler, engine.track, event);
        }
        break;

    case msipc::RESET:
        if (engine.sampler) {
            engine.api.all_off(engine.sampler);
        }
        break;

    case msipc::LIST_ARTICULATIONS:
        list_articulations(engine);
        break;

    case msipc::SET_ARTICULATION:
        set_articulation(engine, cmd.articulation.data());
        break;

    case msipc::LIST: {
        auto instruments = engine.api.instruments();
        auto inst = instruments ? engine.api.next(instruments) : nullptr;
        if (!inst) {
            fprintf(stderr, "[x.muse-sampler~] no instruments available\n");
        }
        for (; inst; inst = engine.api.next(instruments)) {
            const char *name = engine.api.name(inst);
            fprintf(stderr, "[x.muse-sampler~] %d %s\n", engine.api.id(inst), name ? name : "");
        }
        break;
    }
    }
}

// ─────────────────────────────────────
int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: mscore /shared-memory-name\n");
        return 2;
    }
    int fd = shm_open(argv[1], O_RDWR, 0600);
    if (fd < 0) {
        perror("shm_open");
        return 2;
    }
    void *p = mmap(nullptr, sizeof(msipc::Shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        perror("mmap");
        return 2;
    }
    auto *shared = static_cast<msipc::Shared *>(p);
    if (shared->magic != msipc::MAGIC || !shared->cmd_write.is_lock_free() ||
        !shared->audio_write.is_lock_free()) {
        fprintf(stderr, "[x.muse-sampler~] incompatible shared memory\n");
        return 2;
    }
    const char *path = getenv("MUSESAMPLER_LIBRARY");
    char default_path[4096] = {};
    if (!path) {
        const char *home = getenv("HOME");
        if (!home) {
            shared->status.store(-99);
            return 2;
        }
        snprintf(default_path, sizeof(default_path),
                 "%s/.local/share/MuseSampler/lib/libMuseSamplerCoreLib.so", home);
        path = default_path;
    }
    Api api;
    if (!load_api(api, path)) {
        shared->status.store(-98);
        return 2;
    }
    int init_result = api.init();
    if (init_result != 0) {
        fprintf(stderr, "[x.muse-sampler~] ms_init_3 = %d\n", init_result);
        shared->status.store(init_result);
        dlclose(api.lib);
        return 1;
    }
    shared->status.store(1);
    fprintf(stderr, "[x.muse-sampler~] initialized at %u Hz\n", shared->sample_rate);
    {
        Engine engine(api, shared->sample_rate);
        float left[msipc::BLOCK] = {}, right[msipc::BLOCK] = {};
        float *channels[] = {left, right};
        const struct timespec delay = {0, 1000000};
        while (!shared->stop.load(std::memory_order_acquire)) {
            msipc::Command cmd;
            while (msipc::receive(shared, &cmd)) {
                handle(engine, cmd);
            }
            uint32_t fill = shared->audio_write.load(std::memory_order_acquire) -
                            shared->audio_read.load(std::memory_order_acquire);
            if (fill < msipc::TARGET_FRAMES && fill + msipc::BLOCK <= msipc::AUDIO_CAPACITY) {
                std::memset(left, 0, sizeof(left));
                std::memset(right, 0, sizeof(right));
                if (engine.sampler) {
                    ms_OutputBuffer output{channels, int(msipc::BLOCK), 2};
                    int result = api.process(engine.sampler, output, 0);
                    engine.position += msipc::BLOCK;
                    if (result != ms_Result_OK) {
                        std::memset(left, 0, sizeof(left));
                        std::memset(right, 0, sizeof(right));
                    }
                }
                for (uint32_t i = 0; i < msipc::BLOCK; ++i) {
                    msipc::push_frame(shared, {left[i], right[i]});
                }
            } else {
                nanosleep(&delay, nullptr);
            }
        }
    }
    api.deinit();
    dlclose(api.lib);
    munmap(shared, sizeof(msipc::Shared));
    return 0;
}
