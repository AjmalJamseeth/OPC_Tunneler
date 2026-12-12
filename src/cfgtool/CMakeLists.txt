# M-13 configuration tool (WP-4.2; CFG-002; Part 2, 7.1).
add_library(spancom_cfgtool STATIC
  actions.cpp
  actions.h
)
target_include_directories(spancom_cfgtool PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_cfgtool
  PUBLIC spancom_core spancom_cli
  PRIVATE spancom_build_flags)

add_executable(spancom-cfg WIN32 main.cpp ui.cpp ui.h)
target_link_libraries(spancom-cfg PRIVATE spancom_cfgtool spancom_build_flags comctl32 shell32)
spancom_gui_executable(spancom-cfg SHIPPED)
