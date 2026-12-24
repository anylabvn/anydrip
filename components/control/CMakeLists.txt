add_library(anydrip_control STATIC
  src/admin.cpp
  src/providers.cpp
  src/http_handlers.cpp
)
target_include_directories(anydrip_control PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_control PUBLIC anydrip_proxy anydrip_gateway)
target_precompile_headers(anydrip_control REUSE_FROM anydrip_core)
