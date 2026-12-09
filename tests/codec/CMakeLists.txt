# WP-1.4 codec tests. Each TEST_CASE is registered separately with CTest.

set(_sources test_wire_frame.cpp test_values.cpp test_messages.cpp test_compress.cpp
  test_session.cpp)
add_executable(spancom_codec_tests codec_main.cpp ${_sources})
target_include_directories(spancom_codec_tests PRIVATE ../unit)
target_link_libraries(spancom_codec_tests PRIVATE
  spancom_codec spancom_build_flags psapi dbghelp)
spancom_console_executable(spancom_codec_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_codec_tests ${_name})
  endforeach()
endforeach()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
