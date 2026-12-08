# WP-0.2 trial tests. Each runs the trial program in self-test mode (server
# and client in one process over the loop-back address). The program exits 0
# only when the outcome equals --expect.
#   pass    : handshake completed within the policy and 1 MiB echoed bit-exact
#   refused : the handshake was refused by the side that had to refuse it

set(_trial $<TARGET_FILE:spancom_tlstrial>)

add_test(NAME tls.selftest
  COMMAND ${_trial} selftest --expect pass)
add_test(NAME tls.tls12_only
  COMMAND ${_trial} selftest --expect pass --tls 1.2)
add_test(NAME tls.tls13_only
  COMMAND ${_trial} selftest --expect pass --tls 1.3)
# A hand-made TLS 1.1 ClientHello (Mbed TLS 4 cannot speak TLS 1.1 itself).
add_test(NAME tls.refuses_tls11
  COMMAND ${_trial} selftest --expect refused --raw-hello tls11)
# A hand-made TLS 1.2 ClientHello offering only static-RSA key exchange.
add_test(NAME tls.refuses_non_fs_suite
  COMMAND ${_trial} selftest --expect refused --raw-hello rsa-kx)
# A hand-made TLS 1.2 ClientHello offering only an ECDHE suite with CBC.
add_test(NAME tls.refuses_cbc_suite
  COMMAND ${_trial} selftest --expect refused --raw-hello ecdhe-cbc)
add_test(NAME tls.refuses_wrong_pin
  COMMAND ${_trial} selftest --expect refused --client-wrong-pin)
add_test(NAME tls.refuses_no_client_cert
  COMMAND ${_trial} selftest --expect refused --client-no-cert)
add_test(NAME tls.refuses_no_client_cert_tls12
  COMMAND ${_trial} selftest --expect refused --client-no-cert --tls 1.2)
add_test(NAME tls.info
  COMMAND ${_trial} info)
# The crypto library must be built thread-safe (fix of 8 Dec 2026): without
# it, parallel handshakes failed about once in a thousand.
set_tests_properties(tls.info PROPERTIES
  PASS_REGULAR_EXPRESSION "threading: on.*RESULT: PASS")
# 4 pairs of threads, 50 handshakes each, all at the same time. Before the
# fix this failed on every run (1 to 4 of 200 handshakes, once a crash).
add_test(NAME tls.stress_parallel
  COMMAND ${_trial} stress --pairs 4 --rounds 50)
# The build output is not signed: the check must say so (and not crash).
add_test(NAME tls.verify_signature_unsigned
  COMMAND ${_trial} verify-signature)
set_tests_properties(tls.verify_signature_unsigned PROPERTIES
  PASS_REGULAR_EXPRESSION "RESULT: NOT-SIGNED")

spancom_test_defaults(${CMAKE_CURRENT_SOURCE_DIR})
