# M-06 DA facade (WP-2.2): COM registration and server objects.
add_library(spancom_facade STATIC
  facade.cpp
  facade.h
  registration.cpp
  registration.h
)
target_include_directories(spancom_facade PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_facade
  PUBLIC spancom_link spancom_codec spancom_opc spancom_security
  PRIVATE spancom_build_flags ole32 oleaut32 advapi32)
