# Tests of the com32 variant (WP-2.10, ADR-0026): the 32-bit in-process test
# server, and (sub-task 3) the helper. Each TEST_CASE separately.

# The test simulation server as a 32-bit in-process DLL: test equipment.
add_library(spancom_opcsim32 SHARED ../opcsim/opcsim.cpp ../opcsim/opcsim_ids.h ../opcsim/opcsim32.def)
target_compile_definitions(spancom_opcsim32 PRIVATE SPANCOM_OPCSIM_INPROC=1)
target_link_libraries(spancom_opcsim32 PRIVATE spancom_opc spancom_build_flags ole32 oleaut32 advapi32)

set(_sources test_inproc32.cpp test_helper.cpp)
add_executable(spancom_com32_tests ../unit/test_main.cpp ${_sources})
target_include_directories(spancom_com32_tests PRIVATE ../unit ../opcsim)
target_link_libraries(spancom_com32_tests PRIVATE spancom_opc spancom_build_flags ole32 oleaut32 advapi32)
target_compile_definitions(spancom_com32_tests PRIVATE
  SPANCOM_OPCSIM32_PATH=L"$<TARGET_FILE:spancom_opcsim32>"
  SPANCOM_COM32_HELPER_PATH=L"$<TARGET_FILE:spancom_com32>")
add_dependencies(spancom_com32_tests spancom_opcsim32 spancom_com32)
spancom_console_executable(spancom_com32_tests)

foreach(_src IN LISTS _sources)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/${_src} _lines REGEX "^TEST_CASE\\(\"[^\"]+\"\\)")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^TEST_CASE\\(\"([^\"]+)\"\\).*" "\\1" _name "${_line}")
    add_test(NAME ${_name} COMMAND spancom_com32_tests ${_name})
    set_tests_properties(${_name} PROPERTIES TIMEOUT 120 RESOURCE_LOCK "opcsim")
  endforeach()
endforeach()

# PLT-004: no run-time DLL imported.
file(GLOB _dumpbins "${CMAKE_GENERATOR_INSTANCE}/VC/Tools/MSVC/*/bin/HostX64/x64/dumpbin.exe")
list(SORT _dumpbins COMPARE NATURAL ORDER DESCENDING)
list(GET _dumpbins 0 _dumpbin_newest)
find_program(SPANCOM_DUMPBIN dumpbin HINTS "${_dumpbin_newest}/.." REQUIRED NO_DEFAULT_PATH)
get_property(_shipped GLOBAL PROPERTY SPANCOM_SHIPPED_TARGETS)
foreach(t IN LISTS _shipped ITEMS spancom_opcsim32 spancom_com32_tests)
  add_test(NAME pe.no_crt_imports.${t}
    COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:${t}> -DDUMPBIN=${SPANCOM_DUMPBIN} -DCHECK=imports
      -P ${PROJECT_SOURCE_DIR}/tests/tools/check_pe.cmake)
endforeach()
