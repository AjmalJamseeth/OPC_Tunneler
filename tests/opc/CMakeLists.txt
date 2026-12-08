# WP-2.1 OPC DA definitions and connector tests. Each TEST_CASE separately.

set(_sources test_opc_defs.cpp)
add_executable(spancom_opc_tests ../link/link_main.cpp ${_sources})
target_include_directories(spancom_opc_tests PRIVATE ../unit)
target_link_libraries(spancom_opc_tests PRIVATE
  spancom_opc spancom_link spancom_build_flags dbghelp ole32 oleaut32 advapi32)
spancom_console_executable(spancom_opc_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_opc_tests ${_name})
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
