add_library(anydrip_proxy STATIC
  src/endpoint.cpp
  src/state.cpp
  src/supply.cpp
  src/supply_config.cpp
  src/checks.cpp
  src/sources.cpp
  src/query.cpp
)
target_include_directories(anydrip_proxy PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_proxy PUBLIC anydrip_storage anydrip_network)
target_precompile_headers(anydrip_proxy REUSE_FROM anydrip_core)
