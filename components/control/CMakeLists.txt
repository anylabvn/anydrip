add_library(anydrip_control STATIC
  src/admin.cpp
  src/http.cpp
  src/bridge.cpp
  src/probe.cpp
  src/reachability.cpp
  src/monitor.cpp
  src/migrate.cpp
  src/router_watch.cpp
  src/ops/table.cpp
  src/ops/settings.cpp
  src/ops/fleets.cpp
  src/ops/supply.cpp
  src/ops/observe.cpp
  src/ops/runtime.cpp
  src/fleet/model.cpp
  src/fleet/state.cpp
  src/fleet/health.cpp
  src/fleet/binding.cpp
  src/fleet/replacement.cpp
  src/fleet/remote.cpp
  src/fleet/planner.cpp
  src/fleet/status.cpp
  src/fleet/commands.cpp
  src/fleet/traffic.cpp
  src/fleet/reconciler.cpp
)
target_include_directories(anydrip_control PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_control PUBLIC anydrip_proxy anydrip_gateway anydrip_integrations)
target_precompile_headers(anydrip_control REUSE_FROM anydrip_core)
