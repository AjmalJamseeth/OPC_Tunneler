# WP-5.1 licence tests (ADR-0044), and the signing tool (never installed).
add_executable(spancom-licence-tool licence_tool.cpp)
target_link_libraries(spancom-licence-tool PRIVATE spancom_licence spancom_build_flags)
spancom_console_executable(spancom-licence-tool)

set(_sources test_licence.cpp)
add_executable(spancom_licence_tests ../security/security_main.cpp ${_sources})
target_include_directories(spancom_licence_tests PRIVATE ../unit)
target_link_libraries(spancom_licence_tests PRIVATE spancom_licence spancom_build_flags)
target_compile_definitions(spancom_licence_tests PRIVATE
  SPANCOM_TEST_LICENCE_KEY_FILE=L"${CMAKE_CURRENT_SOURCE_DIR}/test-signing-key.txt")
spancom_console_executable(spancom_licence_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_licence_tests ${_name})
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
