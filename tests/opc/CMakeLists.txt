# WP-2.1 OPC DA definitions and connector tests. Each TEST_CASE separately.

# The test simulation server: test equipment, not shipped.
add_executable(spancom_opcsim ../opcsim/opcsim.cpp ../opcsim/opcsim_ids.h)
target_link_libraries(spancom_opcsim PRIVATE spancom_opc spancom_build_flags ole32 oleaut32 advapi32)
spancom_console_executable(spancom_opcsim)

set(_sources test_opc_defs.cpp test_opcsim.cpp test_connector.cpp test_connector_link.cpp test_buffer.cpp)
add_executable(spancom_opc_tests ../link/link_main.cpp ${_sources})
target_include_directories(spancom_opc_tests PRIVATE ../unit ../opcsim)
target_link_libraries(spancom_opc_tests PRIVATE
  spancom_opc spancom_connector spancom_link spancom_build_flags dbghelp ole32 oleaut32 advapi32)
target_compile_definitions(spancom_opc_tests PRIVATE
  SPANCOM_OPCSIM_PATH=L"$<TARGET_FILE:spancom_opcsim>"
  SPANCOM_OPCSIM32_PATH=L"${SPANCOM_COM32_DIR}/tests/com32/Release/spancom_opcsim32.dll"
  SPANCOM_COM32_HELPER_PATH=L"${SPANCOM_COM32_DIR}/src/com32/Release/spancom-com32.exe")
add_dependencies(spancom_opc_tests spancom_opcsim)
spancom_console_executable(spancom_opc_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_opc_tests ${_name})
    # One test at a time registers and starts the simulation server.
    # Also under link_timing: these start processes and links, and must not
    # compete for the processor with the timing tests (found when TC-108 ran
    # beside them in the WP-2.2 full run).
    set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK "link_timing;opcsim")
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
