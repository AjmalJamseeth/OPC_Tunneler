# M-09 security: crypto start-up, secrets at rest, node identity (WP-1.3).
# Pairing and the authorised-peer list follow in WP-1.6.
add_library(spancom_security STATIC
  crypto.cpp
  crypto.h
  identity.cpp
  identity.h
  pairing.cpp
  pairing.h
  rules.cpp
  rules.h
  audit.cpp
  audit.h
  secret_store.cpp
  secret_store.h
)
target_include_directories(spancom_security PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spancom_security
  PUBLIC spancom_core spancom_mbedtls crypt32 advapi32 user32
  PRIVATE spancom_build_flags)
