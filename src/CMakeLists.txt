pd_add_external(xlab xlab.cpp)
target_compile_definitions(
    xlab PRIVATE XLAB_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} XLAB_VERSION_MINOR=${PROJECT_VERSION_MINOR}
                 XLAB_VERSION_PATCH=${PROJECT_VERSION_PATCH})

add_subdirectory(arrays)
add_subdirectory(fft)
add_subdirectory(granulador)
add_subdirectory(instruments)
add_subdirectory(loris)
add_subdirectory(others)
add_subdirectory(reverb)
add_subdirectory(space)
add_subdirectory(statistics)
add_subdirectory(synth)
add_subdirectory(utilities)

add_subdirectory(single)
add_subdirectory(spat)
if(NOT APPLE)
    add_subdirectory(mutable "${CMAKE_BINARY_DIR}/mutable")
endif()
add_subdirectory(mir)

cpmaddpackage("gh:charlesneimog/p2p#main")
add_subdirectory(gem)

include("${xlab_SOURCE_DIR}/cmake/ExternalPackages.cmake")
if(NOT EMSCRIPTEN)
    add_subdirectory(lua)
    # Rebuild startup libraries when their package copies are missing.
    set_target_properties(xlab x.autofit lua py4pd PROPERTIES LIBRARY_OUTPUT_DIRECTORY "$<1:${PD_OUTPUT_PATH}>"
                                                              RUNTIME_OUTPUT_DIRECTORY "$<1:${PD_OUTPUT_PATH}>")
endif()

include("${xlab_SOURCE_DIR}/cmake/PackageXlab.cmake")
include("${xlab_SOURCE_DIR}/cmake/Format.cmake")
