# WP-1.6 pairing tests on the link. Each TEST_CASE is registered separately
# with CTest.

set(_sources test_pairing.cpp)
add_executable(spancom_pairing_tests ../link/link_main.cpp ${_sources})
target_include_directories(spancom_pairing_tests PRIVATE ../unit)
target_link_libraries(spancom_pairing_tests PRIVATE spancom_link spancom_build_flags dbghelp)
spancom_console_executable(spancom_pairing_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_pairing_tests ${_name})
    set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK link_timing)
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
