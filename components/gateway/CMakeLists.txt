add_library(anydrip_gateway STATIC
  src/gateway.cpp
  src/series.cpp
  src/codes.cpp
  src/opencode.cpp
  src/hop_metrics.cpp
  src/exchange.cpp
  src/limits.cpp
  src/inspect/classify.cpp
  src/inspect/body.cpp
  src/inspect/json_check.cpp
  src/inspect/sse_events.cpp
  src/input/config.cpp
  src/input/admission.cpp
  src/input/scheduler.cpp
  src/input/attempt.cpp
  src/input/completion.cpp
  src/input/telemetry.cpp
  src/output/config.cpp
  src/output/forward.cpp
  src/output/completion.cpp
  src/output/telemetry.cpp
)
target_include_directories(anydrip_gateway PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_gateway PUBLIC anydrip_network)
target_precompile_headers(anydrip_gateway REUSE_FROM anydrip_core)
