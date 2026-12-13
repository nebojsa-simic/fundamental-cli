#include "fileWrite.h"
#include "fileAdaptive.h"
#include "fileHandle.h"

static AsyncResult write_at_internal(FileHandle *h, uint64_t offset,
									 const void *src, size_t length,
									 bool wrapper_owned)
{
	if (!h || (!src && length != 0))
		return file_result_error(ERROR_RESULT_NULL_POINTER);
	if (!h->is_open)
		return file_result_error(ERROR_RESULT_FILE_NOT_OPEN);
	if (!(h->flags & FUN_FILE_WRITE))
		return file_result_error(ERROR_RESULT_FILE_INVALID_ARGUMENT);
	if ((h->flags & FUN_FILE_APPEND) && offset != 0)
		return file_result_error(ERROR_RESULT_FILE_INVALID_ARGUMENT);

	if (length == 0)
		return file_result_complete();

	FileMode mode = h->mode;
	if (mode == FILE_MODE_AUTO)
		mode = file_adaptive_choose(&h->adaptive);

	if (mode == FILE_MODE_RING_BASED)
		return create_ring_write(h, offset, src, length, wrapper_owned);

	MemoryResult allocation = fun_memory_allocate(sizeof(MMapWriteState));
	if (fun_error_is_error(allocation.error))
		return file_result_error(allocation.error);

	MMapWriteState *state = (MMapWriteState *)allocation.value;
	*state = (MMapWriteState){ .kind = { .ring_based = false },
							   .handle = h,
							   .offset = offset,
							   .src = src,
							   .length = length,
							   .file_handle = (HANDLE)h->native_handle,
							   .mapping_handle = NULL,
							   .mapped_view = NULL,
							   .adjusted_offset = 0,
							   .original_file_size = 0,
							   .file_extended = false };

	return (AsyncResult){ .poll = poll_mmap_write,
						  .state = state,
						  .status = ASYNC_PENDING,
						  .error = ERROR_RESULT_NO_ERROR };
}

AsyncResult fun_file_write_at(FileHandle *h, uint64_t offset, const void *src,
							  size_t length)
{
	return write_at_internal(h, offset, src, length, false);
}

/*
 * One-shot write: open -> write_at -> flush -> close, driven by a single poll.
 * A cancelled ring operation hands its native to the ring release; a cancelled
 * synchronous operation lets the wrapper close it.
 */
typedef struct {
	OneShotWriteRequest request;
	FileHandle handle;
	AsyncResult inner;
	ErrorResult failure;
	bool opened;
	int step; /* 0 open, 1 write, 2 flush */
} OneShotWriteState;

static AsyncStatus one_shot_write_finish(AsyncResult *result,
										 OneShotWriteState *state,
										 AsyncStatus status)
{
	if (state->opened) {
		if (state->request.adaptive)
			*state->request.adaptive = state->handle.adaptive;
		(void)file_close_handle(&state->handle);
	}
	result->error = (status == ASYNC_ERROR) ? state->failure :
											  ERROR_RESULT_NO_ERROR;
	fun_memory_free((Memory *)&state);
	result->state = NULL;
	result->poll = file_poll_terminal;
	return status;
}

static bool write_cancel_hands_off(AsyncResult *inner)
{
	if (!inner->state)
		return false;
	if (!((FileWriteOpKind *)inner->state)->ring_based)
		return false;
	return file_write_ring_hand_off(inner);
}

static AsyncStatus poll_one_shot_write(AsyncResult *result)
{
	OneShotWriteState *state = (OneShotWriteState *)result->state;

	if (result->error.code == ERROR_CODE_ASYNC_TIMEOUT) {
		bool transferred = false;
		if (state->inner.poll) {
			transferred = write_cancel_hands_off(&state->inner);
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
		if (state->step == 0) {
			ErrorResult open_error = file_open_handle(
				&state->handle, state->request.file_path,
				(FunFileFlags)(FUN_FILE_WRITE | FUN_FILE_FOLLOW_LINKS |
							   state->request.extra_flags),
				state->request.mode);
			if (fun_error_is_error(open_error)) {
				state->failure = open_error;
				return one_shot_write_finish(result, state, ASYNC_ERROR);
			}
			state->opened = true;
			if (state->request.adaptive)
				state->handle.adaptive = *state->request.adaptive;
			state->step = 1;
			return ASYNC_PENDING;
		}

		if (state->step == 1) {
			if (!state->inner.poll) {
				state->inner = write_at_internal(
					&state->handle, state->request.offset, state->request.input,
					(size_t)state->request.bytes_to_write, true);
			}
			AsyncStatus status = state->inner.poll(&state->inner);
			state->inner.status = status;
			if (status == ASYNC_PENDING)
				return ASYNC_PENDING;
			if (status == ASYNC_ERROR) {
				state->failure = state->inner.error;
				return one_shot_write_finish(result, state, ASYNC_ERROR);
			}
			state->step = 2;
			continue;
		}

		ErrorResult flush_error =
			file_flush_handle(&state->handle, state->request.durability_mode);
		if (fun_error_is_error(flush_error)) {
			state->failure = flush_error;
			return one_shot_write_finish(result, state, ASYNC_ERROR);
		}
		return one_shot_write_finish(result, state, ASYNC_COMPLETED);
	}
}

AsyncResult file_one_shot_write(OneShotWriteRequest request)
{
	if (!request.file_path || !request.input)
		return file_result_error(ERROR_RESULT_NULL_POINTER);

	if (request.bytes_to_write == 0)
		return file_result_complete();

	MemoryResult mem_result = fun_memory_allocate(sizeof(OneShotWriteState));
	if (fun_error_is_error(mem_result.error))
		return file_result_error(mem_result.error);

	OneShotWriteState *state = (OneShotWriteState *)mem_result.value;
	*state = (OneShotWriteState){ .request = request,
								  .step = 0,
								  .opened = false,
								  .failure = ERROR_RESULT_NO_ERROR };

	/* Open eagerly; the write itself starts on the first poll. Creating it here
	   keeps a ring submit ahead of the caller's first poll. */
	AsyncResult result = { .state = state,
						   .poll = poll_one_shot_write,
						   .status = ASYNC_PENDING };
	result.status = poll_one_shot_write(&result);
	if (result.status == ASYNC_PENDING && state->step == 1 &&
		!state->inner.poll)
		state->inner = write_at_internal(&state->handle, state->request.offset,
										 state->request.input,
										 (size_t)state->request.bytes_to_write,
										 true);
	return result;
}

AsyncResult fun_write_memory_to_file(Write parameters)
{
	return file_one_shot_write((OneShotWriteRequest){
		.file_path = parameters.file_path,
		.input = parameters.input,
		.bytes_to_write = parameters.bytes_to_write,
		.offset = parameters.offset,
		.mode = parameters.mode,
		.durability_mode = parameters.durability_mode,
		.adaptive = parameters.adaptive,
		.extra_flags = (FunFileFlags)0,
	});
}
