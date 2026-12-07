# Tests for WP-0.1. Each test case is registered separately with CTest.

add_executable(spancom_unit_tests
  unit/test_main.cpp
  unit/test_runner_self.cpp
  unit/test_version.cpp
)
target_link_libraries(spancom_unit_tests PRIVATE spancom_core)
target_include_directories(spancom_unit_tests PRIVATE unit)
target_compile_definitions(spancom_unit_tests PRIVATE
  SPANCOM_EXPECTED_VARIANT="${SPANCOM_VARIANT}")

foreach(t
    unit.runner_self
    unit.version
    unit.version_semver_parser)
  add_test(NAME ${t} COMMAND spancom_unit_tests ${t})
endforeach()

# PE checks on every shipped executable (PLT-004, legacy sub-system version).
get_filename_component(_linker_dir "${CMAKE_LINKER}" DIRECTORY)
find_program(SPANCOM_DUMPBIN dumpbin HINTS "${_linker_dir}" REQUIRED)

foreach(exe_target IN LISTS SPANCOM_SHIPPED_TARGETS spancom_unit_tests)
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
      -DMAX_SUBSYSTEM=6.00
      -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_pe.cmake)
endforeach()
