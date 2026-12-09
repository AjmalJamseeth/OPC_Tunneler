# WP-1.8 fuzzer (test tool, not shipped) and its short runs (15 s per target).

add_executable(spancom_fuzz fuzz_main.cpp)
set_target_properties(spancom_fuzz PROPERTIES OUTPUT_NAME spancom-fuzz)
target_include_directories(spancom_fuzz PRIVATE ../unit)
target_link_libraries(spancom_fuzz PRIVATE
  spancom_codec spancom_security spancom_core spancom_build_flags dbghelp psapi)
spancom_console_executable(spancom_fuzz)

foreach(_t frames messages values decompress json config pairing session)
  add_test(NAME fuzz.${_t}_short
    COMMAND spancom_fuzz --target ${_t} --seconds 15 --out ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(fuzz.${_t}_short PROPERTIES
    PASS_REGULAR_EXPRESSION "RESULT: PASS"
    FAIL_REGULAR_EXPRESSION "FINDING")
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})

# AddressSanitizer keeps freed memory in a quarantine (256 MiB by default),
# which would hide or fake memory growth; a small quarantine keeps the check
# meaningful in that build.
if(SPANCOM_ASAN)
  foreach(_t frames messages values decompress json config pairing session)
    set_tests_properties(fuzz.${_t}_short PROPERTIES
      ENVIRONMENT "ASAN_OPTIONS=quarantine_size_mb=4")
  endforeach()
endif()
