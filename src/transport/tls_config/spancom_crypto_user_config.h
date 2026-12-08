/* SpanCOM OPC Tunneler: settings applied on top of the TF-PSA-Crypto defaults
 * (included through TF_PSA_CRYPTO_USER_CONFIG_FILE). WP-1.3 removes
 * algorithms the product does not use. */
#ifndef SPANCOM_CRYPTO_USER_CONFIG_H
#define SPANCOM_CRYPTO_USER_CONFIG_H

/* The crypto subsystem is used from several threads (one protocol thread per
 * link; Part 2, 6.4). Without this it is not thread-safe: handshakes on
 * parallel threads failed about once in a thousand, and sometimes the process
 * crashed. The locks are ours (spancom_tls_threading.c); every program must
 * call spancom_tls_threading_init() before psa_crypto_init(). */
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_ALT

#endif
