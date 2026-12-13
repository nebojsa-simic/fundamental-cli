#ifndef LIBRARY_ARCH_FILE_ERROR_LINUX_AMD64_H
#define LIBRARY_ARCH_FILE_ERROR_LINUX_AMD64_H

#include "fundamental/error/error.h"

/*
 * Fundamental Library - Linux x86_64 platform error translation.
 *
 * This layer is zero-libc: a failing syscall returns the negated errno, so
 * there is no errno global to read. The numbers below are the x86_64 Linux
 * errno values. They are prefixed with ARCH_ because these headers also
 * compile into hosted test units that may include <errno.h>.
 *
 * Two tables exist on purpose:
 *   file_error_from_errno()     - opening a path
 *   file_io_error_from_errno()  - an operation on an already-open descriptor
 * The second never produces a path code, so an io_uring_setup() failure with
 * EINVAL cannot be reported as an invalid path.
 */
#define ARCH_ERRNO_EPERM 1
#define ARCH_ERRNO_ENOENT 2
#define ARCH_ERRNO_EBADF 9
#define ARCH_ERRNO_EACCES 13
#define ARCH_ERRNO_ENODEV 19
#define ARCH_ERRNO_ENOTDIR 20
#define ARCH_ERRNO_EISDIR 21
#define ARCH_ERRNO_EINVAL 22
#define ARCH_ERRNO_EROFS 30
#define ARCH_ERRNO_ENAMETOOLONG 36
#define ARCH_ERRNO_ELOOP 40
#define ARCH_ERRNO_EOVERFLOW 75

/* st_mode file-type bits (Linux x86_64). */
#define ARCH_S_IFMT 0170000
#define ARCH_S_IFREG 0100000
#define ARCH_IS_REGULAR(mode) (((mode) & ARCH_S_IFMT) == ARCH_S_IFREG)

/* Translate the errno of a failed open() into a library code. */
static inline ErrorResult file_error_from_errno(long error_number,
												const char *message)
{
	switch (error_number) {
	case ARCH_ERRNO_ENOENT:
	case ARCH_ERRNO_ENOTDIR:
		return fun_error_result(ERROR_CODE_FILE_NOT_FOUND, message);
	case ARCH_ERRNO_EACCES:
	case ARCH_ERRNO_EPERM:
	case ARCH_ERRNO_EROFS:
		return fun_error_result(ERROR_CODE_PERMISSION_DENIED, message);
	case ARCH_ERRNO_EISDIR:
	case ARCH_ERRNO_ENODEV:
		return fun_error_result(ERROR_CODE_FILE_NOT_REGULAR, message);
	case ARCH_ERRNO_ELOOP:
		return fun_error_result(ERROR_CODE_PATH_INVALID, message);
	case ARCH_ERRNO_ENAMETOOLONG:
		return fun_error_result(ERROR_CODE_PATH_TOO_LONG, message);
	case ARCH_ERRNO_EOVERFLOW:
		return fun_error_result(ERROR_CODE_INTEGER_OVERFLOW, message);
	default:
		return fun_error_result(ERROR_CODE_FILE_IO_FAILED, message);
	}
}

/*
 * Translate the errno of a failed operation on an open descriptor
 * (read, write, lseek, ftruncate, msync, fsync, flock, io_uring_*).
 */
static inline ErrorResult file_io_error_from_errno(long error_number,
												   const char *message)
{
	switch (error_number) {
	case ARCH_ERRNO_EBADF:
		return fun_error_result(ERROR_CODE_FILE_NOT_OPEN, message);
	case ARCH_ERRNO_EISDIR:
	case ARCH_ERRNO_ENODEV:
		return fun_error_result(ERROR_CODE_FILE_NOT_REGULAR, message);
	case ARCH_ERRNO_EACCES:
	case ARCH_ERRNO_EPERM:
	case ARCH_ERRNO_EROFS:
		return fun_error_result(ERROR_CODE_PERMISSION_DENIED, message);
	case ARCH_ERRNO_EOVERFLOW:
		return fun_error_result(ERROR_CODE_INTEGER_OVERFLOW, message);
	default:
		return fun_error_result(ERROR_CODE_FILE_IO_FAILED, message);
	}
}

#endif /* LIBRARY_ARCH_FILE_ERROR_LINUX_AMD64_H */