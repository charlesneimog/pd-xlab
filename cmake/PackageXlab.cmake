file(GLOB_RECURSE PATCH_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.pd_lua"
     "${CMAKE_CURRENT_SOURCE_DIR}/*.lua" "${CMAKE_CURRENT_SOURCE_DIR}/*.pd")
file(GLOB BUNDLED_HELP_PATCHES CONFIGURE_DEPENDS "${xlab_SOURCE_DIR}/libraries/bhack/helps/*-help.pd"
     "${xlab_SOURCE_DIR}/libraries/upic/helps/*-help.pd")
set(BUNDLED_HELP_DATA "${xlab_SOURCE_DIR}/libraries/bhack/helps/bhack-help-score.musicxml"
                      "${xlab_SOURCE_DIR}/libraries/upic/helps/upic-help-score.svg")
set(AUDIO_FILES
    "${xlab_SOURCE_DIR}/resources/audios/bird.wav"
    "${xlab_SOURCE_DIR}/resources/audios/piano-phrase.wav"
    "${xlab_SOURCE_DIR}/resources/audios/viola.wav"
    "${xlab_SOURCE_DIR}/resources/audios/piano.wav"
    "${xlab_SOURCE_DIR}/resources/score.musicxml")

find_package(Python3 REQUIRED COMPONENTS Interpreter)

if(dddd_SOURCE_DIR STREQUAL DDDD_DOWNLOAD_DIR AND NOT FETCHCONTENT_FULLY_DISCONNECTED)
    set(DDDD_LUA "${dddd_SOURCE_DIR}/dddd.lua")
    add_custom_target(
        fetch_dddd
        COMMAND "${Python3_EXECUTABLE}" "${xlab_SOURCE_DIR}/resources/fetch_dddd.py" "${DDDD_LUA}"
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
    edit_files "${CMAKE_CURRENT_SOURCE_DIR}/docs/objects.json;${CMAKE_CURRENT_SOURCE_DIR}/docs/categories.json")
pd_add_datafile(edit_files "${CMAKE_CURRENT_SOURCE_DIR}/instruments/x.clarinet~.md")
pd_add_datafile(edit_files "${xlab_SOURCE_DIR}/README.deken.pd")
pd_add_datafile(edit_files "${xlab_SOURCE_DIR}/experiments")

foreach(OBJ dddd.new dddd.save)
    set(FILE "${CMAKE_CURRENT_BINARY_DIR}/${OBJ}.pd_lua")
    file(WRITE "${FILE}" "require(\"dddd\")\n")
    pd_add_datafile(xlab "${FILE}")
endforeach()

add_custom_command(
    TARGET edit_files
    POST_BUILD
    COMMAND "${Python3_EXECUTABLE}" "${xlab_SOURCE_DIR}/resources/edit_patches.py" "${PD_OUTPUT_PATH}"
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
if(TARGET x.process_tilde)
    add_dependencies(edit_files x.process_tilde)
endif()

add_dependencies(xlab edit_files x.autofit)
