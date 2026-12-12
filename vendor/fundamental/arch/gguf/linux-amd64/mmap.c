/*
 * GGUF mmap backend for Linux.
 *
 * Uses the kernel syscall interface directly so the reader links into
 * -nostdlib -ffreestanding binaries (demos/gpt-demo) without libc.
 */

#include <stddef.h>
#include <stdint.h>

#define SYS_open 2
#define SYS_close 3
#define SYS_fstat 5
#define SYS_mmap 9
#define SYS_munmap 11

#define O_RDONLY 0
#define PROT_READ 0x1
#define MAP_PRIVATE 0x2

struct stat {
	unsigned long st_dev;
	unsigned long st_ino;
	unsigned long st_nlink;
	unsigned int st_mode;
	unsigned int st_uid;
	unsigned int st_gid;
	unsigned long st_rdev;
	unsigned long st_size;
	unsigned long st_blksize;
	unsigned long st_blocks;
	unsigned long st_atime;
	unsigned long st_atime_nsec;
	unsigned long st_mtime;
	unsigned long st_mtime_nsec;
	unsigned long st_ctime;
	unsigned long st_ctime_nsec;
	unsigned long __unused[3];
};

static inline long syscall1(long n, long a1)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1)
						 : "rcx", "r11", "memory");
	return ret;
}

static inline long syscall2(long n, long a1, long a2)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1), "S"(a2)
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

static inline long syscall6(long n, long a1, long a2, long a3, long a4, long a5,
							long a6)
{
	long ret;
	register long r10 __asm__("r10") = a4;
	register long r8 __asm__("r8") = a5;
	register long r9 __asm__("r9") = a6;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8),
						   "r"(r9)
						 : "rcx", "r11", "memory");
	return ret;
}

void *_gguf_platform_open(const char *path, uint64_t *out_size,
						  void *handles[2])
{
	long fd = syscall3(SYS_open, (long)path, O_RDONLY, 0);
	if (fd < 0)
		return NULL;

	struct stat st;
	if (syscall2(SYS_fstat, fd, (long)&st) < 0) {
		syscall1(SYS_close, fd);
		return NULL;
	}
	*out_size = (uint64_t)st.st_size;

	void *view = (void *)syscall6(SYS_mmap, 0, (long)*out_size, PROT_READ,
								  MAP_PRIVATE, fd, 0);
	/* The kernel returns -errno for any failure, not just -EPERM. */
	if ((long)view < 0 && (long)view >= -4095) {
		syscall1(SYS_close, fd);
		return NULL;
	}

	/* Descriptor 0 is valid, so store fd + 1 and decode on close. */
	handles[0] = (void *)(uintptr_t)(fd + 1);
	handles[1] = view;
	return view;
}

void _gguf_platform_close(void *data, uint64_t mapped_size, void *handles[2])
{
	if (data != NULL && handles[1] != NULL)
		syscall2(SYS_munmap, (long)data, (long)mapped_size);
	if (handles[0] != NULL)
		syscall1(SYS_close, (long)(uintptr_t)handles[0] - 1);
}
