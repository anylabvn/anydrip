add_library(anydrip_network STATIC
  src/errors.cpp
  src/http.cpp
  src/transport.cpp
)
target_include_directories(anydrip_network PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_network PUBLIC anydrip_core)
target_precompile_headers(anydrip_network REUSE_FROM anydrip_core)
