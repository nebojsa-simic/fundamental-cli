#pragma once
#include "../error/error.h"
#include "../async/async.h"
#include "../file/file.h"

/*
 * State for a stream over a caller-owned file handle.
 *
 * The handle is not owned by the stream: fun_stream_from_file() stores the
 * pointer, and no stream operation opens, closes, flushes or sizes it. The
 * offset is the next byte to read; fun_stream_from_file() resets it to zero and
 * a caller may set it before the first read to resume mid-file.
 */
typedef struct FunFileStreamState {
	FileHandle *handle; // Caller-owned handle; never closed by the stream
	uint64_t offset; // Next byte to read
} FunFileStreamState;

/*
 * State for a stream over a caller-owned memory buffer.
 *
 * data/length are the whole buffer and are not modified by the stream. offset
 * is the next byte to deliver; fun_stream_from_memory() resets it to zero.
 */
typedef struct FunMemoryStreamState {
	const void *data; // Caller-owned buffer; NULL is valid when length is 0
	size_t length; // Buffer length in bytes
	size_t offset; // Next byte to deliver
} FunMemoryStreamState;

/*
 * Provider operations behind a FunStream.
 *
 * read() receives the provider state, the caller buffer, its capacity, a byte
 * count out-parameter and an error out-parameter. It writes *got on success and
 * sets *error when it returns ASYNC_ERROR. The file and memory providers always
 * return a terminal status, so awaiting their result never blocks; the status
 * type keeps room for a future provider that returns ASYNC_PENDING.
 *
 * close() releases whatever the provider owns. Both current providers own no
 * resources, so their close is a no-op; the slot exists for future providers.
 */
typedef struct {
	AsyncStatus (*read)(void *state, void *dest, size_t capacity, size_t *got,
						ErrorResult *error);
	AsyncStatus (*close)(void *state);
} FunStreamVTable;

/* A pull-based stream: a vtable plus the provider state it dispatches on. */
typedef struct {
	const FunStreamVTable *vtable;
	void *state;
} FunStream;

/*
 * Construct a file-backed stream over an open handle.
 *
 * Zeroes state->offset and points out at the file provider. The handle stays
 * caller-owned: close it with fun_file_close() once the stream is done, and set
 * state->offset before the first read to resume mid-file. A NULL state, handle
 * or out is ERROR_CODE_NULL_POINTER; a handle that is not open is
 * ERROR_CODE_FILE_NOT_OPEN.
 */
AsyncResult fun_stream_from_file(FunFileStreamState *state, FileHandle *handle,
								 FunStream *out);

/*
 * Construct a memory-backed stream over a caller-owned buffer.
 *
 * Zeroes state->offset and points out at the memory provider, which copies
 * synchronously. A NULL state or out, or NULL data with a non-zero length, is
 * ERROR_CODE_NULL_POINTER; an empty buffer is valid and reads as end of stream.
 */
AsyncResult fun_stream_from_memory(FunMemoryStreamState *state,
								   const void *data, size_t length,
								   FunStream *out);

/*
 * Read up to capacity bytes into dest and report the count in *got.
 *
 * The file and memory providers complete the returned result before it is
 * returned, so awaiting it never blocks. A short read is not an error and
 * *got == 0 on a completed read means end of stream. capacity == 0 completes
 * with *got == 0 without touching the provider. A NULL stream, a NULL dest with
 * non-zero capacity, or a NULL got is ERROR_CODE_NULL_POINTER; a stream with no
 * vtable is ERROR_CODE_FILE_NOT_OPEN. Provider failures propagate unchanged.
 * *got is written only on success.
 */
AsyncResult fun_stream_read(FunStream *stream, void *dest, size_t capacity,
							size_t *got);