#include "fileRead.h"
#include "fileHandle.h"
#include "fileAdaptive.h"
#include "file_error.h"

#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN10_NI

#include "ring_shared.h"

typedef struct {
	FileOpKind kind;
	FileHandle *handle;
	uint64_t offset;
	void *dest;
	size_t length;
	size_t *got;
	/* true when `length` was clamped to a known file size, so a short
	   completion is EOF; false for an unknown-size target (a pipe), where a
	   short completion is a normal transfer count. */
	bool exact;
	RingShared *shared;
	HANDLE file_handle;
	bool owns_native;
	/* True when a one-shot wrapper opened this handle: a submit failure has to
	   hand the native to the deferred release, because the wrapper cannot close
	   a handle a registered request still references. */
	bool wrapper_owned;
	RingRequest request;
} RingReadState;

/*
 * Release the state of a request the ring has finished with. Called either
 * after ring_shared_unregister() returned or from the ring drain with the lock
 * held, so it must not touch the ring. A caller-owned FileHandle is never
 * closed here; only a cancelled one-shot operation hands its native over.
 */
static void release_ring_read_state(void *owner)
{
	RingReadState *state = (RingReadState *)owner;
	if (state->owns_native && state->file_handle != INVALID_HANDLE_VALUE)
		CloseHandle(state->file_handle);
	void *mem = state;
	fun_memory_free(&mem);
}

static inline void destroy_ring_read(RingReadState *state)
{
	ring_shared_unregister(state->shared, &state->request);
	release_ring_read_state(state);
}

static inline void finish_ring_read(AsyncResult *result)
{
	destroy_ring_read((RingReadState *)result->state);
	result->state = NULL;
	result->poll = NULL;
}

static AsyncStatus poll_ring_read(AsyncResult *result)
{
	RingReadState *state = result->state;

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
		finish_ring_read(result);
		return ASYNC_ERROR;
	}

	FileHandle *handle = state->handle;
	uint64_t bytes = state->length;
	if (FAILED(completion.ResultCode)) {
		status = ASYNC_ERROR;
		result->error = file_error_from_hresult(completion.ResultCode,
												"IoRing read failed");
	} else if (completion.Information < bytes) {
		if (state->exact) {
			/* A short read inside the clamped range is not a success. */
			status = ASYNC_ERROR;
			result->error = ERROR_RESULT_FILE_EOF;
		} else {
			/* End of an unknown-size target: report what was transferred. */
			*state->got = completion.Information;
		}
	} else {
		*state->got = state->length;
	}
	finish_ring_read(result);
	if (status == ASYNC_COMPLETED)
		file_adaptive_update(&handle->adaptive, bytes);
	return status;
}

bool file_read_ring_hand_off(AsyncResult *inner)
{
	if (!inner || !inner->state)
		return false;
	RingReadState *state = (RingReadState *)inner->state;
	state->owns_native = true;
	/* The requesting handle may be freed with the wrapper; do not leave a stale
	   tag that could make an unrelated close refuse. */
	ring_shared_clear_tag(state->shared, &state->request);
	return true;
}

AsyncResult create_ring_read(FileHandle *h, uint64_t offset, void *dest,
							 size_t length, size_t *got, bool exact,
							 bool wrapper_owned)
{
	if (length > UINT32_MAX)
		return file_result_error(ERROR_RESULT_FILE_INVALID_ARGUMENT);

	MemoryResult mem_result = fun_memory_allocate(sizeof(RingReadState));
	if (fun_error_is_error(mem_result.error))
		return file_result_error(mem_result.error);

	HANDLE file = (HANDLE)h->native_handle;
	ErrorResult setup_error =
		fun_error_result(ERROR_CODE_FILE_IO_FAILED, "Ring read setup failed");
	RingReadState *state = (RingReadState *)mem_result.value;
	state->kind.ring_based = true;
	state->handle = h;
	state->offset = offset;
	state->dest = dest;
	state->length = length;
	state->got = got;
	state->exact = exact;
	state->shared = &file_ring_read_context;
	state->file_handle = file;
	state->owns_native = false;
	state->wrapper_owned = wrapper_owned;
	ring_shared_init_request(&state->request, release_ring_read_state, state);
	state->request.handle_tag = h;

	ErrorResult ensure = ring_shared_ensure(state->shared, IORING_VERSION_1);
	if (fun_error_is_error(ensure)) {
		setup_error = ensure;
		goto cleanup;
	}

	/*
	 * Build, submit and register under the ring lock: a record can only exist
	 * after the submit, and the request is registered before any poll can see
	 * it, so it can never be popped by someone else as an ownerless record.
	 */
	ring_shared_lock(state->shared);
	state->request.id = ring_shared_allocate_id(state->shared);
	IORING_HANDLE_REF file_ref = IoRingHandleRefFromHandle(file);
	IORING_BUFFER_REF buffer_ref = IoRingBufferRefFromPointer(dest);

	HRESULT hr = BuildIoRingReadFile(state->shared->handle, file_ref,
									 buffer_ref, (UINT32)length, offset,
									 state->request.id, IOSQE_FLAGS_NONE);
	if (FAILED(hr)) {
		ring_shared_unlock(state->shared);
		setup_error = file_error_from_hresult(hr, "BuildIoRingReadFile failed");
		goto cleanup;
	}

	UINT32 submitted;
	hr = SubmitIoRing(state->shared->handle, 0, 1, &submitted);
	if (FAILED(hr)) {
		/*
		 * The built read may already be queued in the ring, and a later submit
		 * flushes it: freeing the state here would let that flush write through
		 * a closed handle into a freed buffer. Keep the request registered as
		 * cancelled and let the drain release it when the record arrives.
		 */
		RingShared *shared = state->shared;
		uint64_t request_id = state->request.id;
		bool hand_off = state->wrapper_owned;
		state->request.cancelled = true;
		ring_shared_register(shared, &state->request);
		/* The drain may release `state` (a record that already landed is
		   unlinked and freed), so capture what is needed first and only touch
		   the state while it is still registered. A released request did not
		   own the native, so the wrapper's close closes it exactly once; a
		   still-registered one hands the native to its release, because the
		   wrapper may not close a handle the record references. */
		(void)ring_shared_drain_locked(shared);
		if (hand_off &&
			ring_shared_find_locked(shared, request_id) == &state->request) {
			state->owns_native = true;
			/* The release closes the native from here on; fun_file_close must
			   only reset the handle, or it would close the same value twice. */
			state->handle->ring_owns_native = true;
			state->request.handle_tag = NULL;
		}
		ring_shared_unlock(shared);
		return file_result_error(
			file_error_from_hresult(hr, "SubmitIoRing failed"));
	}

	ring_shared_register(state->shared, &state->request);
	ring_shared_unlock(state->shared);

	return (AsyncResult){ .state = state,
						  .poll = poll_ring_read,
						  .status = ASYNC_PENDING };

cleanup:
	destroy_ring_read(state);
	return file_result_error(setup_error);
}
