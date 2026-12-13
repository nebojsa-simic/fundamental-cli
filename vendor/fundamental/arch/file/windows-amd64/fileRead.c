#include "fileRead.h"
#include "fileAdaptive.h"
#include "fileHandle.h"

static AsyncResult read_at_internal(FileHandle *h, uint64_t offset, void *dest,
									size_t capacity, size_t *got,
									bool wrapper_owned)
{
	if (!h || !got || (!dest && capacity != 0))
		return file_result_error(ERROR_RESULT_NULL_POINTER);
	if (!h->is_open)
		return file_result_error(ERROR_RESULT_FILE_NOT_OPEN);
	if (!(h->flags & FUN_FILE_READ))
		return file_result_error(ERROR_RESULT_FILE_INVALID_ARGUMENT);

	if (capacity == 0) {
		*got = 0;
		return file_result_complete();
	}

	size_t to_read = capacity;
	bool exact = false;
	uint64_t size = 0;
	if (file_size_known(h, &size)) {
		exact = true;
		if (offset >= size) {
			*got = 0;
			return file_result_complete();
		}
		uint64_t available = size - offset;
		if ((uint64_t)to_read > available)
			to_read = (size_t)available;
	}

	FileMode mode = h->mode;
	if (mode == FILE_MODE_AUTO)
		mode = file_adaptive_choose(&h->adaptive);
	if (mode == FILE_MODE_RING_BASED)
		return create_ring_read(h, offset, dest, to_read, got, exact,
								wrapper_owned);

	MemoryResult mem_result = fun_memory_allocate(sizeof(MMapState));
	if (fun_error_is_error(mem_result.error))
		return file_result_error(mem_result.error);

	MMapState *state = (MMapState *)mem_result.value;
	*state = (MMapState){ .kind = { .ring_based = false },
						  .handle = h,
						  .offset = offset,
						  .dest = dest,
						  .length = to_read,
						  .got = got,
						  .file_handle = (HANDLE)h->native_handle,
						  .mapping_handle = NULL,
						  .mapped_view = NULL,
						  .adjusted_offset = 0 };

	return (AsyncResult){ .state = state,
						  .poll = poll_mmap,
						  .status = ASYNC_PENDING };
}

AsyncResult fun_file_read_at(FileHandle *h, uint64_t offset, void *dest,
							 size_t capacity, size_t *got)
{
	return read_at_internal(h, offset, dest, capacity, got, false);
}

AsyncResult fun_file_read_whole(FileHandle *h, Memory dest, size_t *total)
{
	if (!h || !dest || !total)
		return file_result_error(ERROR_RESULT_NULL_POINTER);
	if (!h->is_open)
		return file_result_error(ERROR_RESULT_FILE_NOT_OPEN);
	if (!(h->flags & FUN_FILE_READ))
		return file_result_error(ERROR_RESULT_FILE_INVALID_ARGUMENT);

	uint64_t size = 0;
	if (!file_size_known(h, &size))
		return file_result_error(ERROR_RESULT_FILE_NOT_REGULAR);

	size_tResult capacity = fun_memory_size(dest);
	if (fun_error_is_error(capacity.error))
		return file_result_error(capacity.error);
	if ((uint64_t)capacity.value < size)
		return file_result_error(ERROR_RESULT_BUFFER_TOO_SMALL);

	return fun_file_read_at(h, 0, dest, (size_t)size, total);
}

/*
 * One-shot read: open -> read_at -> close, driven by a single poll. A cancelled
 * ring operation hands its native to the ring release; a cancelled synchronous
 * operation lets the wrapper close it.
 */
typedef struct {
	Read parameters;
	FileHandle handle;
	AsyncResult inner;
	size_t got;
	ErrorResult failure;
	bool opened;
} OneShotReadState;

static AsyncStatus one_shot_read_finish(AsyncResult *result,
										OneShotReadState *state,
										AsyncStatus status)
{
	if (state->opened) {
		if (state->parameters.adaptive)
			*state->parameters.adaptive = state->handle.adaptive;
		(void)file_close_handle(&state->handle);
	}
	result->error = (status == ASYNC_ERROR) ? state->failure :
											  ERROR_RESULT_NO_ERROR;
	fun_memory_free((Memory *)&state);
	result->state = NULL;
	result->poll = file_poll_terminal;
	return status;
}

static bool read_cancel_hands_off(AsyncResult *inner)
{
	if (!inner->state)
		return false;
	if (!((FileOpKind *)inner->state)->ring_based)
		return false;
	return file_read_ring_hand_off(inner);
}

static AsyncStatus poll_one_shot_read(AsyncResult *result)
{
	OneShotReadState *state = (OneShotReadState *)result->state;

	if (result->error.code == ERROR_CODE_ASYNC_TIMEOUT) {
		bool transferred = false;
		if (state->inner.poll) {
			transferred = read_cancel_hands_off(&state->inner);
			state->inner.error = ERROR_RESULT_ASYNC_TIMEOUT;
			state->inner.status = ASYNC_ERROR;
			(void)state->inner.poll(&state->inner);
			state->inner.poll = NULL;
			state->inner.state = NULL;
		}
		if (state->opened && !transferred)
			(void)file_close_handle(&state->handle);
		fun_memory_free((Memory *)&state);
		result->state = NULL;
		result->poll = NULL;
		return ASYNC_ERROR;
	}

	for (;;) {
		if (state->opened == false) {
			ErrorResult open_error = file_open_handle(
				&state->handle, state->parameters.file_path,
				FUN_FILE_READ | FUN_FILE_FOLLOW_LINKS, state->parameters.mode);
			if (fun_error_is_error(open_error)) {
				state->failure = open_error;
				return one_shot_read_finish(result, state, ASYNC_ERROR);
			}
			state->opened = true;
			if (state->parameters.adaptive)
				state->handle.adaptive = *state->parameters.adaptive;
			return ASYNC_PENDING;
		}

		if (!state->inner.poll) {
			state->inner = read_at_internal(&state->handle,
											state->parameters.offset,
											state->parameters.output,
											state->parameters.bytes_to_read,
											&state->got, true);
		}
		AsyncStatus status = state->inner.poll(&state->inner);
		state->inner.status = status;
		if (status == ASYNC_PENDING)
			return ASYNC_PENDING;
		if (status == ASYNC_ERROR) {
			state->failure = state->inner.error;
			return one_shot_read_finish(result, state, ASYNC_ERROR);
		}
		if (state->got < state->parameters.bytes_to_read) {
			state->failure = ERROR_RESULT_FILE_EOF;
			return one_shot_read_finish(result, state, ASYNC_ERROR);
		}
		return one_shot_read_finish(result, state, ASYNC_COMPLETED);
	}
}

AsyncResult fun_read_file_in_memory(Read parameters)
{
	if (!parameters.file_path || !parameters.output)
		return file_result_error(ERROR_RESULT_NULL_POINTER);

	size_tResult size_result = fun_memory_size(parameters.output);
	if (fun_error_is_error(size_result.error) ||
		size_result.value < parameters.bytes_to_read)
		return file_result_error(ERROR_RESULT_BUFFER_TOO_SMALL);

	MemoryResult mem_result = fun_memory_allocate(sizeof(OneShotReadState));
	if (fun_error_is_error(mem_result.error))
		return file_result_error(mem_result.error);

	OneShotReadState *state = (OneShotReadState *)mem_result.value;
	*state = (OneShotReadState){ .parameters = parameters,
								 .opened = false,
								 .failure = ERROR_RESULT_NO_ERROR };

	/* Open eagerly: the transfer stays pending until a poll drives it, but the
	   target is open (and a pipe connected) when the call returns, which is the
	   ordering the one-shot API has always had. Starting the inner operation
	   here also keeps a ring submit ahead of the caller's first poll. */
	AsyncResult result = { .state = state,
						   .poll = poll_one_shot_read,
						   .status = ASYNC_PENDING };
	result.status = poll_one_shot_read(&result);
	if (result.status == ASYNC_PENDING && state->opened && !state->inner.poll)
		state->inner = read_at_internal(
			&state->handle, state->parameters.offset, state->parameters.output,
			state->parameters.bytes_to_read, &state->got, true);
	return result;
}
