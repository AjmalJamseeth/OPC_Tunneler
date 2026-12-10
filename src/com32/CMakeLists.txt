# The modern build's 32-bit helper for in-process OPC servers (WP-2.10,
# TUN-007, ADR-0026): built in the com32 variant only. Shipped with the
# modern build, next to the service (ADR-0003: spancom-com32.exe).
add_executable(spancom_com32 com32_helper.cpp)
set_target_properties(spancom_com32 PROPERTIES OUTPUT_NAME spancom-com32)
target_link_libraries(spancom_com32 PRIVATE spancom_build_flags ole32 advapi32)
spancom_console_executable(spancom_com32 SHIPPED)
