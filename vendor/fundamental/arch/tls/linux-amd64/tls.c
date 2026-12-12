#include "fundamental/arch/tls.h"

#if defined(__STDC_HOSTED__) && __STDC_HOSTED__

/*
 * Hosted builds: the C runtime owns %fs and supplies thread-local storage, so
 * the compiler's TLS is correct and cheapest here.
 */
static __thread uint64_t g_tls_u64 = 0;

uint64_t fun_tls_u64_get(void)
{
	return g_tls_u64;
}

void fun_tls_u64_set(uint64_t value)
{
	g_tls_u64 = value;
}

#else

/*
 * Freestanding builds: no C runtime sets up %fs, so compiler TLS would fault
 * on the first access. The arch layer owns the block instead: the Linux
 * startup unit points %fs at a zeroed block for the main thread and the
 * thread pool installs one per worker with CLONE_SETTLS.
 */
uint64_t fun_tls_u64_get(void)
{
	uint64_t value;
	__asm__ __volatile__("movq %%fs:0, %0" : "=r"(value) : : "memory");
	return value;
}

void fun_tls_u64_set(uint64_t value)
{
	__asm__ __volatile__("movq %0, %%fs:0" : : "r"(value) : "memory");
}

#endif
