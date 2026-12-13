#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Freestanding file-size probe.
 *
 * This unit is linked into `-nostdlib -ffreestanding` demos (batch-renamer), so
 * it must reach the kernel directly. `stat()` is a libc symbol and made that
 * link fail; the same raw syscall the directory unit already uses is the
 * replacement.
 */

#define SYS_stat 4

#define S_IFMT 0170000
#define S_IFDIR 0040000
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)

/* x86_64 `struct stat` layout (keep in sync with directory.c). */
struct stat_t {
	unsigned long st_dev;
	unsigned long st_ino;
	unsigned long st_nlink;
	unsigned int st_mode;
	unsigned int st_uid;
	unsigned int st_gid;
	unsigned long st_rdev;
	long st_size;
	long st_blksize;
	long st_blocks;
	unsigned long st_atime;
	unsigned long st_atime_nsec;
	unsigned long st_mtime;
	unsigned long st_mtime_nsec;
	unsigned long st_ctime;
	unsigned long st_ctime_nsec;
	unsigned long __pad[3];
};

static inline long syscall2(long n, long a1, long a2)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1), "S"(a2)
						 : "rcx", "r11", "memory");
	return ret;
}

bool fun_platform_file_size(const char *path, uint64_t *size)
{
	if (path == NULL || size == NULL)
		return false;

	struct stat_t st;
	long result = syscall2(SYS_stat, (long)path, (long)&st);
	if (result < 0)
		return false;

	if (S_ISDIR(st.st_mode))
		return false;

	*size = (uint64_t)st.st_size;
	return true;
}
