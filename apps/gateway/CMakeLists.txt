add_executable(anydrip main.cpp arguments.cpp)
target_link_libraries(anydrip PRIVATE anydrip_control)
set_target_properties(anydrip PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(WIN32)
  target_sources(anydrip PRIVATE ../launcher/resources/windows.rc)
  target_include_directories(anydrip PRIVATE ../launcher/resources)
  add_custom_command(TARGET anydrip POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${net}/bin/libcurl-x64.dll $<TARGET_FILE_DIR:anydrip>)
endif()
