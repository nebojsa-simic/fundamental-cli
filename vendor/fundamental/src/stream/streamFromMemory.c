#include "fundamental/stream/stream.h"
#include "fundamental/memory/memory.h"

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
 * Memory provider read: synchronous copy from the caller-owned buffer, so the
 * vtable's status is always terminal. The copy goes through fun_memory_copy()
 * rather than libc memcpy(): the freestanding demos link this unit and must not
 * acquire a C runtime.
 */
static AsyncStatus memory_stream_read(void *state, void *dest, size_t capacity,
									  size_t *got, ErrorResult *error)
{
	FunMemoryStreamState *memory_state = (FunMemoryStreamState *)state;

	if (!error || !memory_state || !got || (!dest && capacity != 0)) {
		if (error)
			*error = ERROR_RESULT_NULL_POINTER;
		return ASYNC_ERROR;
	}
	if (!memory_state->data && memory_state->length > 0) {
		*error = ERROR_RESULT_NULL_POINTER;
		return ASYNC_ERROR;
	}

	if (memory_state->offset >= memory_state->length) {
		*got = 0;
		return ASYNC_COMPLETED;
	}

	size_t remaining = memory_state->length - memory_state->offset;
	size_t chunk = capacity < remaining ? capacity : remaining;
	if (chunk > 0) {
		Memory source = (Memory)((const unsigned char *)memory_state->data +
								 memory_state->offset);
		voidResult copied = fun_memory_copy(source, dest, chunk);
		if (fun_error_is_error(copied.error)) {
			*error = copied.error;
			return ASYNC_ERROR;
		}
	}

	memory_state->offset += chunk;
	*got = chunk;
	return ASYNC_COMPLETED;
}

/* The buffer is caller-owned: closing the stream releases nothing. */
static AsyncStatus memory_stream_close(void *state)
{
	(void)state;
	return ASYNC_COMPLETED;
}

static const FunStreamVTable memory_stream_vtable = {
	.read = memory_stream_read,
	.close = memory_stream_close
};

AsyncResult fun_stream_from_memory(FunMemoryStreamState *state,
								   const void *data, size_t length,
								   FunStream *out)
{
	if (!state || !out || (!data && length > 0))
		return stream_result_error(ERROR_RESULT_NULL_POINTER);

	state->data = data;
	state->length = length;
	state->offset = 0;
	out->vtable = &memory_stream_vtable;
	out->state = state;
	return stream_result_complete();
}