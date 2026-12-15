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
static void update_console_theme(bool dark) {
    pdgui_vmess("set", "si", "::xlab_dark", (int)dark);

    pdgui_vmess("eval", "r", R"tcl({
        if {[winfo exists .pdwindow]} {

            if {$::xlab_dark} {
                set bg      "#1e1e2e"
                set fg      "#cdd6f4"
                set surface "#313244"
                set overlay "#6c7086"
                set blue    "#89b4fa"
                set red     "#f38ba8"
            } else {
                set bg      "#eff1f5"
                set fg      "#4c4f69"
                set surface "#ccd0da"
                set overlay "#7c7f93"
                set blue    "#1e66f5"
                set red     "#d20f39"
            }

            # Hide console menu bar
            .pdwindow configure -menu {} -background $bg

            # Console text
            .pdwindow.text.internal configure \
                -background $bg \
                -foreground $fg \
                -selectbackground $blue \
                -selectforeground $bg \
                -insertbackground $fg

            # Log colors
            set t .pdwindow.text.internal

            $t tag configure log0 -foreground $red -background $surface
            $t tag configure log1 -foreground $red
            $t tag configure log2 -foreground $fg
            $t tag configure log3 -foreground $blue

            for {set i 4} {$i <= 24} {incr i} {
                $t tag configure log$i -foreground $overlay
            }

            # Header background
            foreach w {
                .pdwindow.header
                .pdwindow.header.pad1
                .pdwindow.header.ioframe
            } {
                $w configure -background $surface
            }

            # Header labels
            foreach w {
                .pdwindow.header.loglabel
                .pdwindow.header.ioframe.iostate
            } {
                $w configure \
                    -background $surface \
                    -foreground $fg
            }

            # Audio I/O error indicator
            set dio .pdwindow.header.ioframe.dio

            if {[$dio cget -foreground] eq "red"} {
                $dio configure -background $surface
            } else {
                $dio configure \
                    -background $surface \
                    -foreground $surface
            }

            # DSP checkbox
            .pdwindow.header.dsp configure \
                -background $surface \
                -foreground $fg \
                -activebackground $surface \
                -activeforeground $blue \
                -selectcolor $bg

            # Log selector
            .pdwindow.header.logmenu configure \
                -background $surface \
                -foreground $fg \
                -activebackground $blue \
                -activeforeground $bg \
                -highlightbackground $surface

            .pdwindow.header.logmenu.menu configure \
                -background $surface \
                -foreground $fg \
                -activebackground $blue \
                -activeforeground $bg

            # Scrollbar
            .pdwindow.scroll configure \
                -background $surface \
                -activebackground $overlay \
                -troughcolor $bg \
                -highlightbackground $bg \
                -borderwidth 0
        }
    })tcl");
}

// ─────────────────────────────────────
static void update_theme() {
    const char *username = std::getenv("USER");
    if (strcmp(username, "neimog") != 0) {
        return;
    }

    FILE *fp = popen("gdbus call --session "
                     "--dest org.freedesktop.portal.Desktop "
                     "--object-path /org/freedesktop/portal/desktop "
                     "--method org.freedesktop.portal.Settings.Read "
                     "org.freedesktop.appearance color-scheme 2>/dev/null",
                     "r");

    if (!fp) {
        return;
    }

    char buf[128] = {};
    fgets(buf, sizeof(buf), fp);

    if (pclose(fp) != 0) {
        return;
    }

    bool dark = strstr(buf, "uint32 1") != nullptr;

    t_atom colors[4];

    // Catppuccin Mocha (dark) / Latte (light)
    SETSYMBOL(colors + 0, gensym(dark ? "#cdd6f4" : "#4c4f69")); // Text
    SETSYMBOL(colors + 1, gensym(dark ? "#1e1e2e" : "#eff1f5")); // Base
    SETSYMBOL(colors + 2, gensym(dark ? "#89b4fa" : "#1e66f5")); // Blue
    SETSYMBOL(colors + 3, gensym(dark ? "#f38ba8" : "#d20f39")); // Red

    t_pd *receiver = gensym("pd")->s_thing;

    if (receiver) {
        pd_typedmess(receiver, gensym("colors"), 4, colors);
    }

    // Hide the menu bar in all patch windows
    // pdgui_vmess("eval", "r",
    //             "{"
    //             "    if {![info exists ::xlab_hide_menubar]} {"
    //             "        set ::xlab_hide_menubar 1;"
    //             "        bind PatchWindow <<Loading>> {+%W configure -menu {}};"
    //             "    };"
    //             "    foreach w [winfo children .] {"
    //             "        if {[winfo class $w] eq \"PatchWindow\"} {"
    //             "            $w configure -menu {};"
    //             "        };"
    //             "    };"
    //             "}");

    update_console_theme(dark);
}
#endif

// ─────────────────────────────────────
static void xlab_add_path(const std::string &path) {
    if (path.empty()) {
        return;
    }

    t_pd *pd = gensym("pd")->s_thing;

    if (!pd) {
        return;
    }

    t_atom args[2];
    SETSYMBOL(&args[0], gensym(path.c_str()));
    SETFLOAT(&args[1], -1);

    pd_typedmess(pd, gensym("add-to-path"), 2, args);
}

// ─────────────────────────────────────
static int xlab_is_plugdata(void) {
    return gensym("#plugdata_print")->s_thing != NULL;
}

// ─────────────────────────────────────
static void xlab_add_paths() {
    const char *external_dir = class_gethelpdir(xlab_class);
    if (!external_dir || !external_dir[0]) {
        logpost(nullptr, 2, "[xlab] could not determine its installation directory");
        return;
    }
    std::string path = external_dir;
    xlab_add_path(path);
    xlab_add_path(path + "/sf");
    xlab_add_path(path + "/lua/pd-upic");
    xlab_add_path(path + "/lua/pd-orchidea");
}

// ─────────────────────────────────────
static void *xlab_new() {
    auto *x = reinterpret_cast<xlab *>(pd_new(xlab_class));
    // xlab_add_paths();
#ifdef __linux__
    if (!xlab_is_plugdata()) {
        update_theme();
    }
#endif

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

    xlab_add_paths();

    t_canvas *canvas = canvas_getcurrent();

    if (!xlab_is_plugdata()) {
        xlab_load_dependency(canvas, "lua");
#ifdef __linux__
        update_theme();
#endif
    }

#ifdef _WIN32
    _putenv_s("XLAB_VERSION_MAJOR", std::to_string(XLAB_VERSION_MAJOR).c_str());
    _putenv_s("XLAB_VERSION_MINOR", std::to_string(XLAB_VERSION_MINOR).c_str());
    _putenv_s("XLAB_VERSION_PATCH", std::to_string(XLAB_VERSION_PATCH).c_str());
#else
    setenv("XLAB_VERSION_MAJOR", std::to_string(XLAB_VERSION_MAJOR).c_str(), 1);
    setenv("XLAB_VERSION_MINOR", std::to_string(XLAB_VERSION_MINOR).c_str(), 1);
    setenv("XLAB_VERSION_PATCH", std::to_string(XLAB_VERSION_PATCH).c_str(), 1);
#endif

    xlab_load_dependency(canvas, "py4pd");
    xlab_load_dependency(canvas, "x.autofit");
    xlab_load_dependency(canvas, "x.luaconf");
    post("[xlab] version %d.%d.%d built on %s %s", XLAB_VERSION_MAJOR, XLAB_VERSION_MINOR,
         XLAB_VERSION_PATCH, __DATE__, __TIME__);

    post("[xlab] version %d.%d.%d built on %s %s", XLAB_VERSION_MAJOR, XLAB_VERSION_MINOR,
         XLAB_VERSION_PATCH, __DATE__, __TIME__);
}
