struct timespec {
	long tv_sec;
	long tv_nsec;
};

#define CLOCK_MONOTONIC 1

static long sys_clock_gettime(int clkid, struct timespec *tp)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "0"(228L), "D"((long)clkid), "S"(tp)
						 : "rcx", "r11", "memory");
	return ret;
}

unsigned long long arch_async_now_ms(void)
{
	struct timespec ts;
	sys_clock_gettime(CLOCK_MONOTONIC, &ts);
	return (unsigned long long)ts.tv_sec * 1000ULL +
		   (unsigned long long)ts.tv_nsec / 1000000ULL;
}

/* SYS_nanosleep on x86_64; returns -EINTR when interrupted. */
#define SYS_NANOSLEEP 35
#define SYS_EINTR 4

void arch_async_sleep_ms(unsigned int ms)
{
	struct timespec ts;
	struct timespec rem;
	long ret;

	if (ms == 0) {
		return;
	}

	ts.tv_sec = (long)(ms / 1000U);
	ts.tv_nsec = (long)(ms % 1000U) * 1000000L;

	do {
		__asm__ __volatile__("syscall"
							 : "=a"(ret)
							 : "0"((long)SYS_NANOSLEEP), "D"(&ts),
							   "S"(&rem)
							 : "rcx", "r11", "memory");
		if (ret == -(long)SYS_EINTR) {
			/* Sleep only for the time that was left. */
			ts = rem;
		}
	} while (ret == -(long)SYS_EINTR);
}
