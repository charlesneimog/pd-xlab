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

add_subdirectory(src)
