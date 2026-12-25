add_library(anydrip_storage STATIC
  src/database.cpp
  src/events.cpp
  src/settings_store.cpp
)
target_include_directories(anydrip_storage PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(anydrip_storage PUBLIC anydrip_core)
target_precompile_headers(anydrip_storage REUSE_FROM anydrip_core)
