#include <string>
#include <m_pd.h>
#include <cstdio>
#include <cstring>

extern "C" {
#include <g_canvas.h>
#include <s_stuff.h>
}

static t_class *xlab_class;

// ─────────────────────────────────────
struct xlab {
    t_object obj;
};

// ─────────────────────────────────────
// linux theme

#ifdef __linux__
static bool update_theme() {
    FILE *fp = popen("gdbus call --session "
                     "--dest org.freedesktop.portal.Desktop "
                     "--object-path /org/freedesktop/portal/desktop "
                     "--method org.freedesktop.portal.Settings.Read "
                     "org.freedesktop.appearance color-scheme 2>/dev/null",
                     "r");

    if (!fp) {
        return false;
    }

    char buf[128] = {};
    fgets(buf, sizeof(buf), fp);

    if (pclose(fp) != 0) {
        return false;
    }

    bool dark = strstr(buf, "uint32 1") != nullptr;

    t_atom colors[4];

    SETSYMBOL(colors + 0, gensym(dark ? "#dddddd" : "#222222"));
    SETSYMBOL(colors + 1, gensym(dark ? "#242424" : "#ffffff"));
    SETSYMBOL(colors + 2, gensym(dark ? "#a99aff" : "#654ff0"));
    SETSYMBOL(colors + 3, gensym(dark ? "#e57373" : "#cc4444"));

    t_pd *receiver = gensym("pd")->s_thing;

    if (receiver) {
        pd_typedmess(receiver, gensym("colors"), 4, colors);
    }

    return dark;
}
#endif

// ─────────────────────────────────────
static void xlab_add_path(t_canvas *canvas, const std::string &path) {
    if (!canvas || path.empty()) {
        return;
    }

    t_atom args[2];
    SETSYMBOL(&args[0], gensym("-path"));
    SETSYMBOL(&args[1], gensym(path.c_str()));

    // Equivalent to sending: declare -path <path>
    pd_typedmess(reinterpret_cast<t_pd *>(canvas), gensym("declare"), 2, args);
}

// ─────────────────────────────────────
static void xlab_add_paths(t_canvas *canvas) {
    const char *external_dir = class_gethelpdir(xlab_class);
    if (!external_dir || !external_dir[0]) {
        logpost(nullptr, 2, "[xlab] could not determine its installation directory");
        return;
    }

    std::string xlab_lib_path = external_dir;
    xlab_add_path(canvas, xlab_lib_path);
    xlab_add_path(canvas, xlab_lib_path + "/sf");
    xlab_add_path(canvas, xlab_lib_path + "/lua/pd-upic");
    xlab_add_path(canvas, xlab_lib_path + "/lua/pd-orchidea");
}

// ─────────────────────────────────────
static void *xlab_new() {
    auto *x = reinterpret_cast<xlab *>(pd_new(xlab_class));
    t_canvas *canvas = canvas_getcurrent();
    if (!canvas) {
        pd_error(x, "[xlab] could not find the current canvas");
        return x;
    }

    xlab_add_paths(canvas);

    return x;
}

// ─────────────────────────────────────
static void xlab_load_dependency(t_canvas *canvas, const char *library) {
    std::string xlab_lib_path = class_gethelpdir(xlab_class);
    const std::string path = xlab_lib_path + "/" + library;
    if (!sys_load_lib(canvas, path.c_str())) {
        logpost(nullptr, 2,
                "[xlab] %s could not be loaded; some objects or "
                "abstractions will not work",
                library);
    }
}

// ─────────────────────────────────────
extern "C" void xlab_setup() {
    int major;
    int minor;
    int micro;

    sys_getversion(&major, &minor, &micro);
    const bool pd_is_too_old = major < 0 || (major == 0 && minor < 57);
    if (pd_is_too_old) {
        pd_error(nullptr,
                 "[xlab] Pd %d.%d.%d is too old; "
                 "Pd 0.57 or newer is required",
                 major, minor, micro);
        return;
    }

    xlab_class = class_new(gensym("xlab"), reinterpret_cast<t_newmethod>(xlab_new), nullptr,
                           sizeof(xlab), CLASS_DEFAULT, A_NULL);

    t_canvas *canvas = canvas_getcurrent();
    xlab_load_dependency(canvas, "lua");
    xlab_load_dependency(canvas, "py4pd");
    xlab_load_dependency(canvas, "x.autofit");
    post("[xlab] version %d.%d.%d built on %s %s", 0, 2, 1, __DATE__, __TIME__);
}
