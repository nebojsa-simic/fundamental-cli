#include "fileHandle.h"
#include "file_error.h"
#include "syscall_nums.h"

#include <stddef.h>

/*
 * Zero-libc platform layer: the file module reaches the kernel through raw
 * syscalls, so the struct and the wrappers are defined per translation unit
 * (see fileReadMmap.c). Keep this layout in sync with the kernel's x86_64
 * struct stat.
 */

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

AsyncStatus file_poll_terminal(AsyncResult *result)
{
	return result->status;
}

AsyncResult file_result_complete(void)
{
	return (AsyncResult){ .poll = file_poll_terminal,
						  .status = ASYNC_COMPLETED,
						  .error = ERROR_RESULT_NO_ERROR };
}

AsyncResult file_result_error(ErrorResult error)
{
	/*
	 * The status follows the error, so a successful lifecycle call reports
	 * ASYNC_COMPLETED even though it travels through the same constructor as a
	 * failure. Callers that inspect status (not just await_result) depend on
	 * this.
	 */
	return (AsyncResult){
		.poll = file_poll_terminal,
		.status = fun_error_is_ok(error) ? ASYNC_COMPLETED : ASYNC_ERROR,
		.error = error,
	};
}

static void handle_reset(FileHandle *h)
{
	h->native_handle = -1;
	h->is_open = false;
	h->flags = (FunFileFlags)0;
	h->mode = FILE_MODE_AUTO;
	h->ring_owns_native = false;
	h->adaptive.iops_ema = 0;
	h->adaptive.bytes_ema = 0;
	h->adaptive.last_op_ns = 0;
}

ErrorResult file_open_handle(FileHandle *h, String path, FunFileFlags flags,
							 FileMode mode)
{
	if (!h || !path)
		return ERROR_RESULT_NULL_POINTER;

	if (h->is_open)
		return ERROR_RESULT_FILE_INVALID_ARGUMENT;

	bool reading = (flags & FUN_FILE_READ) != 0;
	bool writing = (flags & FUN_FILE_WRITE) != 0;
	if (!reading && !writing)
		return ERROR_RESULT_FILE_INVALID_ARGUMENT;
	if (((flags & FUN_FILE_APPEND) || (flags & FUN_FILE_TRUNCATE)) && !writing)
		return ERROR_RESULT_FILE_INVALID_ARGUMENT;

	int open_flags = writing ? (O_RDWR) : (O_RDONLY);
	if (writing && !(flags & FUN_FILE_REQUIRE_EXISTING))
		open_flags |= O_CREAT;
	if (flags & FUN_FILE_APPEND)
		open_flags |= O_APPEND;
	if (flags & FUN_FILE_TRUNCATE)
		open_flags |= O_TRUNC;
	/* A FIFO must not block the open; no effect on regular files. */
	open_flags |= O_NONBLOCK;
	/* Do not leak the descriptor into a child the caller spawns. */
	open_flags |= O_CLOEXEC;
	if (!(flags & FUN_FILE_FOLLOW_LINKS))
		open_flags |= O_NOFOLLOW;

	int fd = (int)syscall3(SYS_open, (long)path, open_flags, 0644);
	if (fd < 0)
		return file_error_from_errno(-fd, "Failed to open file");

	if (!(flags & FUN_FILE_FOLLOW_LINKS)) {
		struct stat file_stat;
		long stat_result = syscall2(SYS_fstat, fd, (long)&file_stat);
		if (stat_result < 0) {
			syscall1(SYS_close, fd);
			return file_io_error_from_errno(-stat_result,
											"Failed to stat file");
		}
		if (!ARCH_IS_REGULAR(file_stat.st_mode)) {
			syscall1(SYS_close, fd);
			return ERROR_RESULT_FILE_NOT_REGULAR;
		}
	}

	handle_reset(h);
	h->native_handle = fd;
	h->is_open = true;
	h->flags = flags;
	h->mode = mode;
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult file_size_of_handle(FileHandle *h, uint64_t *size)
{
	if (!h || !size)
		return ERROR_RESULT_NULL_POINTER;
	if (!h->is_open)
		return ERROR_RESULT_FILE_NOT_OPEN;

	struct stat file_stat;
	long stat_result =
		syscall2(SYS_fstat, (long)h->native_handle, (long)&file_stat);
	if (stat_result < 0)
		return file_io_error_from_errno(-stat_result, "Failed to stat file");
	if (!ARCH_IS_REGULAR(file_stat.st_mode))
		return ERROR_RESULT_FILE_NOT_REGULAR;

	*size = (uint64_t)file_stat.st_size;
	return ERROR_RESULT_NO_ERROR;
}

bool file_size_known(FileHandle *h, uint64_t *size)
{
	if (!h || !h->is_open || !size)
		return false;

	struct stat file_stat;
	long stat_result =
		syscall2(SYS_fstat, (long)h->native_handle, (long)&file_stat);
	if (stat_result < 0 || !ARCH_IS_REGULAR(file_stat.st_mode))
		return false;

	*size = (uint64_t)file_stat.st_size;
	return true;
}

ErrorResult file_handle_identity(FileHandle *h, FileHandleIdentity *out)
{
	if (!h || !out)
		return ERROR_RESULT_NULL_POINTER;
	if (!h->is_open)
		return ERROR_RESULT_FILE_NOT_OPEN;

	struct stat file_stat;
	long stat_result =
		syscall2(SYS_fstat, (long)h->native_handle, (long)&file_stat);
	if (stat_result < 0)
		return file_io_error_from_errno(-stat_result, "Failed to stat file");
	if (!ARCH_IS_REGULAR(file_stat.st_mode))
		return ERROR_RESULT_FILE_NOT_REGULAR;

	*out = (FileHandleIdentity){ 0 };
	out->dev = (uint64_t)file_stat.st_dev;
	out->ino = (uint64_t)file_stat.st_ino;
	out->mode = (uint32_t)(file_stat.st_mode & 07777u);
	out->uid = (uint32_t)file_stat.st_uid;
	out->gid = (uint32_t)file_stat.st_gid;
	out->has_posix_metadata = true;
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult file_handle_change_stamp(FileHandle *h, FileHandleChangeStamp *out)
{
	if (!h || !out)
		return ERROR_RESULT_NULL_POINTER;
	if (!h->is_open)
		return ERROR_RESULT_FILE_NOT_OPEN;

	struct stat file_stat;
	long stat_result =
		syscall2(SYS_fstat, (long)h->native_handle, (long)&file_stat);
	if (stat_result < 0)
		return file_io_error_from_errno(-stat_result, "Failed to stat file");
	if (!ARCH_IS_REGULAR(file_stat.st_mode))
		return ERROR_RESULT_FILE_NOT_REGULAR;

	*out = (FileHandleChangeStamp){ 0 };
	out->size = (uint64_t)file_stat.st_size;
	out->mtime_sec = (uint64_t)file_stat.st_mtime;
	out->mtime_nsec = (uint64_t)file_stat.st_mtime_nsec;
	out->ctime_sec = (uint64_t)file_stat.st_ctime;
	out->ctime_nsec = (uint64_t)file_stat.st_ctime_nsec;
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult file_close_handle(FileHandle *h)
{
	if (!h)
		return ERROR_RESULT_NULL_POINTER;
	if (!h->is_open)
		return ERROR_RESULT_FILE_NOT_OPEN;

	long close_result = syscall1(SYS_close, (long)h->native_handle);
	handle_reset(h);
	if (close_result < 0)
		return file_io_error_from_errno(-close_result, "Failed to close file");
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult file_flush_handle(FileHandle *h, FileDurabilityMode mode)
{
	if (!h)
		return ERROR_RESULT_NULL_POINTER;
	if (!h->is_open)
		return ERROR_RESULT_FILE_NOT_OPEN;
	if (mode == FILE_DURABILITY_ASYNC)
		return ERROR_RESULT_NO_ERROR;
	if (!(h->flags & FUN_FILE_WRITE))
		return ERROR_RESULT_FILE_INVALID_ARGUMENT;

	long sync_result = syscall1(SYS_fsync, (long)h->native_handle);
	if (sync_result < 0)
		return file_io_error_from_errno(-sync_result, "fsync failed");
	return ERROR_RESULT_NO_ERROR;
}

AsyncResult fun_file_open(FileHandle *h, String path, FunFileFlags flags,
						  FileMode mode)
{
	return file_result_error(file_open_handle(h, path, flags, mode));
}

AsyncResult fun_file_size_of(FileHandle *h, uint64_t *size)
{
	return file_result_error(file_size_of_handle(h, size));
}

AsyncResult fun_file_flush(FileHandle *h, FileDurabilityMode mode)
{
	return file_result_error(file_flush_handle(h, mode));
}

AsyncResult fun_file_close(FileHandle *h)
{
	return file_result_error(file_close_handle(h));
}
