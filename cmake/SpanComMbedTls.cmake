# Mbed TLS 4.1.2 with TF-PSA-Crypto, built as one static library from the
# pinned sources in third_party/mbedtls (see third_party/README.md).
# The upstream build files were not vendored; this target replaces them.

set(_mt "${PROJECT_SOURCE_DIR}/third_party/mbedtls")
set(_psa "${_mt}/tf-psa-crypto")

file(GLOB _mbedtls_sources CONFIGURE_DEPENDS
  "${_mt}/library/*.c"
  "${_psa}/core/*.c"
  "${_psa}/extras/*.c"
  "${_psa}/platform/*.c"
  "${_psa}/utilities/*.c"
  "${_psa}/drivers/builtin/src/*.c")

# Our implementation of the locks the library needs (MBEDTLS_THREADING_ALT).
# It is our code: our warning level, warnings as errors.
set(_spancom_threading "${PROJECT_SOURCE_DIR}/src/transport/tls_config/spancom_tls_threading.c")
set_source_files_properties(${_spancom_threading} PROPERTIES COMPILE_OPTIONS "/W4;/WX")

add_library(spancom_mbedtls STATIC ${_mbedtls_sources} ${_spancom_threading})

target_include_directories(spancom_mbedtls SYSTEM
  PUBLIC
    "${_mt}/include"
    "${_psa}/include"
    "${_psa}/drivers/builtin/include"
    "${PROJECT_SOURCE_DIR}/src/transport/tls_config"
  PRIVATE
    "${_mt}/library"
    "${_psa}/core"
    "${_psa}/dispatch"
    "${_psa}/extras"
    "${_psa}/platform"
    "${_psa}/utilities"
    "${_psa}/drivers/builtin/src")

# Product settings on top of the upstream defaults.
target_compile_definitions(spancom_mbedtls PUBLIC
  MBEDTLS_USER_CONFIG_FILE="spancom_mbedtls_user_config.h"
  TF_PSA_CRYPTO_USER_CONFIG_FILE="spancom_crypto_user_config.h")

# Third-party code: the upstream warning level, not ours, and no static
# analysis (findings in pinned sources are not ours to fix). Same run-time,
# same target Windows version and the same hardening flags as the product.
target_compile_options(spancom_mbedtls PRIVATE /W3 /utf-8 /guard:cf /Zi)
if(SPANCOM_VARIANT STREQUAL "legacy")
  target_compile_definitions(spancom_mbedtls PRIVATE
    _WIN32_WINNT=0x0600 WINVER=0x0600 NTDDI_VERSION=0x06000200)
else()
  target_compile_definitions(spancom_mbedtls PRIVATE
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000000)
endif()
if(SPANCOM_ASAN)
  target_compile_options(spancom_mbedtls PRIVATE /fsanitize=address)
endif()
target_compile_definitions(spancom_mbedtls PRIVATE _CRT_SECURE_NO_WARNINGS)

# Random numbers (BCryptGenRandom, Vista and later) and Winsock.
target_link_libraries(spancom_mbedtls PUBLIC bcrypt ws2_32)

# Some upstream source files are empty in this configuration (for example
# the Arm-only code); the librarian's note about them is not a defect.
set_target_properties(spancom_mbedtls PROPERTIES STATIC_LIBRARY_OPTIONS "/IGNORE:4221")
