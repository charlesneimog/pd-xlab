if(NOT TARGET x.onset_tilde)
    pd_add_external(x.onset~ "onsetsds.c;x.onset~.c")
endif()
pd_add_external(x.yin~ x.yin~.c)
