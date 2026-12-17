pd_add_external(x.bessel-drum~ x.bessel-drum~.cpp)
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

set(BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC ON CACHE BOOL "" FORCE)
set(COMPILE_PROJECTS OFF CACHE BOOL "" FORCE)
set(REALTIME OFF CACHE BOOL "" FORCE)
set(INSTALL_HEADERS OFF CACHE BOOL "" FORCE)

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

pd_add_external(x.clarinet~ x.clarinet~.cpp LINK_LIBRARIES stk)
target_include_directories(x.clarinet_tilde PRIVATE "${stk_SOURCE_DIR}/include")

pd_add_external(x.glass~ x.glass~.c)
