# M-03 transport: I/O service on completion ports, TCP connections, listener
# with allow-list, dialer (WP-1.2). TLS follows in WP-1.3.
add_library(spancom_transport STATIC
  io_service.cpp
  io_service.h
  tcp.cpp
  tcp.h
)
target_include_directories(spancom_transport PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_transport
  PUBLIC spancom_core ws2_32 mswsock
  PRIVATE spancom_build_flags)
