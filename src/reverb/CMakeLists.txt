pd_add_external(x.rev.fdn~ x.rev.fdn~.cpp)
set_target_properties(
    x.rev.fdn_tilde
    PROPERTIES CXX_STANDARD 17
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)

include("${xlab_SOURCE_DIR}/cmake/CloudSeedCore.cmake")
pd_add_external(x.rev.cloudseed~ x.rev.cloudseed~.cpp TARGET x.rev.cloudseed_tilde LINK_LIBRARIES cloudseedcore)
set_target_properties(
    x.rev.cloudseed_tilde
    PROPERTIES CXX_STANDARD 14
               CXX_STANDARD_REQUIRED ON
               CXX_EXTENSIONS OFF)
pd_add_datafile(x.rev.cloudseed_tilde "${CLOUDSEED_LICENSE_FILE}")

cpmaddpackage("gh:PelleJuul/zita-rev1#master")
add_library(zitarev1 STATIC "${zita-rev1_SOURCE_DIR}/source/pareq.cpp" "${zita-rev1_SOURCE_DIR}/source/reverb.cpp")
set_target_properties(zitarev1 PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(zitarev1 PUBLIC "${zita-rev1_SOURCE_DIR}/source")
pd_add_external(x.rev.zita~ x.rev.zita~.cpp LINK_LIBRARIES zitarev1)

pd_add_external(x.rev.supermassive~ x.rev.supermassive~.c)
pd_add_external(x.rev.gverb~ "x.rev.gverb~.cpp;reverb_bb.cpp" TARGET x.rev.gverb_tilde)
