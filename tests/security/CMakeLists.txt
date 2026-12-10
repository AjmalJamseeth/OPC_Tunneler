# WP-1.3 and WP-1.6 security tests: secrets at rest, node identity, pairing
# stores. Each TEST_CASE is registered separately with CTest.

set(_sources test_security.cpp test_pairing_store.cpp test_rules.cpp test_audit.cpp)
add_executable(spancom_security_tests security_main.cpp ${_sources})
target_include_directories(spancom_security_tests PRIVATE ../unit)
target_link_libraries(spancom_security_tests PRIVATE spancom_security spancom_build_flags)
spancom_console_executable(spancom_security_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_security_tests ${_name})
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
