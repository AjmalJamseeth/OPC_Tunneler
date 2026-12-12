# M-14 licence (WP-5.1, ADR-0044): the signed licence file, feature flags and
# the trial session.
#
# The public key the product trusts. Until the owner gives his, the test key
# (private half in tests/licence/test-signing-key.txt); a release build
# refuses it.
set(SPANCOM_LICENCE_TEST_PUBLIC_KEY "TEST_KEY_NOT_MADE_YET")
set(SPANCOM_LICENCE_PUBLIC_KEY "${SPANCOM_LICENCE_TEST_PUBLIC_KEY}" CACHE STRING
    "Licence public key: 130 hex digits, the uncompressed P-256 point (ADR-0044)")
option(SPANCOM_RELEASE "A release build: refuses the test licence key" OFF)
if(SPANCOM_RELEASE AND SPANCOM_LICENCE_PUBLIC_KEY STREQUAL SPANCOM_LICENCE_TEST_PUBLIC_KEY)
  message(FATAL_ERROR "A release build needs the owner's licence public key: set SPANCOM_LICENCE_PUBLIC_KEY (ADR-0044).")
endif()

add_library(spancom_licence STATIC licence.cpp licence.h)
target_include_directories(spancom_licence PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(spancom_licence PRIVATE
  SPANCOM_LICENCE_PUBLIC_KEY="${SPANCOM_LICENCE_PUBLIC_KEY}"
  SPANCOM_LICENCE_TEST_PUBLIC_KEY="${SPANCOM_LICENCE_TEST_PUBLIC_KEY}")
target_link_libraries(spancom_licence
  PUBLIC spancom_core spancom_security
  PRIVATE spancom_build_flags)
