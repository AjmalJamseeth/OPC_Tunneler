# M-05 link and session manager, link part: timers, reconnect policy, link
# state machine (WP-1.5). Channels and credit follow in WP-1.7.
add_library(spancom_link STATIC
  link.cpp
  link.h
  mux.cpp
  mux.h
  reconnect.cpp
  reconnect.h
  timer.cpp
  timer.h
)
target_include_directories(spancom_link PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_link
  PUBLIC spancom_core spancom_codec spancom_security spancom_transport
  PRIVATE spancom_build_flags)
