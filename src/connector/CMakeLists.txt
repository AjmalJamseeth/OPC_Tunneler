# M-07 DA connector (WP-2.1): the COM client of the real OPC servers.
add_library(spancom_connector STATIC
  connector.cpp
  connector.h
  com32_launch.cpp
  com32_launch.h
  buffer.cpp
  buffer.h
)
target_include_directories(spancom_connector PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_connector
  PUBLIC spancom_link spancom_codec spancom_opc spancom_discovery
  PRIVATE spancom_build_flags ole32 oleaut32 advapi32)
