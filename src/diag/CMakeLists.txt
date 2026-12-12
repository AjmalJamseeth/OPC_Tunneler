# Diagnostics (WP-4.3): pre-flight check and firewall rule (CFG-005, CFG-006; ADR-0034).
add_library(spancom_diag STATIC
  dcom_check.cpp
  support_bundle.cpp
  support_bundle.h
  dcom_check.h
  preflight.cpp
  preflight.h
)
target_include_directories(spancom_diag PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_diag
  PUBLIC spancom_core spancom_service spancom_opc
  PRIVATE spancom_build_flags advapi32 ole32 oleaut32 ws2_32 iphlpapi authz)
