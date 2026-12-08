# WP-1.3 security tests: secrets at rest, node identity. Each TEST_CASE is
# registered separately with CTest.

add_executable(spancom_security_tests
  security_main.cpp
  test_security.cpp
)
target_include_directories(spancom_security_tests PRIVATE ../unit)
target_link_libraries(spancom_security_tests PRIVATE spancom_security spancom_build_flags)
spancom_console_executable(spancom_security_tests)

file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/test_security.cpp _lines
  REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
foreach(_line IN LISTS _lines)
  string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
  add_test(NAME ${_name} COMMAND spancom_security_tests ${_name})
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
