/* SpanCOM OPC Tunneler: settings applied on top of the Mbed TLS defaults
 * (included through MBEDTLS_USER_CONFIG_FILE). Policy of Part 2, 5.9:
 * TLS 1.2 or later, forward-secret key exchange with authenticated
 * encryption only, no renegotiation. The suite list itself is set at run
 * time; this file removes what must never be compiled in. WP-1.3 trims the
 * rest. */
#ifndef SPANCOM_MBEDTLS_USER_CONFIG_H
#define SPANCOM_MBEDTLS_USER_CONFIG_H

#undef MBEDTLS_SSL_RENEGOTIATION

#endif
