#pragma once
#include "fundamental/error/error.h"
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"

#include <stdbool.h>
#include <stdint.h>
#include <windows.h>

/*
 * Terminal-result helpers shared by every file operation.
 *
 * The poll simply returns the stored status, so fun_async_await(&result, 0)
 * (which polls unconditionally) is safe on a result that is already terminal.
 */
AsyncStatus file_poll_terminal(AsyncResult *result);
AsyncResult file_result_complete(void);
AsyncResult file_result_error(ErrorResult error);

/*
 * Handle lifecycle, synchronous inside the caller: an open is one CreateFileW,
 * a size query is GetFileSizeEx, a close is CloseHandle, a flush is
 * FlushFileBuffers. The public wrappers turn the returned error into a terminal
 * AsyncResult.
 */
ErrorResult file_open_handle(FileHandle *h, String path, FunFileFlags flags,
							 FileMode mode);
ErrorResult file_size_of_handle(FileHandle *h, uint64_t *size);
ErrorResult file_close_handle(FileHandle *h);
ErrorResult file_flush_handle(FileHandle *h, FileDurabilityMode mode);

/*
 * Size for a ranged read. A target the platform cannot size (a named pipe)
 * returns false and leaves *size untouched, so the read requests its full
 * capacity instead of clamping to a length it does not know.
 */
bool file_size_known(FileHandle *h, uint64_t *size);

/*
 * Internal (arch/file only) handle identity/metadata accessor. The config
 * writer uses it through an ops wrapper so FileHandle.native_handle is never
 * touched outside arch/file.
 */
typedef struct {
	uint64_t dev;
	uint64_t ino;
	uint32_t volume_serial;
	uint64_t file_index;
	uint32_t mode;
	uint32_t uid;
	uint32_t gid;
	bool has_posix_metadata;
} FileHandleIdentity;

ErrorResult file_handle_identity(FileHandle *h, FileHandleIdentity *out);

/*
 * Internal (arch/file only) handle change stamp accessor used by config's
 * in-place INI modification guard. Windows uses GetFileSizeEx plus
 * LastWriteTime and ChangeTime from GetFileInformationByHandleEx(FileBasicInfo);
 * ChangeTime may equal LastWriteTime on NTFS, so detection does not require
 * them to differ.
 */
typedef struct {
	uint64_t size;
	uint64_t mtime_sec;
	uint64_t mtime_nsec;
	uint64_t ctime_sec;
	uint64_t ctime_nsec;
} FileHandleChangeStamp;

ErrorResult file_handle_change_stamp(FileHandle *h, FileHandleChangeStamp *out);

/*
 * Internal (arch/file only) native-handle accessor for config-only platform
 * units that need handle-based platform calls without dereferencing
 * FileHandle.native_handle directly. It adds no library dependency.
 */
ErrorResult file_handle_native(FileHandle *h, intptr_t *out);

#ifdef FUN_INI_TEST_SEAMS
/* Test-only helper for directory handle identity classification. */
ErrorResult file_handle_directory_identity(const char *path,
										   FileHandleIdentity *out);
#endif
