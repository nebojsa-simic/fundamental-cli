#include "fundamental/stream/stream.h"

static AsyncStatus stream_poll_terminal(AsyncResult *result)
{
	return result->status;
}

static AsyncResult stream_result(AsyncStatus status, ErrorResult error)
{
	return (AsyncResult){ .poll = stream_poll_terminal,
						  .status = status,
						  .error = error };
}

AsyncResult fun_stream_read(FunStream *stream, void *dest, size_t capacity,
							size_t *got)
{
	if (!stream)
		return stream_result(ASYNC_ERROR, ERROR_RESULT_NULL_POINTER);
	if (!dest && capacity > 0)
		return stream_result(ASYNC_ERROR, ERROR_RESULT_NULL_POINTER);
	if (!got)
		return stream_result(ASYNC_ERROR, ERROR_RESULT_NULL_POINTER);
	if (!stream->vtable)
		return stream_result(ASYNC_ERROR, ERROR_RESULT_FILE_NOT_OPEN);
	if (capacity == 0) {
		*got = 0;
		return stream_result(ASYNC_COMPLETED, ERROR_RESULT_NO_ERROR);
	}

	ErrorResult error = ERROR_RESULT_NO_ERROR;
	AsyncStatus status =
		stream->vtable->read(stream->state, dest, capacity, got, &error);

	if (status == ASYNC_COMPLETED)
		return stream_result(ASYNC_COMPLETED, ERROR_RESULT_NO_ERROR);
	if (status == ASYNC_ERROR)
		return stream_result(ASYNC_ERROR, fun_error_is_error(error) ?
											  error :
											  ERROR_RESULT_FILE_IO_FAILED);

	/*
	 * A pending provider cannot be represented yet: the vtable carries no poll
	 * function to drive it, and handing the caller a pending result with a
	 * terminal poll would spin until the await deadline. The file and memory
	 * providers never take this path.
	 */
	return stream_result(
		ASYNC_ERROR,
		fun_error_result(ERROR_CODE_FILE_IO_FAILED,
						 "Stream provider returned a non-terminal status"));
}