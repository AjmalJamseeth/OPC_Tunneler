# WP-0.2 trial program (not shipped; checked like a shipped executable).
add_executable(spancom_tlstrial tls_trial.cpp)
set_target_properties(spancom_tlstrial PROPERTIES OUTPUT_NAME spancom-tlstrial)
target_link_libraries(spancom_tlstrial PRIVATE spancom_core spancom_mbedtls spancom_build_flags wintrust)
spancom_console_executable(spancom_tlstrial)
