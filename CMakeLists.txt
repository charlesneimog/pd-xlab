cmake_minimum_required(VERSION 3.15)
project(
    xlab
    LANGUAGES CXX C
    VERSION 0.3.0)

# ──────────────────────────────────────
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(PD_BUILD_STATIC_OBJECTS OFF)
set(POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_COLOR_DIAGNOSTICS ON)
set(CMAKE_COLOR_MAKEFILE ON)

option(IAMCHARLES "Use local checkouts for packages that are not stored in pd-xlab" OFF)

if(PD_OUTPUT_PATH)
    get_filename_component(PD_OUTPUT_PATH "${PD_OUTPUT_PATH}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
else()
    set(PD_OUTPUT_PATH "${CMAKE_BINARY_DIR}/xlab")
endif()

# ╭──────────────────────────────────────╮
# │                FLAGS                 │
# ╰──────────────────────────────────────╯
if(LINUX OR MINGW)
    add_link_options(-static-libgcc -static-libstdc++)
endif()

# ╭──────────────────────────────────────╮
# │               pd.cmake               │
# ╰──────────────────────────────────────╯
set(PDCMAKE_FILE ${CMAKE_BINARY_DIR}/pd.cmake)
set(PDCMAKE_VERSION "v0.2.19")
if(NOT EXISTS ${PDCMAKE_FILE})
    message(STATUS "Downloading pd.cmake")
    file(DOWNLOAD https://raw.githubusercontent.com/pure-data/pd.cmake/refs/heads/main/pd.cmake ${PDCMAKE_FILE}
         STATUS DOWNLOAD_STATUS)

endif()
include(${PDCMAKE_FILE})
include_directories("${PD_SOURCES_PATH}")

pd_add_external(xlab "${CMAKE_CURRENT_SOURCE_DIR}/src/xlab.cpp")
target_compile_definitions(
    xlab PRIVATE XLAB_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} XLAB_VERSION_MINOR=${PROJECT_VERSION_MINOR}
                 XLAB_VERSION_PATCH=${PROJECT_VERSION_PATCH})

# ╭──────────────────────────────────────╮
# │                 CPM                  │
# ╰──────────────────────────────────────╯
set(CPM_FILE ${CMAKE_BINARY_DIR}/CPM.cmake)
set(CPM_VERSION "0.42.1")
if(NOT EXISTS "${CPM_FILE}")
    file(DOWNLOAD "https://github.com/cpm-cmake/CPM.cmake/releases/download/v${CPM_VERSION}/CPM.cmake" ${CPM_FILE})
endif()
include(${CPM_FILE})

# ╭──────────────────────────────────────╮
# │                FFTW3                 │
# ╰──────────────────────────────────────╯
set(BUILD_SHARED_LIBS
    OFF
    CACHE BOOL "" FORCE)
set(BUILD_TESTS
    OFF
    CACHE BOOL "" FORCE)
set(ENABLE_FLOAT
    OFF
    CACHE BOOL "Build single-precision (fftw3f)" FORCE)
set(ENABLE_LONG_DOUBLE
    OFF
    CACHE BOOL "" FORCE)
set(ENABLE_QUAD_PRECISION
    OFF
    CACHE BOOL "" FORCE)
set(DISABLE_FORTRAN
    ON
    CACHE BOOL "" FORCE)

set(FFTW3_FILE ${CMAKE_BINARY_DIR}/fftw-3.3.10.tar.gz)
if(NOT EXISTS "${FFTW3_FILE}")
    message(STATUS "Downloading FFTW3")
    file(DOWNLOAD "https://www.fftw.org/fftw-3.3.10.tar.gz" "${FFTW3_FILE}" STATUS DOWNLOAD_STATUS)
    list(GET DOWNLOAD_STATUS 0 STATUS_CODE)
    if(NOT STATUS_CODE EQUAL 0)
        message(FATAL_ERROR "FFTW3 download failed: ${DOWNLOAD_STATUS}")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${FFTW3_FILE}" DESTINATION "${CMAKE_BINARY_DIR}")
endif()

add_subdirectory(${CMAKE_BINARY_DIR}/fftw-3.3.10 ${CMAKE_BINARY_DIR}/fftw-3.3.10-build EXCLUDE_FROM_ALL)
set(ENABLE_FLOAT ON)
add_subdirectory(${CMAKE_BINARY_DIR}/fftw-3.3.10 ${CMAKE_BINARY_DIR}/fftw-3.3.10-float-build EXCLUDE_FROM_ALL)
unset(ENABLE_FLOAT)
get_property(
    all_targets
    DIRECTORY ${CMAKE_BINARY_DIR}/fftw-3.3.10
    PROPERTY BUILDSYSTEM_TARGETS)

set_target_properties(fftw3 fftw3f PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR} POSITION_INDEPENDENT_CODE ON)

# Publish only fftw3.h so FFTW's private api.h cannot shadow Opus's API.h.
set(FFTW3_PUBLIC_INCLUDE_DIR "${CMAKE_BINARY_DIR}/fftw-3.3.10-include")
configure_file("${CMAKE_BINARY_DIR}/fftw-3.3.10/api/fftw3.h" "${FFTW3_PUBLIC_INCLUDE_DIR}/fftw3.h" COPYONLY)
foreach(target fftw3 fftw3f)
    target_include_directories(${target} INTERFACE "$<BUILD_INTERFACE:${FFTW3_PUBLIC_INCLUDE_DIR}>")
endforeach()

# ╭──────────────────────────────────────╮
# │                Files                 │
# ╰──────────────────────────────────────╯
set(SF_URL "https://freepats.zenvoid.org/Piano/YDP-GrandPiano/YDP-GrandPiano-SF2-20160804.tar.bz2")
set(SF_ARCHIVE "${CMAKE_BINARY_DIR}/YDP-GrandPiano.tar.bz2")
set(SF_DIR "${CMAKE_BINARY_DIR}/soundfonts")
set(SF_EXTRACT_DIR "${CMAKE_BINARY_DIR}/soundfont-extract")

if(NOT EXISTS "${SF_ARCHIVE}")
    file(
        DOWNLOAD "${SF_URL}" "${SF_ARCHIVE}"
        STATUS SF_STATUS
        TLS_VERIFY ON)
    list(GET SF_STATUS 0 SF_CODE)
    if(NOT SF_CODE EQUAL 0)
        message(FATAL_ERROR "Failed to download SoundFont: ${SF_STATUS}")
    endif()
endif()

file(MAKE_DIRECTORY "${SF_EXTRACT_DIR}" "${SF_DIR}")
file(ARCHIVE_EXTRACT INPUT "${SF_ARCHIVE}" DESTINATION "${SF_EXTRACT_DIR}")
file(GLOB_RECURSE SF_FILES "${SF_EXTRACT_DIR}/*.sf2")
if(NOT SF_FILES)
    message(FATAL_ERROR "No SF2 file found in archive")
endif()

list(GET SF_FILES 0 SF_FILE)
file(COPY_FILE "${SF_FILE}" "${SF_DIR}/piano.sf2")
pd_add_datafile(xlab "${SF_DIR}/piano.sf2")

# ╭──────────────────────────────────────╮
# │               Objects                │
# ╰──────────────────────────────────────╯
pd_add_external(x.entropy "${CMAKE_CURRENT_SOURCE_DIR}/src/statistics/x.entropy.cpp")
pd_add_external(x.euclidean "${CMAKE_CURRENT_SOURCE_DIR}/src/statistics/x.euclidean.cpp")
pd_add_external(x.kalman "${CMAKE_CURRENT_SOURCE_DIR}/src/statistics/x.kalman.cpp")
pd_add_external(x.divergence.kl "${CMAKE_CURRENT_SOURCE_DIR}/src/statistics/x.divergence.kl.cpp")
pd_add_external(x.convolve~ "${CMAKE_CURRENT_SOURCE_DIR}/src/fft/x.convolve~.cpp" LINK_LIBRARIES fftw3)

# array
pd_add_external(x.array.rotate "${CMAKE_CURRENT_SOURCE_DIR}/src/arrays/x.array.rotate.cpp")
pd_add_external(x.array.sum "${CMAKE_CURRENT_SOURCE_DIR}/src/arrays/x.array.sum.cpp")
pd_add_external(x.lufs~ "${CMAKE_CURRENT_SOURCE_DIR}/src/utilities/x.lufs~.c")
pd_add_external(x.ms2samp "${CMAKE_CURRENT_SOURCE_DIR}/src/utilities/x.ms2samp.c")
pd_add_external(x.samp2ms "${CMAKE_CURRENT_SOURCE_DIR}/src/utilities/x.samp2ms.c")

# manipulations
pd_add_external(x.record.infinite~ "${CMAKE_CURRENT_SOURCE_DIR}/src/utilities/x.record.infinite~.cpp")
pd_add_external(x.rev.fdn~ "${CMAKE_CURRENT_SOURCE_DIR}/src/reverb/x.rev.fdn~.cpp")
set_target_properties(
    x.rev.fdn_tilde
    PROPERTIES CXX_STANDARD 17
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)

# instruments
pd_add_external(x.bessel-drum~ "${CMAKE_CURRENT_SOURCE_DIR}/src/instruments/x.bessel-drum~.cpp")
set_target_properties(
    x.bessel-drum_tilde
    PROPERTIES CXX_STANDARD 17
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)
if(EMSCRIPTEN)
    target_compile_options(x.bessel-drum_tilde PRIVATE "-sUSE_BOOST_HEADERS=1")
    target_link_options(x.bessel-drum_tilde PRIVATE "-sUSE_BOOST_HEADERS=1")
else()
    find_package(Boost CONFIG REQUIRED)
    target_link_libraries(x.bessel-drum_tilde PRIVATE Boost::headers)
endif()

pd_add_external(x.clarinet~ "${CMAKE_CURRENT_SOURCE_DIR}/src/instruments/x.clarinet~.cpp" LINK_LIBRARIES stk)
target_include_directories(x.clarinet_tilde PRIVATE "${stk_SOURCE_DIR}/include")

pd_add_external(x.glass~ "${CMAKE_CURRENT_SOURCE_DIR}/src/instruments/x.glass~.c")

# Memoria da Chuva
pd_add_external(x.rain~ "${CMAKE_CURRENT_SOURCE_DIR}/src/others/x.rain~.cpp")
pd_add_external(x.perlin-noise "${CMAKE_CURRENT_SOURCE_DIR}/src/others/x.perlin-noise.cpp")

set_target_properties(x.perlin-noise PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)

# ╭──────────────────────────────────────╮
# │                 stk                  │
# ╰──────────────────────────────────────╯
set(BUILD_SHARED
    OFF
    CACHE BOOL "" FORCE)
set(BUILD_STATIC
    ON
    CACHE BOOL "" FORCE)
set(COMPILE_PROJECTS
    OFF
    CACHE BOOL "" FORCE)
set(REALTIME
    OFF
    CACHE BOOL "" FORCE)
set(INSTALL_HEADERS
    OFF
    CACHE BOOL "" FORCE)

cpmaddpackage("gh:thestk/stk#master")

if(TARGET stk)
    set_target_properties(stk PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_compile_definitions(stk PRIVATE __OS_LINUX__)
    elseif(APPLE)
        target_compile_definitions(stk PRIVATE __OS_MACOSX__)
    elseif(WIN32)
        target_compile_definitions(stk PRIVATE __OS_WINDOWS__)
    endif()
endif()

# ╭──────────────────────────────────────╮
# │                Utils                 │
# ╰──────────────────────────────────────╯
pd_add_external(x.array.dynamic "${CMAKE_CURRENT_SOURCE_DIR}/src/utilities/x.array.dynamic.cpp")

# ╭──────────────────────────────────────╮
# │                Reverb                │
# ╰──────────────────────────────────────╯
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/CloudSeedCore.cmake")
pd_add_external(x.rev.cloudseed~ "${CMAKE_CURRENT_SOURCE_DIR}/src/reverb/x.rev.cloudseed~.cpp" TARGET
                x.rev.cloudseed_tilde LINK_LIBRARIES cloudseedcore)
set_target_properties(
    x.rev.cloudseed_tilde
    PROPERTIES CXX_STANDARD 14
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)
pd_add_datafile(x.rev.cloudseed_tilde "${CLOUDSEED_LICENSE_FILE}")

cpmaddpackage("gh:PelleJuul/zita-rev1#master")
add_library(zitarev1 STATIC "${zita-rev1_SOURCE_DIR}/source/pareq.cpp;${zita-rev1_SOURCE_DIR}/source/reverb.cpp")
set_target_properties(zitarev1 PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(zitarev1 PUBLIC "${zita-rev1_SOURCE_DIR}/source")
pd_add_external(x.rev.zita~ "${CMAKE_CURRENT_SOURCE_DIR}/src/reverb/x.rev.zita~.cpp" LINK_LIBRARIES zitarev1)
pd_add_external(x.rev.supermassive~ "${CMAKE_CURRENT_SOURCE_DIR}/src/reverb/x.rev.supermassive~.c")

set(PYTHON OFF)
cpmaddpackage("gh:charlesneimog/loris#master")
set_target_properties(
    loris
    PROPERTIES POSITION_INDEPENDENT_CODE ON
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)
set_target_properties(
    loris
    PROPERTIES CXX_STANDARD 98
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)

pd_add_external(x.pitchshift.formant~ "${CMAKE_CURRENT_SOURCE_DIR}/src/fft/x.pitchshift.formant~.c")

# freeze
pd_add_external(x.pvoc.freeze~ "${CMAKE_CURRENT_SOURCE_DIR}/src/fft/x.pvoc.freeze~.c" LINK_LIBRARIES fftw3f)
pd_add_external(x.vb.freeze~ "${CMAKE_CURRENT_SOURCE_DIR}/src/fft/x.vb.freeze~.c" LINK_LIBRARIES fftw3f)
pd_add_external(x.depth~ "${CMAKE_CURRENT_SOURCE_DIR}/src/space/x.depth~.c")
pd_add_external(x.grain~ "${CMAKE_CURRENT_SOURCE_DIR}/src/granulador/x.grain~.c")
pd_add_external(x.click~ "${CMAKE_CURRENT_SOURCE_DIR}/src/utilities/x.click~.cpp")
pd_add_external(x.autofit "${CMAKE_CURRENT_SOURCE_DIR}/src/utilities/x.autofit.c")
pd_add_external(x.curve~ "${CMAKE_CURRENT_SOURCE_DIR}/src/utilities/x.curve~.cpp")
pd_add_external(x.denoise~ "${CMAKE_CURRENT_SOURCE_DIR}/src/utilities/x.denoise~.cpp")

set_target_properties(
    x.curve_tilde
    PROPERTIES CXX_STANDARD 17
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)

set(NW_GVERB_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/reverb/x.rev.gverb~.cpp"
                     "${CMAKE_CURRENT_SOURCE_DIR}/src/reverb/reverb_bb.cpp")
pd_add_external(x.rev.gverb~ "${NW_GVERB_SOURCES}" TARGET x.rev.gverb_tilde)

# Synth
cpmaddpackage("gh:schellingb/TinySoundFont#main")
pd_add_external(x.soundfont~ "${CMAKE_CURRENT_SOURCE_DIR}/src/synth/x.soundfont~.cpp")
target_include_directories(x.soundfont_tilde PRIVATE ${TinySoundFont_SOURCE_DIR}/)
target_compile_features(x.soundfont_tilde PRIVATE cxx_std_17)

# Single objects maintained as part of xlab.
if(NOT EMSCRIPTEN)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/src/single/x.ambisonics~" "${CMAKE_BINARY_DIR}/single/ambi")
endif()
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/src/single/x.pitchshift.stretch~" "${CMAKE_BINARY_DIR}/single/pv")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/src/single/x.play.file~" "${CMAKE_BINARY_DIR}/single/mar")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/src/single/x.rev.dragonfly~" "${CMAKE_BINARY_DIR}/single/dragonfly")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/src/single/x.unmask~" "${CMAKE_BINARY_DIR}/single/unmask")

if(LINUX)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/src/single/x.muse-sampler~" "${CMAKE_BINARY_DIR}/single/muse")
endif()

# Collections maintained as part of xlab.
add_subdirectory(src/spat)

if(NOT APPLE)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/src/mutable" "${CMAKE_BINARY_DIR}/mutable")

endif()

if(NOT TARGET x.onset_tilde)
    pd_add_external(x.onset~
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/mir/onsetsds.c;${CMAKE_CURRENT_SOURCE_DIR}/src/mir/x.onset~.c")
endif()
pd_add_external(x.yin~ "${CMAKE_CURRENT_SOURCE_DIR}/src/mir/x.yin~.c")
pd_add_external(x.message-delay "${CMAKE_CURRENT_SOURCE_DIR}/src/utilities/x.message-delay.c")

# ╭──────────────────────────────────────╮
# │                 P2P                  │
# ╰──────────────────────────────────────╯
cpmaddpackage("gh:charlesneimog/p2p#main")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/src/gem")

# ╭──────────────────────────────────────╮
# │                Reverb                │
# ╰──────────────────────────────────────╯
cpmaddpackage("gh:PelleJuul/zita-rev1#master")

# ╭──────────────────────────────────────╮
# │             DDDD Package             │
# ╰──────────────────────────────────────╯
include(FetchContent)
# Share the generated Lua module with bhack's package target.
set(DDDD_DOWNLOAD_DIR "${CMAKE_CURRENT_BINARY_DIR}/dddd")
file(MAKE_DIRECTORY "${DDDD_DOWNLOAD_DIR}")
FetchContent_Declare(
    dddd
    SOURCE_DIR "${DDDD_DOWNLOAD_DIR}"
    DOWNLOAD_COMMAND "")
FetchContent_MakeAvailable(dddd)

# ╭──────────────────────────────────────╮
# │         Externals Libraries          │
# ╰──────────────────────────────────────╯

if(IAMCHARLES)
    add_subdirectory(../pd-orchidea ${CMAKE_BINARY_DIR}/pd-orchidea)
    add_subdirectory(../pd-upic ${CMAKE_BINARY_DIR}/pd-upic)
    add_subdirectory(../pd-bhack ${CMAKE_BINARY_DIR}/pd-bhack)

    if(NOT EMSCRIPTEN)
        add_subdirectory(../py4pd ${CMAKE_BINARY_DIR}/py4pd)
        set(pdlua_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../pd-lua")
    endif()

else()
    # Temporary package fallbacks until these sources are moved into pd-xlab. The shorthand excludes subproject install
    # rules from cmake --install.
    cpmaddpackage(NAME pd-orchidea GITHUB_REPOSITORY charlesneimog/pd-orchidea GIT_TAG main)
    cpmaddpackage(NAME pd-upic GITHUB_REPOSITORY charlesneimog/pd-upic GIT_TAG main)
    cpmaddpackage(NAME pd-bhack GITHUB_REPOSITORY EL-LOCUS-SOLUS/pd-bhack GIT_TAG main)

    # Packages intentionally kept outside pd-xlab.
    if(NOT EMSCRIPTEN)
        cpmaddpackage(NAME py4pd GITHUB_REPOSITORY charlesneimog/py4pd GIT_TAG master)
        cpmaddpackage(
            NAME
            pdlua
            GITHUB_REPOSITORY
            EL-LOCUS-SOLUS/pd-lua
            GIT_TAG
            main
            DOWNLOAD_ONLY
            YES)

        # loris
        pd_add_external(x.loris.analyzer "${CMAKE_CURRENT_SOURCE_DIR}/src/loris/x.loris.analyzer.cpp" LINK_LIBRARIES
                        loris)
        pd_add_external(x.loris.dilate "${CMAKE_CURRENT_SOURCE_DIR}/src/loris/x.loris.dilate.cpp" LINK_LIBRARIES loris)
        pd_add_external(x.loris.morph "${CMAKE_CURRENT_SOURCE_DIR}/src/loris/x.loris.morph.cpp" LINK_LIBRARIES loris)
        pd_add_external(x.loris.synth~ "${CMAKE_CURRENT_SOURCE_DIR}/src/loris/x.loris.synth~.cpp" LINK_LIBRARIES loris)

        pd_add_external(x.loris.freeze~ "${CMAKE_CURRENT_SOURCE_DIR}/src/loris/x.loris.freeze~.cpp" LINK_LIBRARIES
                        loris)
        set_target_properties(
            x.loris.freeze_tilde
            PROPERTIES CXX_STANDARD 14
                       CXX_STANDARD_REQUIRED ON
                       CXX_EXTENSIONS OFF)
    endif()
endif()

if(NOT EMSCRIPTEN)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildPdLua.cmake")

    # Make Pd's startup libraries build outputs so a missing package copy triggers a rebuild, even when an older binary
    # exists elsewhere in build/.
    set_target_properties(xlab x.autofit lua py4pd PROPERTIES LIBRARY_OUTPUT_DIRECTORY "$<1:${PD_OUTPUT_PATH}>"
                                                              RUNTIME_OUTPUT_DIRECTORY "$<1:${PD_OUTPUT_PATH}>")
endif()

# ╭──────────────────────────────────────╮
# │ Lua, Python Objects + Audio and Data │
# ╰──────────────────────────────────────╯
file(GLOB_RECURSE PATCH_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.pd_lua"
     "${CMAKE_CURRENT_SOURCE_DIR}/src/*.lua" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.pd")
file(GLOB BUNDLED_HELP_PATCHES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/libraries/bhack/helps/*-help.pd"
     "${CMAKE_CURRENT_SOURCE_DIR}/libraries/upic/helps/*-help.pd")
set(BUNDLED_HELP_DATA "${CMAKE_CURRENT_SOURCE_DIR}/libraries/bhack/helps/bhack-help-score.musicxml"
                      "${CMAKE_CURRENT_SOURCE_DIR}/libraries/upic/helps/upic-help-score.svg")
set(AUDIO_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/audios/bird.wav"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/audios/piano-phrase.wav"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/audios/viola.wav"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/audios/piano.wav"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/score.musicxml")

# ╭──────────────────────────────────────╮
# │             xlab library             │
# ╰──────────────────────────────────────╯
find_package(Python3 REQUIRED COMPONENTS Interpreter)

if(dddd_SOURCE_DIR STREQUAL DDDD_DOWNLOAD_DIR AND NOT FETCHCONTENT_FULLY_DISCONNECTED)
    set(DDDD_LUA "${dddd_SOURCE_DIR}/dddd.lua")
    add_custom_target(
        fetch_dddd
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/resources/fetch_dddd.py" "${DDDD_LUA}"
        BYPRODUCTS "${DDDD_LUA}"
        COMMENT "Refreshing dddd.lua from pd-dddd main"
        VERBATIM)
    add_dependencies(bhack fetch_dddd)
endif()

add_custom_target(
    edit_files
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PD_OUTPUT_PATH}"
    COMMENT "Preparing xlab package files")

pd_add_datafile(edit_files "${PATCH_FILES};${AUDIO_FILES}")
pd_add_datafile(edit_files "${XLAB_SPAT_DATAFILES}")
pd_add_datafile(edit_files "${BUNDLED_HELP_PATCHES};${BUNDLED_HELP_DATA}")
pd_add_datafile(
    edit_files "${CMAKE_CURRENT_SOURCE_DIR}/src/docs/objects.json;${CMAKE_CURRENT_SOURCE_DIR}/src/docs/categories.json")
pd_add_datafile(edit_files "${CMAKE_CURRENT_SOURCE_DIR}/README.deken.pd")
pd_add_datafile(edit_files "${CMAKE_CURRENT_SOURCE_DIR}/experiments")

foreach(OBJ dddd.new dddd.save)
    set(FILE "${CMAKE_CURRENT_BINARY_DIR}/${OBJ}.pd_lua")
    file(WRITE "${FILE}" "require(\"dddd\")\n")
    pd_add_datafile(xlab "${FILE}")
endforeach()

add_custom_command(
    TARGET edit_files
    POST_BUILD
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/resources/edit_patches.py" "${PD_OUTPUT_PATH}"
    VERBATIM)

add_dependencies(
    edit_files # target
    # lua
    upic
    orchidea
    bhack
    xlab_spat
    # single
    x.pitchshift.stretch_tilde
    x.play.file_tilde
    x.rev.dragonfly_tilde
    x.bessel-drum_tilde
    x.soundfont_tilde
    # p2p
    p2p_pd_config
    p2p_pd_s_audio
    p2p_pd_r_audio
    p2p_pd_r_video)

if(NOT EMSCRIPTEN)
    add_dependencies(edit_files x.ambisonics_tilde py4pd lua)
endif()

add_dependencies(xlab edit_files x.autofit)
