# Spatial Audio Framework and the example DSP engines used by the Pd externals.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(SAF_BUILD_TESTS OFF)

foreach(target fftw3 fftw3f)
    target_include_directories(${target} INTERFACE "$<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/fftw-3.3.10/api>")
endforeach()

if(APPLE)
    set(SAF_PERFORMANCE_LIB SAF_USE_APPLE_ACCELERATE_LP64)
else()
    set(SAF_PERFORMANCE_LIB SAF_USE_OPEN_BLAS_AND_LAPACKE)
    cpmaddpackage(
        NAME
        OpenBLAS
        VERSION
        0.3.29
        URL
        https://github.com/OpenMathLib/OpenBLAS/releases/download/v0.3.29/OpenBLAS-0.3.29.zip
        URL_HASH
        SHA256=80c09ba570592176212a519434787c6e39b390c36502b2aa0d1975484a12a42e
        DOWNLOAD_ONLY
        YES)

    set(LAPACKE_HEADER_PATH "${CMAKE_CURRENT_BINARY_DIR}" "${OpenBLAS_SOURCE_DIR}/lapack-netlib/LAPACKE/include")
    configure_file("${OpenBLAS_SOURCE_DIR}/lapack-netlib/LAPACKE/include/lapacke_mangling_with_flags.h.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/lapacke_mangling.h" COPYONLY)

    if(EMSCRIPTEN)
        set(OPENBLAS_HEADER_PATH "${CMAKE_CURRENT_BINARY_DIR}" "${OpenBLAS_SOURCE_DIR}/lapack-netlib/CBLAS/include")
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/cblas_mangling.h" "")
        set(OPENBLAS_LIBRARY "${CMAKE_CURRENT_BINARY_DIR}/libopenblas.a")
        set(LAPACKE_LIBRARY "${CMAKE_CURRENT_BINARY_DIR}/libopenblas.a")

        file(
            DOWNLOAD
            "https://raw.githubusercontent.com/charlesneimog/pd4web/5f0c862d0555d712bd4ff1ef6b446219abc9a9f2/Resources/Wasm/libopenblas.a"
            "${OPENBLAS_LIBRARY}"
            EXPECTED_HASH SHA256=68b541cc61ab811b72b1892d25f1c30564f07db8d0874d34b3cbd3dfd4d727af
            TLS_VERIFY ON)
    else()
        set(BUILD_STATIC_LIBS ON)
        set(BUILD_TESTING OFF)
        set(C_LAPACK ON)
        set(NOFORTRAN ON)
        set(USE_OPENMP OFF)
        set(USE_THREAD OFF)
        set(USE_LOCKING ON)

        if(NOT DEFINED TARGET AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
            set(TARGET CORE2)
        endif()

        # Workaround for OpenBLAS 0.3.29 with NOFORTRAN.
        set(_openblas_cmake "${OpenBLAS_SOURCE_DIR}/CMakeLists.txt")
        file(READ "${_openblas_cmake}" _openblas_content)
        string(REPLACE "add_subdirectory(ctest)" "# add_subdirectory(ctest)" _openblas_content "${_openblas_content}")
        file(WRITE "${_openblas_cmake}" "${_openblas_content}")

        add_subdirectory("${OpenBLAS_SOURCE_DIR}" "${OpenBLAS_BINARY_DIR}" EXCLUDE_FROM_ALL)
        if(TARGET LAPACK_OVERRIDES)
            set_target_properties(
                LAPACK_OVERRIDES
                PROPERTIES C_STANDARD 17
                           C_STANDARD_REQUIRED ON
                           C_EXTENSIONS ON)
        endif()

        set(OPENBLAS_HEADER_PATH "${CMAKE_BINARY_DIR}/generated" "${CMAKE_BINARY_DIR}")
        set(OPENBLAS_LIBRARY openblas)
        set(LAPACKE_LIBRARY openblas)

        function(disable_warnings directory)
            get_property(
                targets
                DIRECTORY "${directory}"
                PROPERTY BUILDSYSTEM_TARGETS)

            foreach(target IN LISTS targets)
                get_target_property(type ${target} TYPE)

                if(NOT type MATCHES "INTERFACE_LIBRARY|UTILITY")
                    if(MSVC)
                        target_compile_options(${target} PRIVATE /w)
                    else()
                        target_compile_options(${target} PRIVATE -w)
                    endif()
                endif()
            endforeach()

            get_property(
                subdirs
                DIRECTORY "${directory}"
                PROPERTY SUBDIRECTORIES)

            foreach(subdir IN LISTS subdirs)
                disable_warnings("${subdir}")
            endforeach()
        endfunction()

        disable_warnings("${OpenBLAS_SOURCE_DIR}")

    endif()
endif()

set(saf_example_list
    ambi_enc
    ambi_dec
    panner
    ambi_roomsim
    ambi_bin
    pitch_shifter
    multiconv
    binauraliser
    sldoa)
cpmaddpackage(
    NAME
    Spatial_Audio_Framework
    GITHUB_REPOSITORY
    leomccormack/Spatial_Audio_Framework
    GIT_TAG
    177d33aa380e16dc3d92f66fe165609598e35062
    OPTIONS
    "SAF_BUILD_TESTS OFF"
    "SAF_BUILD_EXAMPLES ON")

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(saf PRIVATE -Wno-calloc-transposed-args -Wno-maybe-uninitialized)
endif()

find_package(Threads REQUIRED)

pd_add_external(
    x.spat.encoder~
    "x.spat.encoder~.c"
    TARGET
    x.spat.encoder_tilde
    LINK_LIBRARIES
    saf_example_ambi_enc
    saf)
pd_add_external(
    x.spat.decoder~
    "x.spat.decoder~.c"
    TARGET
    x.spat.decoder_tilde
    LINK_LIBRARIES
    saf_example_ambi_dec
    saf
    Threads::Threads)
pd_add_external(
    x.spat.panner~
    "x.spat.panner~.c"
    TARGET
    x.spat.panner_tilde
    LINK_LIBRARIES
    saf_example_panner
    saf
    Threads::Threads)
pd_add_external(
    x.spat.roomsim~
    "x.spat.roomsim~.c"
    TARGET
    x.spat.roomsim_tilde
    LINK_LIBRARIES
    saf_example_ambi_roomsim
    saf)
pd_add_external(
    x.spat.binaural~
    "x.spat.binaural~.c"
    TARGET
    x.spat.binaural_tilde
    LINK_LIBRARIES
    saf_example_ambi_bin
    saf
    Threads::Threads)
pd_add_external(
    x.spat.pitchshifter~
    "x.spat.pitchshifter~.c"
    TARGET
    x.spat.pitchshifter_tilde
    LINK_LIBRARIES
    saf_example_pitch_shifter
    saf)
pd_add_external(
    x.spat.multiconvolve~
    "x.spat.multiconvolve~.c"
    TARGET
    x.spat.multiconvolve_tilde
    LINK_LIBRARIES
    saf_example_multiconv
    saf)
pd_add_external(
    x.spat.binauraliser~
    "x.spat.binauraliser~.c"
    TARGET
    x.spat.binauraliser_tilde
    LINK_LIBRARIES
    saf_example_binauraliser
    saf
    Threads::Threads)
pd_add_external(
    x.spat.sldoa~
    "x.spat.sldoa~.c"
    TARGET
    x.spat.sldoa_tilde
    LINK_LIBRARIES
    saf_example_sldoa
    saf)

add_custom_target(xlab_spat)
foreach(
    name
    encoder
    decoder
    panner
    roomsim
    binaural
    pitchshifter
    multiconvolve
    binauraliser
    sldoa)
    add_dependencies(xlab_spat x.spat.${name}_tilde)
endforeach()

set(spat_datafiles "${CMAKE_CURRENT_BINARY_DIR}/Spatial_Audio_Framework-LICENSE.md")
configure_file("${Spatial_Audio_Framework_SOURCE_DIR}/LICENSE.md"
               "${CMAKE_CURRENT_BINARY_DIR}/Spatial_Audio_Framework-LICENSE.md" COPYONLY)
if(NOT APPLE)
    configure_file("${OpenBLAS_SOURCE_DIR}/LICENSE" "${CMAKE_CURRENT_BINARY_DIR}/OpenBLAS-LICENSE.txt" COPYONLY)
    list(APPEND spat_datafiles "${CMAKE_CURRENT_BINARY_DIR}/OpenBLAS-LICENSE.txt")
endif()

set(XLAB_SPAT_DATAFILES
    "${spat_datafiles}"
    PARENT_SCOPE)
