# M-04 codec: wire primitives, frames, values (VARIANT), link-level messages,
# tunnel error codes (WP-1.4; ADR-0012).
add_library(spancom_codec STATIC
  com_variant.cpp
  com_variant.h
  compress.cpp
  compress.h
  frame.cpp
  frame.h
  messages.cpp
  messages.h
  session.cpp
  session.h
  tunnel_errors.cpp
  tunnel_errors.h
  value.cpp
  value.h
  wire.cpp
  wire.h
)
target_include_directories(spancom_codec PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_codec
  PUBLIC spancom_core oleaut32
  PRIVATE spancom_build_flags)
