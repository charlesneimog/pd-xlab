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

pd_add_external(x.clarinet~ x.clarinet~.c)
pd_add_external(x.glass~ x.glass~.c)
