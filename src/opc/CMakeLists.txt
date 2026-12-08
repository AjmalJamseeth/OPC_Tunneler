# OPC DA 2.05a definitions (WP-2.1, ADR-0020): headers only.
add_library(spancom_opc INTERFACE)
target_include_directories(spancom_opc INTERFACE ${PROJECT_SOURCE_DIR}/src)
