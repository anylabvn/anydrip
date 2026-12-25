add_library(anydrip_core STATIC
  src/base.cpp
  src/settings.cpp
  src/setting_checks.cpp
  src/metrics.cpp
)
target_include_directories(anydrip_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_core PUBLIC runtime_libs)
target_precompile_headers(anydrip_core PRIVATE <json.hpp>)
