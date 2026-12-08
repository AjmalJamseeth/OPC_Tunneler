# WP-1.8 scripted peer: conformance of the link to a misbehaving peer, and a
# link-level fuzz over real TLS. Each TEST_CASE is registered separately.

set(_sources test_peer.cpp)
add_executable(spancom_peer_tests ../link/link_main.cpp ${_sources})
target_include_directories(spancom_peer_tests PRIVATE ../unit)
target_link_libraries(spancom_peer_tests PRIVATE
  spancom_link spancom_build_flags dbghelp psapi iphlpapi)
spancom_console_executable(spancom_peer_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines
    REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_peer_tests ${_name})
    set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK link_timing)
  endforeach()
endforeach()

if(SPANCOM_ASAN)
  set_tests_properties(peer.fuzz_frames_over_tls PROPERTIES
    ENVIRONMENT "ASAN_OPTIONS=quarantine_size_mb=4")
endif()

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
