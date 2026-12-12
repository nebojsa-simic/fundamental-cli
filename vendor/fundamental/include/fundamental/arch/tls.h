#ifndef FUNDAMENTAL_ARCH_TLS_H
#define FUNDAMENTAL_ARCH_TLS_H

#include <stdint.h>

/**
 * Fundamental Library - Thread-Local Storage
 *
 * Architecture-specific thread-local storage primitives that avoid the
 * compiler's emulated TLS runtime (libgcc's __emutls_get_address), which
 * some toolchains require for `_Thread_local`/`__thread` on Windows.
 */

/**
 * Size in bytes of the per-thread block owned by the freestanding Linux arch
 * layer. Offset 0 from the thread pointer (`%fs:0`) holds the value managed by
 * fun_tls_u64_get()/fun_tls_u64_set(); the remaining space is reserved for
 * future slots.
 *
 * Hosted builds never use this block: they keep the C runtime's thread-local
 * storage. A freestanding Linux binary must link the library's startup unit,
 * which installs the main thread's block, and the thread pool installs one
 * block per worker, so thread-local values stay isolated between threads.
 */
#define FUN_TLS_BLOCK_SIZE 64

/**
 * Read the current thread's stored 64-bit value.
 *
 * @return The per-thread value (0 if unset)
 */
uint64_t fun_tls_u64_get(void);

/**
 * Store a 64-bit value in the current thread's slot.
 *
 * @param value Value to store
 */
void fun_tls_u64_set(uint64_t value);

#endif /* FUNDAMENTAL_ARCH_TLS_H */
