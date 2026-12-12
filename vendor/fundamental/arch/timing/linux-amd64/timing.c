#include "fundamental/timing/timing.h"

/*
 * Linux-amd64 clock implementation.
 *
 * The clock is read through the kernel clock_gettime syscall rather than the
 * libc wrapper so this unit links into -nostdlib -ffreestanding binaries
 * (demos/trace, demos/gpt-demo) and does not rely on <time.h> visibility,
 * which strict-C17 builds hide behind a feature-test macro.
 */

struct timespec {
	long tv_sec;
	long tv_nsec;
};

#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define SYS_clock_gettime 228

/* Returns 0 on success, -errno on failure. */
static long sys_clock_gettime(int clock_id, struct timespec *tp)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "0"((long)SYS_clock_gettime), "D"((long)clock_id),
						   "S"(tp)
						 : "rcx", "r11", "memory");
	return ret;
}

uint64_t fun_timing_now_ns(void)
{
	struct timespec ts;
	if (sys_clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

int64_t fun_timing_now_unix(void)
{
	struct timespec ts;
	if (sys_clock_gettime(CLOCK_REALTIME, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec;
}
