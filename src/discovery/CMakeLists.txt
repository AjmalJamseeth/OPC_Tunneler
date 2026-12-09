# M-08 discovery (WP-2.7): installed OPC servers by component category.
add_library(spancom_discovery STATIC
  discovery.cpp
  discovery.h
)
target_include_directories(spancom_discovery PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_discovery
  PUBLIC spancom_core spancom_opc
  PRIVATE spancom_build_flags ole32 advapi32)
