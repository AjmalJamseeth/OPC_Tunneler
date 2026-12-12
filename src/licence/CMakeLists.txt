# M-14 licence (WP-5.1, ADR-0044): the signed licence file, feature flags and
# the trial session.
#
# The public key the product trusts. Until the owner gives his, the test key
# (private half in tests/licence/test-signing-key.txt); a release build
# refuses it.
set(SPANCOM_LICENCE_TEST_PUBLIC_KEY "0437eea1650fff2dfc0aaff68f3397b71e50d68d849972a0bc5a2b975578cf8af2992d57c88987d1dba57cae1a32c51ebcccafceccb62db74512fd12b8b078a28d")
set(SPANCOM_LICENCE_PUBLIC_KEY "" CACHE STRING
    "Licence public key: 130 hex digits, the uncompressed P-256 point; empty: the test key (ADR-0044)")
option(SPANCOM_RELEASE "A release build: refuses the test licence key" OFF)
set(_licence_key "${SPANCOM_LICENCE_PUBLIC_KEY}")
if(_licence_key STREQUAL "")
  set(_licence_key "${SPANCOM_LICENCE_TEST_PUBLIC_KEY}")
endif()
string(LENGTH "${_licence_key}" _len)
if(NOT _len EQUAL 130 OR NOT _licence_key MATCHES "^04[0-9a-f]+$")
  message(FATAL_ERROR "SPANCOM_LICENCE_PUBLIC_KEY must be 130 lower-case hex digits starting with 04 (ADR-0044).")
endif()
if(SPANCOM_RELEASE AND _licence_key STREQUAL SPANCOM_LICENCE_TEST_PUBLIC_KEY)
  message(FATAL_ERROR "A release build needs the owner's licence public key: set SPANCOM_LICENCE_PUBLIC_KEY (ADR-0044).")
endif()

add_library(spancom_licence STATIC licence.cpp licence.h)
target_include_directories(spancom_licence PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(spancom_licence PRIVATE
  SPANCOM_LICENCE_PUBLIC_KEY="${_licence_key}"
  SPANCOM_LICENCE_TEST_PUBLIC_KEY="${SPANCOM_LICENCE_TEST_PUBLIC_KEY}")
target_link_libraries(spancom_licence
  PUBLIC spancom_core spancom_security
  PRIVATE spancom_build_flags)
