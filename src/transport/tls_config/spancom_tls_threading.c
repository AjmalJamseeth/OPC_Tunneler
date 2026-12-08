/* SpanCOM OPC Tunneler: MBEDTLS_THREADING_ALT implementation for Windows.
 *
 * Slim reader/writer locks (used exclusively) and condition variables. Both
 * need no clean-up and cannot fail to initialise; both exist on Windows Vista
 * and Server 2008 and later, the oldest systems of the legacy build. Mbed TLS
 * never locks a mutex twice from one thread and always unlocks from the
 * locking thread (mbedtls/threading.h), which is exactly what a slim lock
 * requires. */
#include <windows.h>

#include "mbedtls/threading.h"
#include "spancom_tls_threading.h"

/* The types in threading_alt.h hold the Windows objects in one pointer. */
typedef char spancom_srwlock_fits[(sizeof(SRWLOCK) == sizeof(void *)) ? 1 : -1];
typedef char spancom_condvar_fits[(sizeof(CONDITION_VARIABLE) == sizeof(void *)) ? 1 : -1];

static PSRWLOCK as_lock(mbedtls_platform_mutex_t *m) {
    return (PSRWLOCK)(void *)&m->ptr;
}

static PCONDITION_VARIABLE as_cond(mbedtls_platform_condition_variable_t *c) {
    return (PCONDITION_VARIABLE)(void *)&c->ptr;
}

static int mutex_init(mbedtls_platform_mutex_t *m) {
    InitializeSRWLock(as_lock(m));
    return 0;
}

static void mutex_destroy(mbedtls_platform_mutex_t *m) {
    (void)m; /* slim locks hold no resources */
}

static int mutex_lock(mbedtls_platform_mutex_t *m) {
    AcquireSRWLockExclusive(as_lock(m));
    return 0;
}

static int mutex_unlock(mbedtls_platform_mutex_t *m) {
    ReleaseSRWLockExclusive(as_lock(m));
    return 0;
}

static int cond_init(mbedtls_platform_condition_variable_t *c) {
    InitializeConditionVariable(as_cond(c));
    return 0;
}

static void cond_destroy(mbedtls_platform_condition_variable_t *c) {
    (void)c; /* condition variables hold no resources */
}

static int cond_signal(mbedtls_platform_condition_variable_t *c) {
    WakeConditionVariable(as_cond(c));
    return 0;
}

static int cond_broadcast(mbedtls_platform_condition_variable_t *c) {
    WakeAllConditionVariable(as_cond(c));
    return 0;
}

static int cond_wait(mbedtls_platform_condition_variable_t *c, mbedtls_platform_mutex_t *m) {
    return SleepConditionVariableSRW(as_cond(c), as_lock(m), INFINITE, 0)
               ? 0
               : MBEDTLS_ERR_THREADING_USAGE_ERROR;
}

void spancom_tls_threading_init(void) {
    mbedtls_threading_set_alt(mutex_init, mutex_destroy, mutex_lock, mutex_unlock, cond_init,
                              cond_destroy, cond_signal, cond_broadcast, cond_wait);
}

void spancom_tls_threading_free(void) {
    mbedtls_threading_free_alt();
}
