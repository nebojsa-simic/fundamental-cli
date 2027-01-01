#include <stddef.h>

/*
 * Freestanding file-create unit.
 *
 * Creates or truncates a zero-length regular file through raw x86_64 open and
 * close syscalls so `-nostdlib -ffreestanding` builds reach the kernel directly.
 */

#define SYS_open 2
#define SYS_close 3

#define O_WRONLY 00000001
#define O_CREAT 00000100
#define O_TRUNC 00001000
#define CREATE_MODE 0644

#ifdef FUNDAMENTAL_TEST_FILE_CREATE_SEAMS
static int g_test_close_failure;

void fun_test_file_create_set_close_failure(int enabled)
{
	g_test_close_failure = enabled ? 1 : 0;
}
#endif

static inline long syscall1(long n, long a1)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1)
						 : "rcx", "r11", "memory");
	return ret;
}

static inline long syscall3(long n, long a1, long a2, long a3)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1), "S"(a2), "d"(a3)
						 : "rcx", "r11", "memory");
	return ret;
}

int fun_platform_file_create(const char *path)
{
	if (path == NULL)
		return -1;

	long fd = syscall3(SYS_open, (long)path, O_WRONLY | O_CREAT | O_TRUNC,
					   CREATE_MODE);
	if (fd < 0)
		return -1;

	long close_result = syscall1(SYS_close, fd);
#ifdef FUNDAMENTAL_TEST_FILE_CREATE_SEAMS
	if (g_test_close_failure)
		close_result = -1;
#endif
	if (close_result < 0)
		return -1;
	return 0;
}
