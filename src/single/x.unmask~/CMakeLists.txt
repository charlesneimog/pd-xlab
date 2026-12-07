pd_add_external(x.unmask~ "${CMAKE_CURRENT_SOURCE_DIR}/x.unmask~.c" TARGET x.unmask_tilde)
pd_add_datafile(x.unmask_tilde "${CMAKE_CURRENT_SOURCE_DIR}/x.unmask~-help.pd")
