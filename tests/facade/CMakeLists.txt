# WP-2.2 facade tests. Each TEST_CASE separately.

set(_sources test_registration.cpp test_facade.cpp)
add_executable(spancom_facade_tests ../link/link_main.cpp ${_sources})
target_include_directories(spancom_facade_tests PRIVATE ../unit)
target_link_libraries(spancom_facade_tests PRIVATE
  spancom_facade spancom_connector spancom_discovery spancom_build_flags dbghelp ole32 oleaut32 advapi32)
target_compile_definitions(spancom_facade_tests PRIVATE
  SPANCOM_OPCSIM_PATH=L"$<TARGET_FILE:spancom_opcsim>")
add_dependencies(spancom_facade_tests spancom_opcsim)
spancom_console_executable(spancom_facade_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    # manual.*: long runs started by hand (tests/facade/run-equality-hour.cmd).
    if(NOT _name MATCHES "^manual[.]")
      add_test(NAME ${_name} COMMAND spancom_facade_tests ${_name})
      # Tests register COM classes for the current user: one at a time.
      # Also under link_timing: these start processes and links, and must not
      # compete for the processor with the timing tests (found when TC-108 ran
      # beside them in the WP-2.2 full run).
      set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK "link_timing;opcsim")
    endif()
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
