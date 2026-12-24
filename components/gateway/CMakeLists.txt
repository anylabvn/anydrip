add_library(anydrip_gateway STATIC
  src/limits.cpp
  src/guard.cpp
  src/request.cpp
  src/gateway.cpp
)
target_include_directories(anydrip_gateway PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_gateway PUBLIC anydrip_network)
target_precompile_headers(anydrip_gateway REUSE_FROM anydrip_core)
