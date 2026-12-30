#include "fundamental/arch/tls.h"
#include "fundamental/memory/memory.h"

#include <stdint.h>

#define SYS_ARCH_PRCTL 158
#define ARCH_SET_FS 0x1002

extern int cli_main(int argc, const char **argv);
extern void fun_arch_set_envp(const char **envp);

/*
 * Freestanding builds have no C runtime to install a thread control block.
 * Hosted builds must leave %fs to the C runtime, so nothing here touches it.
 */
#if !defined(__STDC_HOSTED__) || !(__STDC_HOSTED__)

/*
 * Main-thread TLS block. .bss is zero-filled by the loader, so the first
 * fun_tls_u64_get() observes 0. Slot 0 is the u64 the arch TLS unit manages.
 */
static uint64_t g_main_tls[FUN_TLS_BLOCK_SIZE / sizeof(uint64_t)];

static long sys_arch_prctl(long code, unsigned long address)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(SYS_ARCH_PRCTL), "D"(code), "S"(address)
						 : "rcx", "r11", "memory");
	return ret;
}

#endif

/*
 * Compiler-emitted memory intrinsics for freestanding builds.
 *
 * GCC can emit calls to these symbols for struct copies, large initialisers
 * and loop idioms. -nostdlib links no libc or libgcc, so the startup object
 * supplies them. Volatile byte accesses keep the compiler from recognising a
 * loop and turning it into a call to the very function being defined.
 */
void *memcpy(void *dst, const void *src, size_t n)
{
	volatile unsigned char *d = (volatile unsigned char *)dst;
	const volatile unsigned char *s = (const volatile unsigned char *)src;
	for (size_t i = 0; i < n; i++)
		d[i] = s[i];
	return dst;
}

void *memset(void *dst, int value, size_t n)
{
	volatile unsigned char *d = (volatile unsigned char *)dst;
	unsigned char byte = (unsigned char)value;
	for (size_t i = 0; i < n; i++)
		d[i] = byte;
	return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
	volatile unsigned char *d = (volatile unsigned char *)dst;
	const volatile unsigned char *s = (const volatile unsigned char *)src;
	if (d == s || n == 0)
		return dst;
	if ((uintptr_t)d < (uintptr_t)s) {
		for (size_t i = 0; i < n; i++)
			d[i] = s[i];
	} else {
		for (size_t i = n; i > 0; i--)
			d[i - 1] = s[i - 1];
	}
	return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
	const volatile unsigned char *left = (const volatile unsigned char *)a;
	const volatile unsigned char *right = (const volatile unsigned char *)b;
	for (size_t i = 0; i < n; i++) {
		if (left[i] != right[i])
			return (int)left[i] - (int)right[i];
	}
	return 0;
}

int _start_c(long *sp)
{
	int argc = (int)*sp;
	const char **argv = (const char **)(sp + 1);
	fun_arch_set_envp(argv + argc + 1);
#if !defined(__STDC_HOSTED__) || !(__STDC_HOSTED__)
	/* No C runtime runs here, so install the main thread's TLS block. */
	sys_arch_prctl(ARCH_SET_FS, (unsigned long)g_main_tls);
#endif
	/* Run implicit startup when the startup unit is linked (weak reference). */
	extern void fun_startup_run(int argc, const char **argv)
		__attribute__((weak));
	if (fun_startup_run)
		fun_startup_run(argc, argv);
	return cli_main(argc, argv);
}

__attribute__((naked)) void _start(void)
{
	__asm__ __volatile__("xor %%rbp, %%rbp\n\t"
						 "mov %%rsp, %%rdi\n\t"
						 "and $~15, %%rsp\n\t"
						 "call _start_c\n\t"
						 "mov %%eax, %%edi\n\t"
						 "mov $60, %%eax\n\t"
						 "syscall\n\t" ::
							 : "memory");
}
