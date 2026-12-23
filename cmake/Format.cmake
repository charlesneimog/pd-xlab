if(LINUX)
    find_program(CLANG_FORMAT clang-format)

    if(CLANG_FORMAT)
        file(GLOB_RECURSE FORMAT_FILES "${CMAKE_SOURCE_DIR}/src/*.c" "${CMAKE_SOURCE_DIR}/src/*.h"
             "${CMAKE_SOURCE_DIR}/src/*.cpp" "${CMAKE_SOURCE_DIR}/src/*.hpp")

        if(FORMAT_FILES)
            message(STATUS "Formatting source files with clang-format")
            execute_process(COMMAND "${CLANG_FORMAT}" -i -style=file ${FORMAT_FILES})
        endif()
    endif()
endif()
