pd_add_external(x.array.dynamic x.array.dynamic.cpp)
pd_add_external(x.autofit x.autofit.c)
pd_add_external(x.click~ x.click~.cpp)
pd_add_external(x.curve~ x.curve~.cpp)
set_target_properties(
    x.curve_tilde
    PROPERTIES CXX_STANDARD 17
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)
pd_add_external(x.denoise~ x.denoise~.cpp)
pd_add_external(x.lufs~ x.lufs~.c)
pd_add_external(x.message-delay x.message-delay.c)
pd_add_external(x.ms2samp x.ms2samp.c)
pd_add_external(x.record.infinite~ x.record.infinite~.cpp)
pd_add_external(x.samp2ms x.samp2ms.c)
