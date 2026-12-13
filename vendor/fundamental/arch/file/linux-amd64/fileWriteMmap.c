#include "fileWrite.h"
#include "fileAdaptive.h"
#include "file_error.h"
#include "fileHandle.h"
#include "syscall_nums.h"
#include "page_size.h"

#include <stddef.h>
#include <stdint.h>

typedef long off_t;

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

static inline long syscall2(long n, long a1, long a2)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1), "S"(a2)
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

static inline void *sys_mmap(void *addr, size_t length, int prot, int flags,
							 int fd, off_t offset)
{
	return (void *)syscall6(SYS_mmap, (long)addr, (long)length, prot, flags, fd,
							offset);
}

static inline int sys_munmap(void *addr, size_t length)
{
	return (int)syscall2(SYS_munmap, (long)addr, (long)length);
}

static inline int sys_ftruncate(int fd, off_t length)
{
	return (int)syscall2(SYS_ftruncate, fd, (long)length);
}

AsyncStatus poll_mmap_write(AsyncResult *result)
{
	MMapWriteState *state = (MMapWriteState *)result->state;
	FileHandle *handle = state->handle;
	uint64_t bytes = state->length;
	AsyncStatus final_status = ASYNC_COMPLETED;

	if (!state->file_extended) {
		struct stat file_stat;
		long stat_result =
			syscall2(SYS_fstat, state->file_descriptor, (long)&file_stat);
		if (stat_result < 0) {
			result->error = file_io_error_from_errno(-stat_result,
													 "Failed to get file size");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}

		state->original_file_size = (uint64_t)file_stat.st_size;
		if (handle->flags & FUN_FILE_APPEND)
			state->offset = state->original_file_size;

		if (state->offset > UINT64_MAX - state->length) {
			result->error = ERROR_RESULT_INTEGER_OVERFLOW;
			final_status = ASYNC_ERROR;
			goto cleanup;
		}
		uint64_t required_size = state->offset + state->length;

		if (required_size > state->original_file_size) {
			long truncate_result =
				sys_ftruncate(state->file_descriptor, (off_t)required_size);
			if (truncate_result < 0) {
				result->error = file_io_error_from_errno(
					-truncate_result, "Failed to extend file");
				final_status = ASYNC_ERROR;
				goto cleanup;
			}
		}
		state->file_extended = true;
		return ASYNC_PENDING;
	}

	if (!state->mmap_valid) {
		uint64_t granularity = get_page_size();
		state->adjusted_offset = (state->offset / granularity) * granularity;
		uint64_t intra_page_offset = state->offset - state->adjusted_offset;

		if (state->length > UINT64_MAX - intra_page_offset) {
			result->error = ERROR_RESULT_INTEGER_OVERFLOW;
			final_status = ASYNC_ERROR;
			goto cleanup;
		}
		uint64_t view_size = state->length + intra_page_offset;

		void *mapped = sys_mmap(NULL, view_size, PROT_READ | PROT_WRITE,
								MAP_SHARED, state->file_descriptor,
								(off_t)state->adjusted_offset);
		if ((long)mapped < 0 && (long)mapped >= -4095) {
			result->error = fun_error_result(ERROR_CODE_FILE_IO_FAILED,
											 "Failed to mmap file for write");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}
		state->mapped_address = mapped;
		state->mmap_valid = true;
		return ASYNC_PENDING;
	}

	uint64_t actual_offset = state->offset - state->adjusted_offset;
	void *write_location = (char *)state->mapped_address + actual_offset;
	fun_memory_copy((Memory)state->src, write_location, state->length);

cleanup:
	if (state->mmap_valid) {
		uint64_t view_size =
			state->length + (state->offset - state->adjusted_offset);
		sys_munmap(state->mapped_address, view_size);
	}
	fun_memory_free((Memory *)&state);
	if (final_status == ASYNC_COMPLETED)
		file_adaptive_update(&handle->adaptive, bytes);
	return final_status;
}
