set(PYTHON OFF)
cpmaddpackage("gh:charlesneimog/loris#master")
set_target_properties(
    loris
    PROPERTIES POSITION_INDEPENDENT_CODE ON
               CXX_STANDARD 98
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)

if(NOT IAMCHARLES AND NOT EMSCRIPTEN)
    pd_add_external(x.loris.analyzer x.loris.analyzer.cpp LINK_LIBRARIES loris)
    pd_add_external(x.loris.dilate x.loris.dilate.cpp LINK_LIBRARIES loris)
    pd_add_external(x.loris.morph x.loris.morph.cpp LINK_LIBRARIES loris)
    pd_add_external(x.loris.synth~ x.loris.synth~.cpp LINK_LIBRARIES loris)
    pd_add_external(x.loris.freeze~ x.loris.freeze~.cpp LINK_LIBRARIES loris)
    set_target_properties(
        x.loris.freeze_tilde
        PROPERTIES CXX_STANDARD 14
                   CXX_STANDARD_REQUIRED ON
                   CXX_EXTENSIONS OFF)
endif()
