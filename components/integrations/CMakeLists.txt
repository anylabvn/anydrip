add_library(anydrip_integrations STATIC
  src/redaction.cpp
  src/router.cpp
  src/view.cpp
  src/resources.cpp
  src/execute.cpp
  src/combo.cpp
)
target_include_directories(anydrip_integrations PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_integrations PUBLIC anydrip_network)
target_precompile_headers(anydrip_integrations REUSE_FROM anydrip_core)
