# WP-1.7 channel layer tests. Each TEST_CASE is registered separately
# with CTest.

set(_sources test_mux.cpp)
add_executable(spancom_mux_tests ../link/link_main.cpp ${_sources})
target_include_directories(spancom_mux_tests PRIVATE ../unit)
target_link_libraries(spancom_mux_tests PRIVATE spancom_link spancom_build_flags dbghelp psapi)
spancom_console_executable(spancom_mux_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_mux_tests ${_name})
    set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK link_timing)
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})

# AddressSanitizer keeps freed memory in a quarantine (256 MiB by default),
# which would make the TC-109 memory check meaningless; a small quarantine
# keeps the same check valid in that build.
if(SPANCOM_ASAN)
  set_tests_properties(mux.tc109_flow_control PROPERTIES
    ENVIRONMENT "ASAN_OPTIONS=quarantine_size_mb=8")
endif()
