# WP-0.5 trial program (not shipped; checked like a shipped executable).
add_executable(spancom_comtrial com_trial.cpp)
set_target_properties(spancom_comtrial PROPERTIES OUTPUT_NAME spancom-comtrial)
target_link_libraries(spancom_comtrial PRIVATE spancom_core spancom_build_flags
  ole32 oleaut32 advapi32)
spancom_console_executable(spancom_comtrial)
