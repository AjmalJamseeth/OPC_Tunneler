# Tests for WP-0.1. Each test case is registered separately with CTest.

# Helper program for the kill-during-save test (WP-1.1). Not shipped.
add_executable(spancom_config_kill_helper unit/config_kill_helper.cpp)
target_link_libraries(spancom_config_kill_helper PRIVATE spancom_core spancom_build_flags)
spancom_console_executable(spancom_config_kill_helper)
target_include_directories(spancom_config_kill_helper PRIVATE unit)

add_executable(spancom_unit_tests
  unit/test_main.cpp
  unit/test_runner_self.cpp
  unit/test_version.cpp
  unit/test_error.cpp
  unit/test_log.cpp
  unit/test_json.cpp
  unit/test_config.cpp
  unit/test_config_store.cpp
  unit/test_config_diff.cpp
  unit/test_text.cpp
  unit/test_net_address.cpp
  unit/test_config_net.cpp
)
target_link_libraries(spancom_unit_tests PRIVATE spancom_core spancom_build_flags)
spancom_console_executable(spancom_unit_tests)
target_include_directories(spancom_unit_tests PRIVATE unit)
target_compile_definitions(spancom_unit_tests PRIVATE
  SPANCOM_EXPECTED_VARIANT="${SPANCOM_VARIANT}"
  SPANCOM_KILL_HELPER_PATH=L"$<TARGET_FILE:spancom_config_kill_helper>")
add_dependencies(spancom_unit_tests spancom_config_kill_helper)

# Every TEST_CASE name in the unit-test sources is registered with CTest, so
# a new test cannot be forgotten here.
file(GLOB _unit_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/unit/test_*.cpp)
foreach(_src IN LISTS _unit_sources)
  file(STRINGS ${_src} _lines REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_unit_tests ${_name})
  endforeach()
endforeach()

# Settings for every test of a directory: a time limit, so that a hung test
# fails instead of blocking the run; and, in the AddressSanitizer build, the
# path to its run-time DLL (without it Windows shows a "DLL not found" dialog
# and the test waits for ever).
function(spancom_test_defaults dir)
  get_property(_tests DIRECTORY ${dir} PROPERTY TESTS)
  foreach(_t IN LISTS _tests)
    set_tests_properties(${_t} PROPERTIES TIMEOUT 120)
    if(SPANCOM_ASAN)
      get_filename_component(_cl_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
      set_tests_properties(${_t} PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_cl_dir}")
    endif()
  endforeach()
endfunction()

add_subdirectory(tls)
add_subdirectory(com)
add_subdirectory(transport)
add_subdirectory(security)
add_subdirectory(licence)
add_subdirectory(setup)
add_subdirectory(codec)
add_subdirectory(link)
add_subdirectory(pairing)
add_subdirectory(mux)
add_subdirectory(fuzz)
add_subdirectory(peer)
add_subdirectory(service)
add_subdirectory(opc)
add_subdirectory(facade)

# PE checks on every shipped executable (PLT-004, legacy sub-system version).
# The newest host-x64 dumpbin is used for both variants: the v141 host tools
# cannot load their PDB library outside a developer prompt, and dumpbin reads
# executables of any target.
file(GLOB _dumpbins
  "${CMAKE_GENERATOR_INSTANCE}/VC/Tools/MSVC/*/bin/HostX64/x64/dumpbin.exe")
list(SORT _dumpbins COMPARE NATURAL ORDER DESCENDING)
list(GET _dumpbins 0 _dumpbin_newest)
find_program(SPANCOM_DUMPBIN dumpbin HINTS "${_dumpbin_newest}/.." REQUIRED NO_DEFAULT_PATH)

get_property(_shipped GLOBAL PROPERTY SPANCOM_SHIPPED_TARGETS)
foreach(exe_target IN LISTS _shipped ITEMS spancom_unit_tests spancom_tlstrial spancom_comtrial spancom_transport_tests spancom_security_tests spancom_codec_tests spancom_link_tests spancom_pairing_tests spancom_mux_tests spancom_fuzz spancom_peer_tests spancom_service_tests spancom_opc_tests spancom_opcsim spancom_facade_tests spancom_licence_tests spancom-licence-tool spancom_setup_tests)
  add_test(NAME pe.no_crt_imports.${exe_target}
    COMMAND ${CMAKE_COMMAND}
      -DEXE=$<TARGET_FILE:${exe_target}>
      -DDUMPBIN=${SPANCOM_DUMPBIN}
      -DCHECK=imports
      -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_pe.cmake)
  add_test(NAME pe.subsystem_version.${exe_target}
    COMMAND ${CMAKE_COMMAND}
      -DEXE=$<TARGET_FILE:${exe_target}>
      -DDUMPBIN=${SPANCOM_DUMPBIN}
      -DCHECK=subsystem
      -DMAX_SUBSYSTEM=${SPANCOM_SUBSYSTEM_VERSION}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_pe.cmake)
endforeach()

# Self-test of the import check: an executable deliberately linked against the
# DLL run-time must be reported. Not shipped.
add_executable(spancom_pe_selftest_dynamic_crt unit/pe_selftest_main.cpp)
set_property(TARGET spancom_pe_selftest_dynamic_crt PROPERTY
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
add_test(NAME pe.selftest_detects_dynamic_crt
  COMMAND ${CMAKE_COMMAND}
    -DEXE=$<TARGET_FILE:spancom_pe_selftest_dynamic_crt>
    -DDUMPBIN=${SPANCOM_DUMPBIN}
    -DCHECK=imports
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_pe.cmake)
set_tests_properties(pe.selftest_detects_dynamic_crt PROPERTIES
  PASS_REGULAR_EXPRESSION "Run-time DLL imported")

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
