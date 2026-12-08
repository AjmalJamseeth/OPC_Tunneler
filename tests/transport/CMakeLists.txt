# WP-1.2 transport and WP-1.3 TLS tests. Each TEST_CASE is registered
# separately with CTest.

add_executable(spancom_transport_dial_helper dial_helper.cpp)
target_link_libraries(spancom_transport_dial_helper PRIVATE spancom_transport spancom_build_flags)
spancom_console_executable(spancom_transport_dial_helper)

set(_sources test_transport.cpp test_tls.cpp)
add_executable(spancom_transport_tests
  transport_main.cpp
  ${_sources}
  transport_test_util.h
)
target_include_directories(spancom_transport_tests PRIVATE ../unit)
target_link_libraries(spancom_transport_tests PRIVATE
  spancom_transport spancom_build_flags iphlpapi dbghelp)
spancom_console_executable(spancom_transport_tests)
target_compile_definitions(spancom_transport_tests PRIVATE
  SPANCOM_DIAL_HELPER_PATH=L"$<TARGET_FILE:spancom_transport_dial_helper>")
add_dependencies(spancom_transport_tests spancom_transport_dial_helper)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_transport_tests ${_name})
    # Tests that count this process's sockets must not overlap with others.
    set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK transport_sockets)
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
