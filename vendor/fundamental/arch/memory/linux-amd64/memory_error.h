#ifndef LIBRARY_ARCH_MEMORY_ERROR_LINUX_AMD64_H
#define LIBRARY_ARCH_MEMORY_ERROR_LINUX_AMD64_H

#include "fundamental/error/error.h"

/*
 * Fundamental Library - Linux x86_64 memory error translation.
 *
 * This layer is zero-libc: a failing syscall returns the negated errno, so
 * there is no errno global to read. The numbers below are the x86_64 Linux
 * errno values. They use distinct ARCH_MEM_ERRNO_* names so this header can
 * be included alongside file_error.h and hosted <errno.h> in any order.
 */
#define ARCH_MEM_ERRNO_ENOMEM 12
#define ARCH_MEM_ERRNO_EINVAL 22
#define ARCH_MEM_ERRNO_EOVERFLOW 75

/* Translate the errno of a failed memory operation into a library code. */
static inline ErrorResult memory_error_from_errno(long error_number,
												  const char *message)
{
	switch (error_number) {
	case ARCH_MEM_ERRNO_ENOMEM:
		return fun_error_result(ERROR_CODE_MEMORY_ALLOCATION_FAILED, message);
	case ARCH_MEM_ERRNO_EINVAL:
		return fun_error_result(ERROR_CODE_INVALID_ARGUMENT, message);
	case ARCH_MEM_ERRNO_EOVERFLOW:
		return fun_error_result(ERROR_CODE_INTEGER_OVERFLOW, message);
	default:
		return fun_error_result(ERROR_CODE_MEMORY_OPERATION_FAILED, message);
	}
}

#endif /* LIBRARY_ARCH_MEMORY_ERROR_LINUX_AMD64_H */
