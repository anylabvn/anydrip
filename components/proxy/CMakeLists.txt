add_library(anydrip_proxy STATIC
  src/endpoint.cpp
  src/pool.cpp
  src/commands.cpp
  src/scanner.cpp
)
target_include_directories(anydrip_proxy PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_proxy PUBLIC anydrip_storage anydrip_integrations)
target_precompile_headers(anydrip_proxy REUSE_FROM anydrip_core)
