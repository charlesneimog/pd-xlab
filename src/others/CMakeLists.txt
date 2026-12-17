pd_add_external(x.rain~ x.rain~.cpp)
pd_add_external(x.perlin-noise x.perlin-noise.cpp)
set_target_properties(x.perlin-noise PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
