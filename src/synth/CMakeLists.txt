cpmaddpackage("gh:schellingb/TinySoundFont#main")
pd_add_external(x.soundfont~ x.soundfont~.cpp)
target_include_directories(x.soundfont_tilde PRIVATE "${TinySoundFont_SOURCE_DIR}")
target_compile_features(x.soundfont_tilde PRIVATE cxx_std_17)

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
pd_add_datafile(x.soundfont_tilde "${SF_DIR}/piano.sf2")
