#include "fileHandle.h"
#include "file_error.h"

#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN10_NI

#include "ring_shared.h"

RingShared file_ring_read_context = { 0 };
RingShared file_ring_write_context = { 0 };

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

static inline bool file_handle_wide_path(String path, wchar_t *buffer,
										 size_t capacity)
{
	if (!path || !buffer || capacity == 0)
		return false;

	int converted =
		MultiByteToWideChar(CP_UTF8, 0, path, -1, buffer, (int)capacity);
	/* On failure the caller reports GetLastError() (for an over-long path
	   MultiByteToWideChar sets ERROR_INSUFFICIENT_BUFFER). */
	return converted != 0;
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

	/* The mmap strategy maps a write handle read/write, so a write open asks
	   for both; an append handle adds FILE_APPEND_DATA, which makes the ring's
	   offset -1 an atomic append at the end of the file. */
	DWORD access = 0;
	if (reading)
		access |= GENERIC_READ;
	if (writing)
		access |= GENERIC_READ | GENERIC_WRITE;
	if (flags & FUN_FILE_APPEND)
		access |= FILE_APPEND_DATA;

	DWORD creation;
	if (!writing)
		creation = OPEN_EXISTING; /* a read open never creates */
	else if (flags & FUN_FILE_REQUIRE_EXISTING)
		creation = OPEN_EXISTING;
	else
		creation = OPEN_ALWAYS;

	DWORD attributes = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED;
	if (!(flags & FUN_FILE_FOLLOW_LINKS))
		attributes |= FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS;

	wchar_t wide_path[MAX_PATH];
	if (!file_handle_wide_path(path, wide_path, MAX_PATH))
		return file_error_from_win32(GetLastError(), "Path conversion failed");

	HANDLE native =
		CreateFileW(wide_path, access,
					FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
					NULL, creation, attributes, NULL);
	if (native == INVALID_HANDLE_VALUE) {
		DWORD error = GetLastError();
		return file_open_error_win32_code(error, path, "Failed to open file");
	}

	/* Classify the opened object before touching it: a refused symlink must not
	   be truncated, and a directory is not a file. */
	if (!(flags & FUN_FILE_FOLLOW_LINKS)) {
		FILE_ATTRIBUTE_TAG_INFO tag = { 0 };
		if (!GetFileInformationByHandleEx(native, FileAttributeTagInfo, &tag,
										  sizeof tag)) {
			ErrorResult probe = file_io_error_from_win32(
				GetLastError(), "Failed to query file attributes");
			CloseHandle(native);
			return probe;
		}
		if (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
			CloseHandle(native);
			return ERROR_RESULT_PATH_INVALID;
		}
		if ((tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
			GetFileType(native) != FILE_TYPE_DISK) {
			CloseHandle(native);
			return ERROR_RESULT_FILE_NOT_REGULAR;
		}
	}

	/* TRUNCATE is applied through the handle, after the policy checks, so a
	   refused open never empties the target. */
	if (flags & FUN_FILE_TRUNCATE) {
		LARGE_INTEGER zero;
		zero.QuadPart = 0;
		if (!SetFilePointerEx(native, zero, NULL, FILE_BEGIN) ||
			!SetEndOfFile(native)) {
			ErrorResult truncate_error = file_io_error_from_win32(
				GetLastError(), "Failed to truncate file");
			CloseHandle(native);
			return truncate_error;
		}
	}

	handle_reset(h);
	h->native_handle = (intptr_t)native;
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

	HANDLE native = (HANDLE)h->native_handle;
	if (GetFileType(native) != FILE_TYPE_DISK)
		return ERROR_RESULT_FILE_NOT_REGULAR;

	LARGE_INTEGER file_size;
	if (!GetFileSizeEx(native, &file_size))
		return file_io_error_from_win32(GetLastError(),
										"Failed to get file size");
	*size = (uint64_t)file_size.QuadPart;
	return ERROR_RESULT_NO_ERROR;
}

bool file_size_known(FileHandle *h, uint64_t *size)
{
	if (!h || !h->is_open || !size)
		return false;

	HANDLE native = (HANDLE)h->native_handle;
	if (GetFileType(native) != FILE_TYPE_DISK)
		return false;

	LARGE_INTEGER file_size;
	if (!GetFileSizeEx(native, &file_size))
		return false;
	*size = (uint64_t)file_size.QuadPart;
	return true;
}

ErrorResult file_handle_identity(FileHandle *h, FileHandleIdentity *out)
{
	if (!h || !out)
		return ERROR_RESULT_NULL_POINTER;
	if (!h->is_open)
		return ERROR_RESULT_FILE_NOT_OPEN;

	HANDLE native = (HANDLE)h->native_handle;
	if (GetFileType(native) != FILE_TYPE_DISK)
		return ERROR_RESULT_FILE_NOT_REGULAR;

	BY_HANDLE_FILE_INFORMATION info;
	if (!GetFileInformationByHandle(native, &info))
		return file_io_error_from_win32(GetLastError(),
										"Failed to query file information");
	if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		return ERROR_RESULT_FILE_NOT_REGULAR;

	*out = (FileHandleIdentity){ 0 };
	out->volume_serial = (uint32_t)info.dwVolumeSerialNumber;
	out->file_index = ((uint64_t)info.nFileIndexHigh << 32) |
					  (uint64_t)info.nFileIndexLow;
	out->has_posix_metadata = false;
	return ERROR_RESULT_NO_ERROR;
}

static void file_handle_split_filetime(uint64_t ticks, uint64_t *sec,
									   uint64_t *nsec)
{
	*sec = ticks / 10000000ull;
	*nsec = (ticks % 10000000ull) * 100ull;
}

ErrorResult file_handle_change_stamp(FileHandle *h, FileHandleChangeStamp *out)
{
	if (!h || !out)
		return ERROR_RESULT_NULL_POINTER;
	if (!h->is_open)
		return ERROR_RESULT_FILE_NOT_OPEN;

	HANDLE native = (HANDLE)h->native_handle;
	if (GetFileType(native) != FILE_TYPE_DISK)
		return ERROR_RESULT_FILE_NOT_REGULAR;

	LARGE_INTEGER file_size;
	if (!GetFileSizeEx(native, &file_size))
		return file_io_error_from_win32(GetLastError(),
										"Failed to get file size");

	FILE_BASIC_INFO basic;
	if (!GetFileInformationByHandleEx(native, FileBasicInfo, &basic,
									  sizeof(basic)))
		return file_io_error_from_win32(GetLastError(),
										"Failed to query file information");

	*out = (FileHandleChangeStamp){ 0 };
	out->size = (uint64_t)file_size.QuadPart;
	uint64_t mtime_ticks = (uint64_t)basic.LastWriteTime.QuadPart;
	uint64_t ctime_ticks = (uint64_t)basic.ChangeTime.QuadPart;
	file_handle_split_filetime(mtime_ticks, &out->mtime_sec, &out->mtime_nsec);
	file_handle_split_filetime(ctime_ticks, &out->ctime_sec, &out->ctime_nsec);
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult file_handle_native(FileHandle *h, intptr_t *out)
{
	if (!h || !out)
		return ERROR_RESULT_NULL_POINTER;
	if (!h->is_open)
		return ERROR_RESULT_FILE_NOT_OPEN;
	*out = h->native_handle;
	return ERROR_RESULT_NO_ERROR;
}

#ifdef FUN_INI_TEST_SEAMS
ErrorResult file_handle_directory_identity(const char *path,
										   FileHandleIdentity *out)
{
	if (!path || !out)
		return ERROR_RESULT_NULL_POINTER;
	wchar_t wide_path[MAX_PATH];
	if (!file_handle_wide_path(path, wide_path, MAX_PATH))
		return file_error_from_win32(GetLastError(), "Path conversion failed");
	HANDLE native =
		CreateFileW(wide_path, FILE_READ_ATTRIBUTES,
					FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
					NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
	if (native == INVALID_HANDLE_VALUE)
		return file_open_error_win32_code(GetLastError(), path,
										  "Failed to open directory handle");
	FileHandle handle = { 0 };
	handle.is_open = true;
	handle.native_handle = (intptr_t)native;
	ErrorResult err = file_handle_identity(&handle, out);
	CloseHandle(native);
	return err;
}
#endif

ErrorResult file_close_handle(FileHandle *h)
{
	if (!h)
		return ERROR_RESULT_NULL_POINTER;
	if (!h->is_open)
		return ERROR_RESULT_FILE_NOT_OPEN;

	/* Settle deferred work first: a cancelled ring transfer may still reference
	   this handle, and closing under it would let the OS touch a dead handle. */
	ring_shared_settle(&file_ring_read_context);
	ring_shared_settle(&file_ring_write_context);
	if (ring_shared_references(&file_ring_read_context, h) ||
		ring_shared_references(&file_ring_write_context, h))
		return ERROR_RESULT_FILE_IO_FAILED;

	/* A deferred request that owns the native has already closed it (or will,
	   when its record is drained): resetting is all that is left. Closing here
	   would close the same value twice. */
	if (h->ring_owns_native) {
		handle_reset(h);
		return ERROR_RESULT_NO_ERROR;
	}

	HANDLE native = (HANDLE)h->native_handle;
	handle_reset(h);
	if (!CloseHandle(native))
		return file_io_error_from_win32(GetLastError(), "Failed to close file");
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

	if (!FlushFileBuffers((HANDLE)h->native_handle))
		return file_io_error_from_win32(GetLastError(),
										"FlushFileBuffers failed");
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
