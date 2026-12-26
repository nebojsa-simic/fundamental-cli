#ifndef LIBRARY_ARCH_MEMORY_ERROR_WINDOWS_AMD64_H
#define LIBRARY_ARCH_MEMORY_ERROR_WINDOWS_AMD64_H

#include <windows.h>

#include "fundamental/error/error.h"

/* Translate a GetLastError() value from a memory operation. */
static inline ErrorResult memory_error_from_win32(DWORD code,
												  const char *message)
{
	switch (code) {
	case ERROR_NOT_ENOUGH_MEMORY:
	case ERROR_OUTOFMEMORY:
		return fun_error_result(ERROR_CODE_MEMORY_ALLOCATION_FAILED, message);
	case ERROR_INVALID_PARAMETER:
		return fun_error_result(ERROR_CODE_INVALID_ARGUMENT, message);
	case ERROR_ARITHMETIC_OVERFLOW:
		return fun_error_result(ERROR_CODE_INTEGER_OVERFLOW, message);
	default:
		return fun_error_result(ERROR_CODE_MEMORY_OPERATION_FAILED, message);
	}
}

#endif /* LIBRARY_ARCH_MEMORY_ERROR_WINDOWS_AMD64_H */
