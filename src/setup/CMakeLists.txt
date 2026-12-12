# M-15 setup program (WP-5.2, ADR-0045): spancom-setup.exe carries the
# build's files as a stored ZIP in its resource (RCDATA 1).
add_library(spancom_setup_lib STATIC setup.cpp setup.h)
target_include_directories(spancom_setup_lib PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_setup_lib
  PUBLIC spancom_core
  PRIVATE spancom_build_flags advapi32 shell32 ole32 uuid)

# The packing tool (build time only).
add_executable(spancom_pack pack.cpp)
set_target_properties(spancom_pack PROPERTIES OUTPUT_NAME spancom-pack)
target_link_libraries(spancom_pack PRIVATE spancom_diag spancom_build_flags)
spancom_console_executable(spancom_pack)

# What a setup program of this build carries.
set(_payload ${CMAKE_CURRENT_BINARY_DIR}/payload.zip)
set(_items
  "spancom.exe=$<TARGET_FILE:spancom>"
  "spancom-cfg.exe=$<TARGET_FILE:spancom-cfg>"
  "licences/mbedtls-LICENSE.txt=${PROJECT_SOURCE_DIR}/third_party/mbedtls/LICENSE"
  "licences/tf-psa-crypto-LICENSE.txt=${PROJECT_SOURCE_DIR}/third_party/mbedtls/tf-psa-crypto/LICENSE")
set(_depends spancom spancom-cfg spancom_pack
  ${PROJECT_SOURCE_DIR}/third_party/mbedtls/LICENSE
  ${PROJECT_SOURCE_DIR}/third_party/mbedtls/tf-psa-crypto/LICENSE)
if(SPANCOM_VARIANT STREQUAL "modern")
  # The 32-bit helper (WP-2.10), built first by build.cmd (modern-com32).
  set(_com32 "${SPANCOM_COM32_DIR}/src/com32/Release/spancom-com32.exe")
  list(APPEND _items "spancom-com32.exe=${_com32}")
  list(APPEND _depends "${_com32}")
endif()
add_custom_command(OUTPUT ${_payload}
  COMMAND spancom_pack ${_payload} ${_items}
  DEPENDS ${_depends}
  COMMENT "Packing the setup payload"
  VERBATIM)
add_custom_target(spancom_payload DEPENDS ${_payload})
set_property(GLOBAL PROPERTY SPANCOM_PAYLOAD_ZIP ${_payload})

file(TO_NATIVE_PATH "${_payload}" _payload_native)
string(REPLACE "\\" "\\\\" _payload_rc "${_payload_native}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/setup.rc "1 RCDATA \"${_payload_rc}\"\n")
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/setup.rc PROPERTIES OBJECT_DEPENDS ${_payload})

add_executable(spancom_setup WIN32 main.cpp ${CMAKE_CURRENT_BINARY_DIR}/setup.rc)
set_target_properties(spancom_setup PROPERTIES OUTPUT_NAME spancom-setup)
add_dependencies(spancom_setup spancom_payload)
target_link_libraries(spancom_setup PRIVATE spancom_setup_lib spancom_build_flags shell32 user32)
spancom_gui_executable(spancom_setup SHIPPED)
