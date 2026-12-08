/* SpanCOM OPC Tunneler: thread safety of the TLS and crypto library.
 *
 * TF-PSA-Crypto is safe to use from several threads only when built with
 * MBEDTLS_THREADING_C; this product provides the locks itself
 * (MBEDTLS_THREADING_ALT, Windows slim reader/writer locks).
 *
 * Call spancom_tls_threading_init() once, on the main thread, before any
 * other Mbed TLS or PSA function (in particular before psa_crypto_init()),
 * and spancom_tls_threading_free() once at the very end, after
 * mbedtls_psa_crypto_free(). */
#ifndef SPANCOM_TLS_THREADING_H
#define SPANCOM_TLS_THREADING_H

#ifdef __cplusplus
extern "C" {
#endif

void spancom_tls_threading_init(void);
void spancom_tls_threading_free(void);

#ifdef __cplusplus
}
#endif

#endif /* SPANCOM_TLS_THREADING_H */
