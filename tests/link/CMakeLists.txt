# WP-1.5 link tests. Each TEST_CASE is registered separately with CTest.

set(_sources test_link.cpp)
add_executable(spancom_link_tests link_main.cpp ${_sources} fault_relay.h)
target_include_directories(spancom_link_tests PRIVATE ../unit)
target_link_libraries(spancom_link_tests PRIVATE spancom_link spancom_build_flags dbghelp)
spancom_console_executable(spancom_link_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_link_tests ${_name})
    # Timing tests must not compete with each other for the processor.
    set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK link_timing)
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
