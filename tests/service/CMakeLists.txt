# WP-2.11 service host tests. Each TEST_CASE is registered separately.

set(_sources test_service.cpp test_cli.cpp test_cfgtool.cpp test_preflight.cpp test_dcom.cpp test_support.cpp)
add_executable(spancom_service_tests service_main.cpp ${_sources} service_test_util.h)
target_include_directories(spancom_service_tests PRIVATE ../unit)
target_link_libraries(spancom_service_tests PRIVATE
  spancom_service spancom_cli spancom_cfgtool spancom_opc spancom_build_flags dbghelp shell32 ole32 oleaut32)
target_compile_definitions(spancom_service_tests PRIVATE
  SPANCOM_EXE_PATH=L"$<TARGET_FILE:spancom>"
  SPANCOM_TEST_LICENCE_KEY_FILE=L"${PROJECT_SOURCE_DIR}/tests/licence/test-signing-key.txt"
  SPANCOM_CFG_PATH=L"$<TARGET_FILE:spancom-cfg>"
  SPANCOM_OPCSIM_PATH=L"$<TARGET_FILE:spancom_opcsim>"
  SPANCOM_OPCSIM32_PATH=L"${SPANCOM_COM32_DIR}/tests/com32/Release/spancom_opcsim32.dll"
  SPANCOM_COM32_HELPER_PATH=L"${SPANCOM_COM32_DIR}/src/com32/Release/spancom-com32.exe")
add_dependencies(spancom_service_tests spancom spancom-cfg spancom_opcsim)
spancom_console_executable(spancom_service_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    # manual.* needs administrator rights: run by tests/service/run-as-service.cmd.
    if(NOT _name MATCHES "^manual[.]")
      add_test(NAME ${_name} COMMAND spancom_service_tests ${_name})
      set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK "link_timing;opcsim")
    endif()
  endforeach()
endforeach()

# AddressSanitizer takes access violations itself; let the product's own
# crash handler (the subject of this test) see them instead.
if(SPANCOM_ASAN)
  set_tests_properties(service.crash_writes_dump PROPERTIES
    ENVIRONMENT "ASAN_OPTIONS=handle_segv=0")
endif()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
