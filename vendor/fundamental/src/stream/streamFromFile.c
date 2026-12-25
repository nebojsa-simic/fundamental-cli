#include "fundamental/stream/stream.h"

/*
 * Terminal results for the stream module. The public header lives under
 * include/, so this unit cannot reuse the file module's private result helpers
 * from the arch file-handle headers; a poll that returns the stored status is
 * all fun_async_await() needs for an already-terminal result.
 */
static AsyncStatus stream_poll_terminal(AsyncResult *result)
{
	return result->status;
}

static AsyncResult stream_result_complete(void)
{
	return (AsyncResult){ .poll = stream_poll_terminal,
						  .status = ASYNC_COMPLETED,
						  .error = ERROR_RESULT_NO_ERROR };
}

static AsyncResult stream_result_error(ErrorResult error)
{
	return (AsyncResult){ .poll = stream_poll_terminal,
						  .status = ASYNC_ERROR,
						  .error = error };
}

/*
 * File provider read: positioned read from state->offset, driven to completion
 * here so the vtable's status is always terminal. The offset advances by the
 * delivered byte count only after a successful read, so a failed read leaves
 * the stream where it was.
 */
static AsyncStatus file_stream_read(void *state, void *dest, size_t capacity,
									size_t *got, ErrorResult *error)
{
	FunFileStreamState *file_state = (FunFileStreamState *)state;

	if (!error || !file_state || !file_state->handle || !got ||
		(!dest && capacity != 0)) {
		if (error)
			*error = ERROR_RESULT_NULL_POINTER;
		return ASYNC_ERROR;
	}

	AsyncResult read = fun_file_read_at(file_state->handle, file_state->offset,
										dest, capacity, got);
	(void)fun_async_await(&read, -1);
	if (read.status != ASYNC_COMPLETED) {
		*error = read.error;
		return ASYNC_ERROR;
	}

	if ((uint64_t)*got > UINT64_MAX - file_state->offset)
		file_state->offset = UINT64_MAX;
	else
		file_state->offset += (uint64_t)*got;
	return ASYNC_COMPLETED;
}

/* The handle is caller-owned: closing the stream releases nothing. */
static AsyncStatus file_stream_close(void *state)
{
	(void)state;
	return ASYNC_COMPLETED;
}

static const FunStreamVTable file_stream_vtable = { .read = file_stream_read,
													.close =
														file_stream_close };

AsyncResult fun_stream_from_file(FunFileStreamState *state, FileHandle *handle,
								 FunStream *out)
{
	if (!state || !handle || !out)
		return stream_result_error(ERROR_RESULT_NULL_POINTER);
	if (!handle->is_open)
		return stream_result_error(ERROR_RESULT_FILE_NOT_OPEN);

	state->handle = handle;
	state->offset = 0;
	out->vtable = &file_stream_vtable;
	out->state = state;
	return stream_result_complete();
}