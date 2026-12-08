/* SpanCOM OPC Tunneler: types for MBEDTLS_THREADING_ALT (included by
 * mbedtls/threading.h). The implementation in spancom_tls_threading.c uses
 * the Windows slim reader/writer lock and condition variable (Vista / Server
 * 2008 and later); each is a single pointer, so they are stored here as one
 * pointer without pulling <windows.h> into every Mbed TLS header. */
#ifndef SPANCOM_THREADING_ALT_H
#define SPANCOM_THREADING_ALT_H

typedef struct spancom_platform_mutex {
    void *ptr; /* an SRWLOCK */
} mbedtls_platform_mutex_t;

typedef struct spancom_platform_condition_variable {
    void *ptr; /* a CONDITION_VARIABLE */
} mbedtls_platform_condition_variable_t;

#endif /* SPANCOM_THREADING_ALT_H */
