add_subdirectory(engine)

pd_add_external(x.process~ x.process~.c TARGET x.process_tilde)
target_link_libraries(x.process_tilde PRIVATE xprocess_engine)
set_target_properties(x.process_tilde PROPERTIES LIBRARY_OUTPUT_DIRECTORY "$<1:${PD_OUTPUT_PATH}>"
                                                RUNTIME_OUTPUT_DIRECTORY "$<1:${PD_OUTPUT_PATH}>")

if(APPLE)
    set_target_properties(x.process_tilde PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "@loader_path")
elseif(UNIX)
    set_target_properties(x.process_tilde PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "$ORIGIN")
endif()

pd_add_datafile(x.process_tilde "$<TARGET_FILE:xprocess_engine>")
pd_add_datafile(x.process_tilde "${CMAKE_CURRENT_BINARY_DIR}/engine/libpd-LICENSE.txt")
