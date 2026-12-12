# M-02 core library: version, errors, logging base, JSON, configuration store.
add_library(spancom_core STATIC
  config.cpp
  config.h
  config_store.cpp
  config_store.h
  config_diff.cpp
  config_diff.h
  error.cpp
  error.h
  json.cpp
  json.h
  log.cpp
  log.h
  net_address.cpp
  net_address.h
  text.cpp
  text.h
  unique_handle.cpp
  unique_handle.h
  version.cpp
  version.h
)
target_include_directories(spancom_core PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_core PUBLIC ws2_32 PRIVATE spancom_build_flags)
target_compile_definitions(spancom_core PRIVATE
  SPANCOM_VERSION_STRING="${PROJECT_VERSION}")
