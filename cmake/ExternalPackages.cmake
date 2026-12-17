include(FetchContent)
# Share the generated Lua module with bhack's package target.
set(DDDD_DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/dddd")
file(MAKE_DIRECTORY "${DDDD_DOWNLOAD_DIR}")
FetchContent_Declare(
    dddd
    SOURCE_DIR "${DDDD_DOWNLOAD_DIR}"
    DOWNLOAD_COMMAND "")
FetchContent_MakeAvailable(dddd)

if(IAMCHARLES)
    add_subdirectory("${xlab_SOURCE_DIR}/../pd-orchidea" "${CMAKE_BINARY_DIR}/pd-orchidea")
    add_subdirectory("${xlab_SOURCE_DIR}/../pd-upic" "${CMAKE_BINARY_DIR}/pd-upic")
    add_subdirectory("${xlab_SOURCE_DIR}/../pd-bhack" "${CMAKE_BINARY_DIR}/pd-bhack")
    if(NOT EMSCRIPTEN)
        add_subdirectory("${xlab_SOURCE_DIR}/../py4pd" "${CMAKE_BINARY_DIR}/py4pd")
    endif()
else()
    cpmaddpackage(NAME pd-orchidea GITHUB_REPOSITORY charlesneimog/pd-orchidea GIT_TAG main)
    cpmaddpackage(NAME pd-upic GITHUB_REPOSITORY charlesneimog/pd-upic GIT_TAG main)
    cpmaddpackage(NAME pd-bhack GITHUB_REPOSITORY EL-LOCUS-SOLUS/pd-bhack GIT_TAG main)
    if(NOT EMSCRIPTEN)
        cpmaddpackage(NAME py4pd GITHUB_REPOSITORY charlesneimog/py4pd GIT_TAG master)
    endif()
endif()
