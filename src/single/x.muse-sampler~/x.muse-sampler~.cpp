#include "ipc.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <exception>
#include <fcntl.h>
#include <limits>
#include <m_pd.h>
#include <new>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char **environ;

t_class *museClass = nullptr;
extern "C" void setup_x0x2emuse0x2dsampler_tilde();

// ─────────────────────────────────────
struct State {
    msipc::Shared *shared = nullptr;
    pid_t child = -1;
    int log_fd = -1;
    std::thread log_reader;
    int sample_rate = 0;
    int block_size = 0;
    int instrument = -1;
    msipc::ArticulationName articulation{};
    std::string shm_name;
    bool launched = false;
    unsigned drop_count = 0;
};

// ─────────────────────────────────────
struct Object {
    t_object object;
    State *state;
};

// ─────────────────────────────────────
static std::string helper_path() {
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(&setup_x0x2emuse0x2dsampler_tilde), &info) ||
        !info.dli_fname) {
        return "mscore";
    }
    std::string file = info.dli_fname;
    size_t slash = file.find_last_of('/');
    if (slash == std::string::npos) {
        return "./mscore";
    }
    return file.substr(0, slash + 1) + "mscore";
}

// ─────────────────────────────────────
static void post_helper_message(t_pd *owner, void *data) {
    auto *line = static_cast<char *>(data);
    if (owner) {
        post("%s", line);
    }
    free(line);
}

static void read_helper_log(t_pdinstance *instance, t_pd *owner, int fd) {
    char buffer[4096];
    char line[MAXPDSTRING - 1];
    size_t length = 0;

    auto queue_line = [&] {
        if (length == 0) {
            return;
        }
        line[length] = '\0';
        if (char *message = strdup(line)) {
            pd_queue_mess(instance, owner, message, post_helper_message);
        }
        length = 0;
    };

    for (;;) {
        const ssize_t count = read(fd, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            break;
        }
        for (ssize_t i = 0; i < count; ++i) {
            if (buffer[i] == '\n') {
                queue_line();
            } else if (length < sizeof(line) - 1) {
                line[length++] = buffer[i];
            }
        }
    }
    queue_line();
}

// ─────────────────────────────────────
static int spawn_helper(State *s, const char *path, char *const *args) {
    int log_socket[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, log_socket) < 0) {
        return errno;
    }

    pid_t pid = -1;
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (err == 0) {
        err = posix_spawn_file_actions_adddup2(&actions, log_socket[1], STDERR_FILENO);
        if (err == 0) {
            err = posix_spawn(&pid, path, &actions, nullptr, args, environ);
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    close(log_socket[1]);
    if (err != 0) {
        close(log_socket[0]);
        return err;
    }

    s->child = pid;
    s->log_fd = log_socket[0];
    return 0;
}

// ─────────────────────────────────────
static void stop_helper(Object *x) {
    State *s = x->state;
    if (!s) {
        return;
    }
    if (s->shared) {
        s->shared->stop.store(1, std::memory_order_release);
    }
    if (s->child > 0) {
        // Called only during DSP graph rebuild/object destruction, never in perform().
        int status = 0;
        pid_t result;
        do {
            result = waitpid(s->child, &status, WNOHANG);
        } while (result < 0 && errno == EINTR);
        if (result == 0) {
            kill(s->child, SIGTERM);
            while (waitpid(s->child, &status, 0) < 0 && errno == EINTR) {
            }
        }
    }
    if (s->log_fd >= 0) {
        // Wake the reader even if a descendant of the helper inherited stderr.
        shutdown(s->log_fd, SHUT_RD);
        if (s->log_reader.joinable()) {
            s->log_reader.join();
            pd_queue_cancel(&x->object.ob_pd);
        }
        close(s->log_fd);
        s->log_fd = -1;
    }
    if (s->shared) {
        munmap(s->shared, sizeof(msipc::Shared));
        s->shared = nullptr;
    }
    if (!s->shm_name.empty()) {
        shm_unlink(s->shm_name.c_str());
    }
    s->shm_name.clear();
    s->child = -1;
    s->launched = false;
}

// ─────────────────────────────────────
static bool start(Object *x, int sample_rate) {
    State *s = x->state;
    stop_helper(x);
    static std::atomic<unsigned> serial{0};
    char name[128];
    snprintf(name, sizeof(name), "/pd-muse-%ld-%u", long(getpid()), ++serial);
    s->shm_name = name;
    int fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0) {
        pd_error(x, "[x.muse-sampler~] shm_open: %s", strerror(errno));
        return false;
    }
    if (ftruncate(fd, sizeof(msipc::Shared)) < 0) {
        pd_error(x, "[x.muse-sampler~] ftruncate: %s", strerror(errno));
        close(fd);
        shm_unlink(name);
        s->shm_name.clear();
        return false;
    }
    void *p = mmap(nullptr, sizeof(msipc::Shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        pd_error(x, "[x.muse-sampler~] mmap: %s", strerror(errno));
        shm_unlink(name);
        s->shm_name.clear();
        return false;
    }
    s->shared = new (p) msipc::Shared;
    s->shared->sample_rate = sample_rate;
    std::string helper = helper_path();
    char *args[] = {const_cast<char *>(helper.c_str()), name, nullptr};
    int err = spawn_helper(s, helper.c_str(), args);
    if (err != 0) {
        pd_error(x, "[x.muse-sampler~] could not start %s: %s", helper.c_str(), strerror(err));
        stop_helper(x);
        return false;
    }
    try {
        s->log_reader = std::thread(read_helper_log, pd_this, &x->object.ob_pd, s->log_fd);
    } catch (const std::exception &error) {
        pd_error(x, "[x.muse-sampler~] could not start helper log reader: %s", error.what());
        stop_helper(x);
        return false;
    }
    s->launched = true;
    if (s->instrument >= 0) {
        msipc::send(s->shared, {msipc::SELECT, s->instrument, 0, 0});
    }
    if (s->articulation.front()) {
        msipc::send(s->shared, {msipc::SET_ARTICULATION, 0, 0, 0, s->articulation});
    }
    post("[x.muse-sampler~] started helper pid %d", int(s->child));
    post("[x.muse-sampler~] loading");
    return true;
}

// ─────────────────────────────────────
static bool command(Object *x, msipc::Command c) {
    State *s = x->state;
    if (s && s->shared && !msipc::send(s->shared, c)) {
        pd_error(x, "[x.muse-sampler~] command ring full");
        return false;
    }
    return true;
}

// ─────────────────────────────────────
static void instruments(Object *x) {
    //
    command(x, {msipc::LIST, 0, 0, 0});
}

// ─────────────────────────────────────
static void get(Object *x, t_symbol *key) {
    if (key == gensym("instruments")) {
        instruments(x);
    } else if (key == gensym("articulations")) {
        if (x->state->shared) {
            command(x, {msipc::LIST_ARTICULATIONS, 0, 0, 0});
        } else {
            pd_error(x, "[x.muse-sampler~] enable DSP to get articulations");
        }
    }
}

// ─────────────────────────────────────
static void select_instrument(Object *x, t_floatarg v) {
    if (!std::isfinite(v) || v < 0 || double(v) > std::numeric_limits<int>::max() ||
        std::trunc(v) != v) {
        pd_error(x, "[x.muse-sampler~] expected integer instrument ID");
        return;
    }
    State *s = x->state;
    if (command(x, {msipc::SELECT, int(v), 0, 0})) {
        s->instrument = int(v);
        s->articulation = {};
    }
}

// ─────────────────────────────────────
static void set_articulation(Object *x, int argc, const t_atom *argv) {
    msipc::Command change{msipc::SET_ARTICULATION, 0, 0, 0};
    size_t length = 0;
    for (int i = 0; i < argc; ++i) {
        const t_atom *atom = argv + i;
        char number[MAXPDSTRING];
        std::string_view word;
        if (atom->a_type == A_SYMBOL) {
            word = atom_getsymbol(atom)->s_name;
        } else if (atom->a_type == A_FLOAT) {
            atom_string(atom, number, sizeof(number));
            word = number;
        } else {
            pd_error(x, "[x.muse-sampler~] expected an articulation name");
            return;
        }
        if (length + (i > 0) + word.size() >= change.articulation.size()) {
            pd_error(x, "[x.muse-sampler~] articulation name is too long");
            return;
        }
        if (i > 0) {
            change.articulation[length++] = ' ';
        }
        std::copy(word.begin(), word.end(), change.articulation.begin() + length);
        length += word.size();
    }
    if (length == 0) {
        pd_error(x, "[x.muse-sampler~] expected 'set articulation <name>'");
        return;
    }
    if (command(x, change)) {
        x->state->articulation = change.articulation;
    }
}

// ─────────────────────────────────────
static void set(Object *x, t_symbol *, int argc, t_atom *argv) {
    if (argc > 0 && argv[0].a_type == A_SYMBOL && atom_getsymbol(argv) == gensym("articulation")) {
        set_articulation(x, argc - 1, argv + 1);
        return;
    }
    if (argc == 2 && argv[0].a_type == A_SYMBOL && atom_getsymbol(argv) == gensym("instrument")) {
        --argc;
        ++argv;
    }
    if (argc == 1 && argv[0].a_type == A_FLOAT) {
        select_instrument(x, atom_getfloat(argv));
    } else {
        pd_error(x, "[x.muse-sampler~] expected 'set instrument <id>'");
    }
}

// ─────────────────────────────────────
static void note(Object *x, t_floatarg pitch, t_floatarg velocity, t_floatarg cents) {
    if (!std::isfinite(pitch) || !std::isfinite(velocity) || !std::isfinite(cents) || pitch < 0 ||
        pitch > 127 || velocity < 0 || velocity > 127 || cents < -100 || cents > 100) {
        pd_error(x, "[x.muse-sampler~] invalid note arguments");
        return;
    }
    command(x, {msipc::NOTE, int(pitch), int(velocity), int(cents)});
}

// ─────────────────────────────────────
static void note_off(Object *x, t_floatarg pitch, t_floatarg) {
    note(x, pitch, 0, 0);
}
static void list(Object *x, t_symbol *, int argc, t_atom *argv) {
    if (argc == 2 && argv[0].a_type == A_FLOAT && argv[1].a_type == A_FLOAT) {
        note(x, atom_getfloat(argv), atom_getfloat(argv + 1), 0);
    }
}

// ─────────────────────────────────────
static void reset(Object *x) {
    command(x, {msipc::RESET, 0, 0, 0});
}

// ─────────────────────────────────────
static t_int *perform(t_int *w) {
    auto *x = reinterpret_cast<Object *>(w[1]);
    auto *left = reinterpret_cast<t_sample *>(w[2]);
    auto *right = reinterpret_cast<t_sample *>(w[3]);
    const int frames = int(w[4]);
    auto *s = x->state;
    if (!s || !s->shared || s->shared->status.load(std::memory_order_acquire) != 1) {
        std::fill_n(left, frames, 0);
        std::fill_n(right, frames, 0);
        return w + 5;
    }
    for (int i = 0; i < frames; ++i) {
        msipc::Frame frame{};
        if (!msipc::pop_frame(s->shared, &frame)) {
            ++s->drop_count;
        }
        left[i] = frame.left;
        right[i] = frame.right;
    }
    return w + 5;
}

// ─────────────────────────────────────
static void dsp(Object *x, t_signal **sp) {
    State *s = x->state;
    const int sr = int(sp[0]->s_sr);
    const int frames = sp[0]->s_n;
    if (sr > 0 && (s->sample_rate != sr || !s->launched)) {
        s->sample_rate = sr;
        start(x, sr);
    }
    s->block_size = frames;
    dsp_add(perform, 4, x, sp[0]->s_vec, sp[1]->s_vec, t_int(frames));
}

// ─────────────────────────────────────
static void status(Object *x) {
    State *s = x->state;

    if (!s || !s->shared) {
        post("[x.muse-sampler~] helper not running");
        return;
    }

    auto *sh = s->shared;

    post("Status: %d", sh->status.load());
    post("Commands written: %u", sh->cmd_write.load());
    post("Commands read: %u", sh->cmd_read.load());
    post("Audio written: %u", sh->audio_write.load());
    post("Audio read: %u", sh->audio_read.load());
    post("Underruns: %u", s->drop_count);
}

// ─────────────────────────────────────
static void *create(t_symbol *, int argc, t_atom *argv) {
    auto *x = reinterpret_cast<Object *>(pd_new(museClass));
    x->state = new State;
    outlet_new(&x->object, &s_signal);
    outlet_new(&x->object, &s_signal);
    if (argc == 2 && argv[0].a_type == A_SYMBOL && argv[1].a_type == A_FLOAT &&
        (atom_getsymbol(argv) == gensym("-inst") || atom_getsymbol(argv) == gensym("-i"))) {
        select_instrument(x, atom_getfloat(argv + 1));
    } else if (argc) {
        pd_error(x, "[x.muse-sampler~] expected '-inst <id>'");
    }
    return x;
}

// ─────────────────────────────────────
static void destroy(Object *x) {
    stop_helper(x);
    delete x->state;
}

// ─────────────────────────────────────
extern "C" void setup_x0x2emuse0x2dsampler_tilde() {
    museClass = class_new(gensym("x.muse-sampler~"), (t_newmethod)create, (t_method)destroy,
                          sizeof(Object), CLASS_DEFAULT, A_GIMME, 0);
    class_addmethod(museClass, (t_method)dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(museClass, (t_method)instruments, gensym("instruments"), A_NULL);
    class_addmethod(museClass, (t_method)get, gensym("get"), A_SYMBOL, 0);
    class_addmethod(museClass, (t_method)set, gensym("set"), A_GIMME, 0);
    class_addmethod(museClass, (t_method)note, gensym("noteon"), A_FLOAT, A_FLOAT, A_DEFFLOAT, 0);
    class_addmethod(museClass, (t_method)note_off, gensym("noteoff"), A_FLOAT, A_DEFFLOAT, 0);
    class_addmethod(museClass, (t_method)reset, gensym("reset"), A_NULL);
    class_addmethod(museClass, (t_method)status, gensym("status"), A_NULL);
    class_addlist(museClass, (t_method)list);
}
