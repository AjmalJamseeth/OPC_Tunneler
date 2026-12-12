# WP-5.2 setup program tests (ADR-0045). They share the test entry under the
# current user, so they never run at the same time.
set(_sources test_setup.cpp)
add_executable(spancom_setup_tests ../security/security_main.cpp ${_sources})
target_include_directories(spancom_setup_tests PRIVATE ../unit)
target_link_libraries(spancom_setup_tests PRIVATE spancom_setup_lib spancom_security spancom_build_flags shell32)
get_property(_payload GLOBAL PROPERTY SPANCOM_PAYLOAD_ZIP)
target_compile_definitions(spancom_setup_tests PRIVATE
  SPANCOM_SETUP_PATH=L"$<TARGET_FILE:spancom_setup>"
  SPANCOM_EXE_PATH=L"$<TARGET_FILE:spancom>"
  SPANCOM_CFG_PATH=L"$<TARGET_FILE:spancom-cfg>"
  SPANCOM_PAYLOAD_PATH=L"${_payload}"
  SPANCOM_SOURCE_DIR=L"${PROJECT_SOURCE_DIR}"
  SPANCOM_COM32_HELPER_PATH=L"${SPANCOM_COM32_DIR}/src/com32/Release/spancom-com32.exe")
add_dependencies(spancom_setup_tests spancom_setup)
spancom_console_executable(spancom_setup_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    # manual.* needs administrator rights: run by tests/service/run-as-service.cmd.
    if(NOT _name MATCHES "^manual[.]")
      add_test(NAME ${_name} COMMAND spancom_setup_tests ${_name})
      set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK "setup_entry")
    endif()
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
