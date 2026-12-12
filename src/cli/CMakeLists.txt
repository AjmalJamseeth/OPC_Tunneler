# M-12 command line (WP-4.1; CFG-003, CFG-009; Part 2, 7.2; ADR-0033).
add_library(spancom_cli STATIC
  cli.cpp
  cli.h
  cli_internal.h
  cli_pair.cpp
  cli_test.cpp
  cli_licence.cpp
)
target_include_directories(spancom_cli PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_cli
  PUBLIC spancom_core spancom_security spancom_licence spancom_service spancom_discovery spancom_diag spancom_connector spancom_opc
  PRIVATE spancom_build_flags advapi32 ole32 oleaut32)
