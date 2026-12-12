# M-01 service host (WP-2.11): the host library, used by the service program
# and by the tests, and the service program itself.
add_library(spancom_service STATIC
  host.cpp
  host.h
  crash.cpp
  crash.h
  service_control.cpp
  service_control.h
)
target_include_directories(spancom_service PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_service
  PUBLIC spancom_core spancom_link spancom_connector spancom_facade spancom_discovery spancom_licence
  PRIVATE spancom_build_flags dbghelp shell32 advapi32 ole32 oleaut32)

add_executable(spancom main.cpp)
target_link_libraries(spancom PRIVATE spancom_service spancom_cli spancom_build_flags)
spancom_console_executable(spancom SHIPPED)
