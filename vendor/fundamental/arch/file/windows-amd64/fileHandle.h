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
