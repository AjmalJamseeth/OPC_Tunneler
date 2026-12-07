# M-01 service host. WP-0.1: skeleton only; the service logic is WP-2.11.
add_executable(spancom main.cpp)
target_link_libraries(spancom PRIVATE spancom_core spancom_build_flags)
spancom_console_executable(spancom SHIPPED)
