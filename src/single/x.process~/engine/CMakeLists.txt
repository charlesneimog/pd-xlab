# The root includes the host Pd headers. Compile the private copy with its own headers.
set_property(DIRECTORY PROPERTY INCLUDE_DIRECTORIES "")

cpmaddpackage(
    NAME xprocess_libpd
    GITHUB_REPOSITORY libpd/libpd
    GIT_TAG ba0dc63262901d658af8bbda5e619a60fa975e78 # 0.16.1
    GIT_SUBMODULES pure-data
    EXCLUDE_FROM_ALL YES
    OPTIONS
    "LIBPD_STATIC ON"
    "LIBPD_SHARED OFF"
    "PD_MULTI ON"
    "PD_EXTRA OFF"
    "PD_UTILS OFF"
    "PD_LOCALE OFF"
    "PD_DEFINE_EXTERN extern")

include("${CMAKE_CURRENT_SOURCE_DIR}/PatchLibPd.cmake")
set_target_properties(libpd_static PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)

add_library(xprocess_engine SHARED xprocess_engine.c)
set_target_properties(
    xprocess_engine
    PROPERTIES C_VISIBILITY_PRESET hidden
               WINDOWS_EXPORT_ALL_SYMBOLS OFF
               LIBRARY_OUTPUT_DIRECTORY "$<1:${PD_OUTPUT_PATH}>"
               RUNTIME_OUTPUT_DIRECTORY "$<1:${PD_OUTPUT_PATH}>")
target_include_directories(xprocess_engine INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(xprocess_engine PRIVATE libpd_static ${CMAKE_DL_LIBS})

if(MSVC)
    target_include_directories(xprocess_engine PRIVATE "${PTHREADS_INCLUDE_DIR}")
    target_link_libraries(xprocess_engine PRIVATE "${PTHREADS_LIB}" ws2_32)
elseif(MINGW)
    target_link_libraries(xprocess_engine PRIVATE "-Wl,-Bstatic" winpthread "-Wl,-Bdynamic" ws2_32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(xprocess_engine PRIVATE Threads::Threads m)
endif()

set(engine_api
    xprocess_engine_init
    xprocess_engine_new
    xprocess_engine_open
    xprocess_engine_close
    xprocess_engine_free
    xprocess_engine_send
    xprocess_engine_process)

if(APPLE)
    set(exports "${CMAKE_CURRENT_BINARY_DIR}/xprocess_engine.exports")
    list(JOIN engine_api "\n_" symbols)
    file(CONFIGURE OUTPUT "${exports}" CONTENT "_${symbols}\n")
    # The engine uses the standard two-level namespace and requires every import at link time.
    target_link_options(xprocess_engine PRIVATE "LINKER:-exported_symbols_list,${exports}" "LINKER:-undefined,error")
    # The external and its engine are shipped in the same directory.
    set_target_properties(xprocess_engine PROPERTIES INSTALL_NAME_DIR "@rpath" BUILD_WITH_INSTALL_NAME_DIR ON)
elseif(WIN32)
    set(exports "${CMAKE_CURRENT_BINARY_DIR}/xprocess_engine.def")
    list(JOIN engine_api "\n    " symbols)
    file(CONFIGURE OUTPUT "${exports}" CONTENT "EXPORTS\n    ${symbols}\n")
    target_sources(xprocess_engine PRIVATE "${exports}")
    set_target_properties(xprocess_engine PROPERTIES PREFIX "")
else()
    set(exports "${CMAKE_CURRENT_BINARY_DIR}/xprocess_engine.map")
    list(JOIN engine_api ";\n        " symbols)
    file(CONFIGURE OUTPUT "${exports}" CONTENT "{\n    global:\n        ${symbols};\n    local: *;\n};\n")
    target_link_options(xprocess_engine PRIVATE "LINKER:--version-script,${exports}" "LINKER:-Bsymbolic" "LINKER:--no-undefined")
endif()
set_property(TARGET xprocess_engine APPEND PROPERTY LINK_DEPENDS "${exports}")

configure_file("${xprocess_libpd_SOURCE_DIR}/LICENSE.txt" libpd-LICENSE.txt COPYONLY)
