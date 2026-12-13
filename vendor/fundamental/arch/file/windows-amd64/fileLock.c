#include <windows.h>
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"
#include "fundamental/error/error.h"
#include "file_error.h"

#define FILE_LOCK_TIMEOUT_MS 5000
#define FILE_LOCK_RETRY_INTERVAL_MS 100

ErrorResult fun_file_lock_with_timeout(String filePath, uint32_t timeout_ms,
									   FileLockHandle *outLockHandle)
{
	if (!filePath || !outLockHandle) {
		return ERROR_RESULT_NULL_POINTER;
	}

	// Convert UTF8 path to wide string for Windows
	wchar_t wide_path[MAX_PATH];
	int converted =
		MultiByteToWideChar(CP_UTF8, 0, filePath, -1, wide_path, MAX_PATH);
	if (converted == 0) {
		return file_error_from_win32(GetLastError(),
									 "Failed to convert file path");
	}

	ULONGLONG start_ms = GetTickCount64();

	for (;;) {
		HANDLE file_handle = CreateFileW(
			wide_path,
			GENERIC_READ | GENERIC_WRITE, // Request access to the file
			0, // No sharing - exclusive access
			NULL, // Security attributes
			OPEN_EXISTING, // Open existing file only
			FILE_ATTRIBUTE_NORMAL, // File attributes
			NULL // Template file
		);

		if (file_handle != INVALID_HANDLE_VALUE) {
			// Store the handle in the lock handle for later unlock
			outLockHandle->state = (void *)file_handle;
			return ERROR_RESULT_NO_ERROR;
		}

		DWORD error = GetLastError();
		if (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION) {
			return file_open_error_win32_code(error, filePath,
											  "Failed to acquire file lock");
		}

		if (GetTickCount64() - start_ms >= timeout_ms) {
			return ERROR_RESULT_LOCK_TIMEOUT;
		}

		Sleep(FILE_LOCK_RETRY_INTERVAL_MS);
	}
}

ErrorResult fun_lock_file(String filePath, FileLockHandle *outLockHandle)
{
	return fun_file_lock_with_timeout(filePath, FILE_LOCK_TIMEOUT_MS,
									  outLockHandle);
}

ErrorResult fun_unlock_file(FileLockHandle lockHandle)
{
	if (!lockHandle.state) {
		return ERROR_RESULT_NULL_POINTER;
	}

	HANDLE file_handle = (HANDLE)lockHandle.state;
	BOOL result = CloseHandle(file_handle);

	if (!result) {
		DWORD error = GetLastError();
		return file_io_error_from_win32(error, "Failed to release file lock");
	}

	return ERROR_RESULT_NO_ERROR;
}