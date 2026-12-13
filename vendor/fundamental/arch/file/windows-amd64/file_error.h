#ifndef LIBRARY_ARCH_FILE_ERROR_WINDOWS_AMD64_H
#define LIBRARY_ARCH_FILE_ERROR_WINDOWS_AMD64_H

#include <windows.h>

#include "fundamental/error/error.h"

/*
 * Fundamental Library - Windows platform error translation.
 *
 * Two tables exist on purpose:
 *   file_error_from_win32()     - opening (or probing) a path
 *   file_io_error_from_win32()  - an operation on an already-open handle
 * The second never produces a path code, so an unwrapped IoRing HRESULT cannot
 * be reported as a missing path.
 */

/* Translate a GetLastError() value from a path operation. */
static inline ErrorResult file_error_from_win32(DWORD code, const char *message)
{
	switch (code) {
	case ERROR_FILE_NOT_FOUND:
	case ERROR_PATH_NOT_FOUND:
		return fun_error_result(ERROR_CODE_FILE_NOT_FOUND, message);
	case ERROR_ACCESS_DENIED:
	case ERROR_WRITE_PROTECT:
		return fun_error_result(ERROR_CODE_PERMISSION_DENIED, message);
	case ERROR_DIRECTORY:
		return fun_error_result(ERROR_CODE_FILE_NOT_REGULAR, message);
	case ERROR_FILENAME_EXCED_RANGE:
		return fun_error_result(ERROR_CODE_PATH_TOO_LONG, message);
	case ERROR_INVALID_HANDLE:
		return fun_error_result(ERROR_CODE_FILE_NOT_OPEN, message);
	case ERROR_HANDLE_EOF:
		return fun_error_result(ERROR_CODE_FILE_EOF, message);
	default:
		return fun_error_result(ERROR_CODE_FILE_IO_FAILED, message);
	}
}

/* Translate a GetLastError() value from an operation on an open handle. */
static inline ErrorResult file_io_error_from_win32(DWORD code,
												   const char *message)
{
	switch (code) {
	case ERROR_INVALID_HANDLE:
		return fun_error_result(ERROR_CODE_FILE_NOT_OPEN, message);
	case ERROR_HANDLE_EOF:
		return fun_error_result(ERROR_CODE_FILE_EOF, message);
	case ERROR_DIRECTORY:
		return fun_error_result(ERROR_CODE_FILE_NOT_REGULAR, message);
	case ERROR_ACCESS_DENIED:
	case ERROR_WRITE_PROTECT:
		return fun_error_result(ERROR_CODE_PERMISSION_DENIED, message);
	default:
		return fun_error_result(ERROR_CODE_FILE_IO_FAILED, message);
	}
}

/*
 * Translate a failed CreateFileW()/CreateFile() on utf8_path with an already
 * captured error code. A denied open is re-examined against the file
 * attributes so a directory is reported as not regular instead of permission
 * denied. The attribute probe is classification-only: if the path cannot be
 * converted (for example, longer than MAX_PATH) the captured code is reported
 * unchanged.
 */
static inline ErrorResult file_open_error_win32_code(DWORD code,
													 const char *utf8_path,
													 const char *message)
{
	if (utf8_path && (code == ERROR_ACCESS_DENIED || code == ERROR_DIRECTORY)) {
		wchar_t wide_path[MAX_PATH];
		if (MultiByteToWideChar(CP_UTF8, 0, utf8_path, -1, wide_path,
								MAX_PATH) > 0) {
			DWORD attributes = GetFileAttributesW(wide_path);
			if (attributes != INVALID_FILE_ATTRIBUTES &&
				(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
				return fun_error_result(ERROR_CODE_FILE_NOT_REGULAR, message);
			}
		}
	}

	return file_error_from_win32(code, message);
}

/* Translate a failed CreateFileW()/CreateFile() on utf8_path. */
static inline ErrorResult file_open_error_win32(const char *utf8_path,
												const char *message)
{
	return file_open_error_win32_code(GetLastError(), utf8_path, message);
}

/* Translate an HRESULT returned by an IoRing or Win32 wrapper. */
static inline ErrorResult file_error_from_hresult(HRESULT hr,
												  const char *message)
{
	if (SUCCEEDED(hr))
		return ERROR_RESULT_NO_ERROR;

	if (HRESULT_FACILITY(hr) == FACILITY_WIN32)
		return file_io_error_from_win32((DWORD)HRESULT_CODE(hr), message);

	return fun_error_result(ERROR_CODE_FILE_IO_FAILED, message);
}

#endif /* LIBRARY_ARCH_FILE_ERROR_WINDOWS_AMD64_H */