#pragma once
#include "fundamental/error/error.h"
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"

#include <stdbool.h>
#include <stdint.h>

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
 * Handle lifecycle, synchronous inside the caller: an open is one syscall, a
 * size query is fstat, a close is close, a flush is fsync. The public wrappers
 * turn the returned error into a terminal AsyncResult.
 */
ErrorResult file_open_handle(FileHandle *h, String path, FunFileFlags flags,
							 FileMode mode);
ErrorResult file_size_of_handle(FileHandle *h, uint64_t *size);
ErrorResult file_close_handle(FileHandle *h);
ErrorResult file_flush_handle(FileHandle *h, FileDurabilityMode mode);

/*
 * Size for a ranged read. A target without a reportable length (FIFO, device)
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
 * in-place INI modification guard. Linux uses raw fstat on the open fd
 * (st_size, st_mtime/st_mtime_nsec, st_ctime/st_ctime_nsec).
 */
typedef struct {
	uint64_t size;
	uint64_t mtime_sec;
	uint64_t mtime_nsec;
	uint64_t ctime_sec;
	uint64_t ctime_nsec;
} FileHandleChangeStamp;

ErrorResult file_handle_change_stamp(FileHandle *h, FileHandleChangeStamp *out);
