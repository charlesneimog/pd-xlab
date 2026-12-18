if(NOT EMSCRIPTEN)
    add_subdirectory(x.ambisonics~ "${CMAKE_BINARY_DIR}/single/ambi")
endif()

add_subdirectory(x.pitchshift.stretch~ "${CMAKE_BINARY_DIR}/single/pv")
add_subdirectory(x.play.file~ "${CMAKE_BINARY_DIR}/single/mar")
add_subdirectory(x.rev.dragonfly~ "${CMAKE_BINARY_DIR}/single/dragonfly")
add_subdirectory(x.unmask~ "${CMAKE_BINARY_DIR}/single/unmask")

if(LINUX)
    add_subdirectory(x.muse-sampler~ "${CMAKE_BINARY_DIR}/single/muse")
endif()
