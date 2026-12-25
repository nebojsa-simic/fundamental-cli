#include "fundamental/arch/tls.h"
#include "fundamental/memory/memory.h"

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
