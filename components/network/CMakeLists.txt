add_library(anydrip_network STATIC
  src/errors.cpp
  src/transport.cpp
  src/telemetry.cpp
  src/trace.cpp
  src/curl_loop.cpp
  src/opencode_tls.cpp
  src/http_client.cpp
  src/http_server.cpp
  src/tunnel/address.cpp
  src/tunnel/admission.cpp
  src/tunnel/config.cpp
  src/tunnel/dialer.cpp
  src/tunnel/metrics.cpp
  src/tunnel/pump.cpp
  src/tunnel/race.cpp
  src/tunnel/relay.cpp
  src/tunnel/route_book.cpp
  src/tunnel/session.cpp
  src/tunnel/stats.cpp
  src/tunnel/warm_pool.cpp
  src/tunnel/warm_refill.cpp
)
target_include_directories(anydrip_network PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_network PUBLIC anydrip_core)
target_precompile_headers(anydrip_network REUSE_FROM anydrip_core)
