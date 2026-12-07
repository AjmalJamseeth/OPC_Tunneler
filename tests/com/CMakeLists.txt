# WP-0.5 trial tests (per-user COM registration; no administrator rights).
set(_trial $<TARGET_FILE:spancom_comtrial>)

add_test(NAME com.user_server_callback
  COMMAND ${_trial} selftest)
# Runs after the self-test has removed its registration: activation must fail
# cleanly with "class not registered".
add_test(NAME com.unregistered_fails_cleanly
  COMMAND ${_trial} client --expect-not-registered)
set_tests_properties(com.unregistered_fails_cleanly PROPERTIES
  DEPENDS com.user_server_callback)
# Both tests use the same per-user registry key; never run them in parallel.
set_tests_properties(com.user_server_callback com.unregistered_fails_cleanly
  PROPERTIES RESOURCE_LOCK spancom_comtrial_registration)

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
