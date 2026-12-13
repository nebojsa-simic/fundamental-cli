#include "fileWrite.h"
#include "fileAdaptive.h"
#include "file_error.h"

#include <windows.h>

#define WINAPI_FAMILY WINAPI_FAMILY_DESKTOP_APP
#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN10_NI

#include "ring_shared.h"

typedef struct {
	Write parameters;
	RingShared *shared;
	HANDLE file_handle;
	RingRequest request;
} RingWriteState;

static RingShared global_write_context = { 0 };

/*
 * Release the state of a request the ring has finished with. Called either
 * after ring_shared_unregister() returned or from the ring drain with the lock
 * held, so it must not touch the ring.
 */
static void release_ring_write_state(void *owner)
{
	RingWriteState *state = (RingWriteState *)owner;
	if (state->file_handle != INVALID_HANDLE_VALUE)
		CloseHandle(state->file_handle);
	void *mem = state;
	fun_memory_free(&mem);
}

static inline void destroy_ring_write(RingWriteState *state)
{
	ring_shared_unregister(state->shared, &state->request);
	release_ring_write_state(state);
}

static inline void finish_ring_write(AsyncResult *result)
{
	destroy_ring_write((RingWriteState *)result->state);
	result->state = NULL;
	result->poll = NULL;
}

static AsyncStatus poll_ring_write(AsyncResult *result)
{
	RingWriteState *state = result->state;

	if (result->error.code == ERROR_CODE_ASYNC_TIMEOUT) {
		/*
		 * fun_async_await() cancelled this operation at its deadline.
		 * ring_shared_cancel_result() detaches the result first, because the
		 * cancel may release the state, then marks the request and drains.
		 */
		return ring_shared_cancel_result(state->shared, &state->request,
										 result);
	}

	IORING_CQE completion = { 0 };
	ErrorResult poll_error = ERROR_RESULT_NO_ERROR;
	AsyncStatus status = ring_shared_poll(state->shared, &state->request,
										  &completion, &poll_error);
	if (status == ASYNC_PENDING)
		return ASYNC_PENDING;
	if (status == ASYNC_ERROR) {
		/* The completion queue cannot be read, so a deferred release could
		   never happen: release now and fail the request. */
		result->error = poll_error;
		finish_ring_write(result);
		return ASYNC_ERROR;
	}

	FileAdaptiveState *adaptive = state->parameters.adaptive;
	uint64_t bytes = state->parameters.bytes_to_write;
	if (FAILED(completion.ResultCode)) {
		status = ASYNC_ERROR;
		result->error = file_error_from_hresult(completion.ResultCode,
												"IoRing write failed");
	} else if (completion.Information < bytes) {
		/* A partial write is not a success. */
		status = ASYNC_ERROR;
		result->error = fun_error_result(ERROR_CODE_FILE_IO_FAILED,
										 "IoRing write incomplete");
	}
	finish_ring_write(result);
	if (status == ASYNC_COMPLETED)
		file_adaptive_update(adaptive, bytes);
	return status;
}

AsyncResult create_ring_write(Write parameters)
{
	MemoryResult mem_result = fun_memory_allocate(sizeof(RingWriteState));
	if (fun_error_is_error(mem_result.error))
		return (AsyncResult){ .status = ASYNC_ERROR,
							  .error = mem_result.error };

	HANDLE file = INVALID_HANDLE_VALUE;
	ErrorResult setup_error =
		fun_error_result(ERROR_CODE_FILE_IO_FAILED, "Ring write setup failed");
	RingWriteState *state = (RingWriteState *)mem_result.value;
	state->shared = &global_write_context;
	state->file_handle = INVALID_HANDLE_VALUE;
	state->parameters = parameters;
	ring_shared_init_request(&state->request, release_ring_write_state, state);

	/*
	 * IORING_OP_WRITE needs version 3 (Windows 11 22H2+); a version-1 ring
	 * rejects BuildIoRingWriteFile with E_NOTIMPL.
	 */
	ErrorResult ensure = ring_shared_ensure(state->shared, IORING_VERSION_3);
	if (fun_error_is_error(ensure)) {
		setup_error = ensure;
		goto cleanup;
	}

	file = CreateFile(parameters.file_path, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
					  FILE_FLAG_OVERLAPPED, NULL);
	if (file == INVALID_HANDLE_VALUE) {
		setup_error =
			file_open_error_win32(parameters.file_path, "Failed to open file");
		goto cleanup;
	}

	state->file_handle = file;

	/*
	 * Build, submit and register under the ring lock: a record can only exist
	 * after the submit, and the request is registered before any poll can see
	 * it, so it can never be popped by someone else as an ownerless record.
	 */
	ring_shared_lock(state->shared);
	state->request.id = ring_shared_allocate_id(state->shared);
	IORING_HANDLE_REF file_ref = IoRingHandleRefFromHandle(file);
	IORING_BUFFER_REF buffer_ref = IoRingBufferRefFromPointer(parameters.input);

	HRESULT hr = BuildIoRingWriteFile(state->shared->handle, file_ref,
									  buffer_ref, parameters.bytes_to_write,
									  parameters.offset, FILE_WRITE_FLAGS_NONE,
									  state->request.id, IOSQE_FLAGS_NONE);
	if (FAILED(hr)) {
		ring_shared_unlock(state->shared);
		setup_error =
			file_error_from_hresult(hr, "BuildIoRingWriteFile failed");
		goto cleanup;
	}

	UINT32 submitted;
	hr = SubmitIoRing(state->shared->handle, 0, 1, &submitted);
	if (FAILED(hr)) {
		/*
		 * The built write may already be queued in the ring, and a later submit
		 * flushes it: freeing the state or closing the handle here would let
		 * that flush write through a closed handle from a freed buffer. Keep
		 * the request registered as cancelled and let the drain release it when
		 * the record arrives. If the entry was never submitted, no record
		 * arrives and the state stays until the process ends.
		 */
		RingShared *shared = state->shared;
		state->request.cancelled = true;
		ring_shared_register(shared, &state->request);
		/* The submit may have queued the entry before failing, so drain once: a
		   record that already landed is released here instead of being kept.
		   `state` may be released by that drain, so nothing touches it after
		   this point. */
		(void)ring_shared_drain_locked(shared);
		ring_shared_unlock(shared);
		return (AsyncResult){ .status = ASYNC_ERROR,
							  .error = file_error_from_hresult(
								  hr, "SubmitIoRing failed") };
	}

	ring_shared_register(state->shared, &state->request);
	ring_shared_unlock(state->shared);

	return (AsyncResult){ .state = state,
						  .poll = poll_ring_write,
						  .status = ASYNC_PENDING };

cleanup:
	destroy_ring_write(state);
	return (AsyncResult){ .status = ASYNC_ERROR, .error = setup_error };
}
