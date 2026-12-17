cpmaddpackage(
    NAME
    Gem
    GITHUB_REPOSITORY
    umlaeute/Gem
    GIT_TAG
    v0.95
    DOWNLOAD_ONLY
    YES)

set(GEM_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/gem-generated")
file(MAKE_DIRECTORY "${GEM_GENERATED_INCLUDE_DIR}/Gem")
file(WRITE "${GEM_GENERATED_INCLUDE_DIR}/Gem/GemGLconfig.h" "/* Generated for external clients. */\n")

# ──────────────────────────────────────
pd_add_external(x.gem.particles "${CMAKE_CURRENT_SOURCE_DIR}/x.gem.particles.cpp")
target_include_directories(x.gem.particles PRIVATE "${Gem_SOURCE_DIR}/src" "${GEM_GENERATED_INCLUDE_DIR}")

# ╭──────────────────────────────────────╮
# │             Gem Stream               │
# ╰──────────────────────────────────────╯
cpmaddpackage(
    NAME
    GStreamer
    GITHUB_REPOSITORY
    GStreamer/gstreamer
    GIT_TAG
    1.28.10
    DOWNLOAD_ONLY
    YES)

find_program(MESON_EXECUTABLE meson REQUIRED)
find_package(PkgConfig REQUIRED)

# ─────────────────────────────────────
# Build directories
set(GSTREAMER_INSTALL_DIR "${CMAKE_BINARY_DIR}/gstreamer-static")
set(GSTREAMER_BUILD_DIR "${CMAKE_BINARY_DIR}/gstreamer-build")
set(GSTREAMER_PKGCONFIG_DIR "${GSTREAMER_INSTALL_DIR}/lib/pkgconfig")
set(GSTREAMER_PLUGINS_PKGCONFIG_DIR "${GSTREAMER_INSTALL_DIR}/lib/gstreamer-1.0/pkgconfig")

# ─────────────────────────────────────
# Static plugins
set(GSTREAMER_PLUGIN_NAMES
    coreelements
    app
    videorate
    videoconvertscale
    audioconvert
    audioresample
    audioparsers
    videoparsersbad
    fdkaac
    flv
    rtmp2)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND GSTREAMER_PLUGIN_NAMES va)
endif()

set(GSTREAMER_PLUGINS)
foreach(PLUGIN IN LISTS GSTREAMER_PLUGIN_NAMES)
    list(APPEND GSTREAMER_PLUGINS "${CMAKE_STATIC_LIBRARY_PREFIX}gst${PLUGIN}${CMAKE_STATIC_LIBRARY_SUFFIX}")
endforeach()

string(JOIN ";" GSTREAMER_PLUGINS_ARG ${GSTREAMER_PLUGINS})

# ─────────────────────────────────────
# Meson configuration
set(GSTREAMER_OPTIONS
    "--prefix=${GSTREAMER_INSTALL_DIR}"
    --libdir=lib
    --buildtype=release
    --default-library=static
    -Dauto_features=disabled
    -Db_staticpic=true
    -Dorc=enabled
    -Dtls=enabled
    # Static library
    -Dgst-full=enabled
    -Dgst-full-target-type=static_library
    -Dgst-full-libraries=gstreamer-app-1.0,gstreamer-video-1.0
    -Dgst-full=enabled
    -Dgst-full-target-type=static_library
    -Dgstreamer:gstreamer-static-full=true
    # Plugin collections
    -Dbase=enabled
    -Dgood=enabled
    -Dbad=enabled
    # Plugins Base
    -Dgst-plugins-base:app=enabled
    -Dgst-plugins-base:videorate=enabled
    -Dgst-plugins-base:videoconvertscale=enabled
    -Dgst-plugins-base:audioconvert=enabled
    -Dgst-plugins-base:audioresample=enabled
    # Plugins Good
    -Dgst-plugins-good:audioparsers=enabled
    -Dgst-plugins-good:flv=enabled
    # Plugins Bad
    -Dgst-plugins-bad:videoparsers=enabled
    -Dgst-plugins-bad:fdkaac=enabled
    -Dgst-plugins-bad:rtmp2=enabled
    -Dgst-plugins-bad:opencv=disabled
    # Disable unnecessary components
    -Dges=disabled
    -Ddevtools=disabled
    -Drtsp_server=disabled
    -Dgst-examples=disabled
    -Dpython=disabled
    -Dlibav=disabled
    -Dugly=disabled
    -Dtests=disabled
    -Dexamples=disabled
    -Ddoc=disabled
    -Dintrospection=disabled)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND GSTREAMER_OPTIONS -Dgst-plugins-bad:va=enabled)
endif()

if(MINGW)
    # auto_features=disabled also disables glib-networking's automatic TLS backends.
    list(APPEND GSTREAMER_OPTIONS -Dglib-networking:gnutls=enabled)
endif()

# ─────────────────────────────────────
# Build static GStreamer
if(NOT EXISTS "${GSTREAMER_PKGCONFIG_DIR}/gstreamer-full-1.0.pc")
    message(STATUS "Building static GStreamer")
    message(STATUS "GStreamer plugins: ${GSTREAMER_PLUGINS_ARG}")
    set(GSTREAMER_RECONFIGURE)

    if(EXISTS "${GSTREAMER_BUILD_DIR}/build.ninja")
        set(GSTREAMER_RECONFIGURE --reconfigure)
    endif()

    # Configure
    execute_process(
        COMMAND "${MESON_EXECUTABLE}" setup ${GSTREAMER_RECONFIGURE} "${GSTREAMER_BUILD_DIR}" "${GStreamer_SOURCE_DIR}"
                ${GSTREAMER_OPTIONS} "-Dgst-full-plugins=${GSTREAMER_PLUGINS_ARG}" RESULT_VARIABLE GSTREAMER_RESULT)
    if(NOT GSTREAMER_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to configure GStreamer")
    endif()

    # Compile
    execute_process(COMMAND "${MESON_EXECUTABLE}" compile -C "${GSTREAMER_BUILD_DIR}" RESULT_VARIABLE GSTREAMER_RESULT)
    if(NOT GSTREAMER_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to compile GStreamer")
    endif()

    # Install
    execute_process(COMMAND "${MESON_EXECUTABLE}" install -C "${GSTREAMER_BUILD_DIR}" RESULT_VARIABLE GSTREAMER_RESULT)
    if(NOT GSTREAMER_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to install GStreamer")
    endif()
endif()

# ─────────────────────────────────────
# pkg-config search path
if(WIN32)
    set(PATH_SEPARATOR ";")
else()
    set(PATH_SEPARATOR ":")
endif()
set(ENV{PKG_CONFIG_PATH}
    "${GSTREAMER_PKGCONFIG_DIR}${PATH_SEPARATOR}${GSTREAMER_PLUGINS_PKGCONFIG_DIR}${PATH_SEPARATOR}$ENV{PKG_CONFIG_PATH}"
)

# ─────────────────────────────────────
# Resolve compiler flags
execute_process(
    COMMAND "${PKG_CONFIG_EXECUTABLE}" --static --cflags gstreamer-full-1.0 glib-2.0 gobject-2.0 gio-2.0
    OUTPUT_VARIABLE GSTREAMER_CFLAGS
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE GSTREAMER_RESULT)

if(NOT GSTREAMER_RESULT EQUAL 0)
    message(FATAL_ERROR "Failed to resolve GStreamer headers")
endif()

separate_arguments(GSTREAMER_CFLAGS NATIVE_COMMAND "${GSTREAMER_CFLAGS}")

# ─────────────────────────────────────
# Resolve static linker flags
execute_process(
    COMMAND "${PKG_CONFIG_EXECUTABLE}" --static --libs gstreamer-full-1.0
    OUTPUT_VARIABLE GSTREAMER_LDFLAGS
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE GSTREAMER_RESULT)

if(NOT GSTREAMER_RESULT EQUAL 0)
    message(FATAL_ERROR "Failed to resolve GStreamer libraries")
endif()

separate_arguments(GSTREAMER_LDFLAGS NATIVE_COMMAND "${GSTREAMER_LDFLAGS}")

if(APPLE)
    # Keep each framework name with its linker flag so CMake passes them together.
    string(REGEX REPLACE "(^|;)-framework;([^;]+)" "\\1-Wl,-framework,\\2" GSTREAMER_LDFLAGS "${GSTREAMER_LDFLAGS}")
endif()

# ─────────────────────────────────────
# Resolve locally installed static archives
set(GSTREAMER_LINK_LIBRARIES)
foreach(FLAG IN LISTS GSTREAMER_LDFLAGS)
    if(FLAG MATCHES "^-l(.+)$")
        set(LIBRARY_NAME "${CMAKE_MATCH_1}")
        set(STATIC_LIBRARY
            "${GSTREAMER_INSTALL_DIR}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}${LIBRARY_NAME}${CMAKE_STATIC_LIBRARY_SUFFIX}")
        set(STATIC_PLUGIN
            "${GSTREAMER_INSTALL_DIR}/lib/gstreamer-1.0/${CMAKE_STATIC_LIBRARY_PREFIX}${LIBRARY_NAME}${CMAKE_STATIC_LIBRARY_SUFFIX}"
        )

        if(EXISTS "${STATIC_LIBRARY}")
            list(APPEND GSTREAMER_LINK_LIBRARIES "${STATIC_LIBRARY}")
        elseif(EXISTS "${STATIC_PLUGIN}")
            list(APPEND GSTREAMER_LINK_LIBRARIES "${STATIC_PLUGIN}")
        elseif(LIBRARY_NAME MATCHES "^gst")
            message(FATAL_ERROR "Missing static GStreamer library: ${LIBRARY_NAME}")
        else()
            list(APPEND GSTREAMER_LINK_LIBRARIES "${FLAG}")
        endif()
    else()
        list(APPEND GSTREAMER_LINK_LIBRARIES "${FLAG}")
    endif()
endforeach()

# ─────────────────────────────────────
# GStreamer interface target
add_library(xlab_gstreamer_static INTERFACE)
target_include_directories(xlab_gstreamer_static INTERFACE "${GSTREAMER_INSTALL_DIR}/include/gstreamer-1.0")
target_compile_options(xlab_gstreamer_static INTERFACE ${GSTREAMER_CFLAGS})
target_compile_definitions(xlab_gstreamer_static INTERFACE GST_STATIC_COMPILATION)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(xlab_gstreamer_static INTERFACE "-Wl,--undefined=gst_init_static_plugins")
    target_link_libraries(xlab_gstreamer_static INTERFACE "-Wl,--start-group" ${GSTREAMER_LINK_LIBRARIES}
                                                          "-Wl,--end-group")
else()
    target_link_libraries(xlab_gstreamer_static INTERFACE ${GSTREAMER_LINK_LIBRARIES})
endif()

# ─────────────────────────────────────
# Pd external
pd_add_external(x.gem.stream~ "${CMAKE_CURRENT_SOURCE_DIR}/x.gem.stream~.cpp" LINK_LIBRARIES xlab_gstreamer_static)
target_include_directories(x.gem.stream_tilde PRIVATE "${Gem_SOURCE_DIR}/src" "${GEM_GENERATED_INCLUDE_DIR}")
