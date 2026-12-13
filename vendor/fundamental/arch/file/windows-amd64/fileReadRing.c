#include "fileRead.h"
#include "fileAdaptive.h"
#include "file_error.h"

#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN10_NI

#include "ioringcompat.h"
#include <ioringapi.h>

typedef struct {
	HIORING io_ring;
	IORING_CREATE_FLAGS flags;
	IORING_INFO info;
} IoRingContext;

typedef struct {
	Read parameters;
	IoRingContext *global_context;
	HANDLE file_handle;
	uint64_t request_id;
	AsyncStatus async_status;
} RingReadState;

static IoRingContext global_read_context = { 0 };
static uint64_t next_read_request_id = 1;

static inline ErrorResult initialize_io_ring(IoRingContext *ctx)
{
	IORING_CREATE_FLAGS flags =
		(IORING_CREATE_FLAGS){ .Advisory = IORING_CREATE_ADVISORY_FLAGS_NONE,
							   .Required = IORING_CREATE_REQUIRED_FLAGS_NONE };

	HRESULT hr = CreateIoRing(IORING_VERSION_1, flags, 0, 0, &ctx->io_ring);
	if (FAILED(hr))
		return file_error_from_hresult(hr, "CreateIoRing failed");

	GetIoRingInfo(ctx->io_ring, &ctx->info);
	return ERROR_RESULT_NO_ERROR;
}

/*
 * Request ids are non-zero so an all-zero completion record (what an empty
 * queue can produce) can never match a live request. Wrap skips 0.
 */
static inline uint64_t allocate_read_request_id(void)
{
	uint64_t id = next_read_request_id++;
	if (next_read_request_id == 0)
		next_read_request_id = 1;
	return id;
}

static inline void destroy_ring_read(RingReadState *state)
{
	if (state->file_handle != INVALID_HANDLE_VALUE)
		CloseHandle(state->file_handle);
	void *mem = state;
	fun_memory_free(&mem);
}

static inline void finish_ring_read(AsyncResult *result)
{
	destroy_ring_read(result->state);
	result->state = NULL;
	result->poll = NULL;
}

static inline AsyncStatus poll_ring_read(AsyncResult *result)
{
	RingReadState *state = result->state;
	IORING_CQE cqe = { 0 };

	if (state->async_status != ASYNC_PENDING) {
		/*
		 * An earlier poll consumed a completion that belongs to another
		 * request (shared ring without per-request routing, see #26). Keep
		 * the historical behaviour: terminate this request with that
		 * completion's status.
		 */
		AsyncStatus status = state->async_status;
		FileAdaptiveState *adaptive = state->parameters.adaptive;
		uint64_t bytes = state->parameters.bytes_to_read;
		finish_ring_read(result);
		if (status == ASYNC_COMPLETED)
			file_adaptive_update(adaptive, bytes);
		else if (!fun_error_is_error(result->error))
			result->error = fun_error_result(ERROR_CODE_FILE_IO_FAILED,
											 "IoRing completion failed");
		return status;
	}

	HRESULT hr = PopIoRingCompletion(state->global_context->io_ring, &cqe);
	if (hr == S_FALSE)
		return ASYNC_PENDING;
	if (hr != S_OK) {
		/*
		 * Only S_OK carries a completion record. Fail closed on any other
		 * code instead of reading a record that may not have been written.
		 */
		result->error =
			FAILED(hr) ?
				file_error_from_hresult(hr, "PopIoRingCompletion failed") :
				fun_error_result(ERROR_CODE_FILE_IO_FAILED,
								 "PopIoRingCompletion failed");
		finish_ring_read(result);
		return ASYNC_ERROR;
	}

	AsyncStatus status = SUCCEEDED(cqe.ResultCode) ? ASYNC_COMPLETED :
													 ASYNC_ERROR;
	if (cqe.UserData != state->request_id) {
		/* Shared-ring routing defect (#26): keep the historical behaviour. */
		state->async_status = status;
		if (status == ASYNC_ERROR && !fun_error_is_error(result->error))
			result->error =
				file_error_from_hresult(cqe.ResultCode, "IoRing read failed");
		return ASYNC_PENDING;
	}

	FileAdaptiveState *adaptive = state->parameters.adaptive;
	uint64_t bytes = state->parameters.bytes_to_read;
	if (status == ASYNC_ERROR) {
		result->error =
			file_error_from_hresult(cqe.ResultCode, "IoRing read failed");
	} else if (cqe.Information < bytes) {
		/* A short read inside the requested range is not a success. */
		status = ASYNC_ERROR;
		result->error = ERROR_RESULT_FILE_EOF;
	}
	finish_ring_read(result);
	if (status == ASYNC_COMPLETED)
		file_adaptive_update(adaptive, bytes);
	return status;
}

AsyncResult create_ring_read(Read parameters)
{
	MemoryResult mem_result = fun_memory_allocate(sizeof(RingReadState));
	if (fun_error_is_error(mem_result.error))
		return (AsyncResult){ .status = ASYNC_ERROR,
							  .error = mem_result.error };

	HANDLE file = INVALID_HANDLE_VALUE;
	ErrorResult setup_error =
		fun_error_result(ERROR_CODE_FILE_IO_FAILED, "Ring read setup failed");
	RingReadState *state = (RingReadState *)mem_result.value;
	state->global_context = &global_read_context;
	state->file_handle = INVALID_HANDLE_VALUE;
	state->request_id = allocate_read_request_id();
	state->async_status = ASYNC_PENDING;
	state->parameters = parameters;

	if (!state->global_context->io_ring) {
		ErrorResult init = initialize_io_ring(state->global_context);
		if (fun_error_is_error(init)) {
			setup_error = init;
			goto cleanup;
		}
	}

	file = CreateFile(parameters.file_path, GENERIC_READ, FILE_SHARE_READ, NULL,
					  OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
	if (file == INVALID_HANDLE_VALUE) {
		setup_error =
			file_open_error_win32(parameters.file_path, "Failed to open file");
		goto cleanup;
	}

	state->file_handle = file;

	IORING_HANDLE_REF file_ref = IoRingHandleRefFromHandle(file);
	IORING_BUFFER_REF buffer_ref =
		IoRingBufferRefFromPointer(parameters.output);

	HRESULT hr = BuildIoRingReadFile(state->global_context->io_ring, file_ref,
									 buffer_ref, parameters.bytes_to_read,
									 parameters.offset, state->request_id,
									 IOSQE_FLAGS_NONE);
	if (FAILED(hr)) {
		setup_error = file_error_from_hresult(hr, "BuildIoRingReadFile failed");
		goto cleanup;
	}

	UINT32 submitted;
	hr = SubmitIoRing(state->global_context->io_ring, 0, 1, &submitted);
	if (FAILED(hr)) {
		setup_error = file_error_from_hresult(hr, "SubmitIoRing failed");
		goto cleanup;
	}

	return (AsyncResult){ .state = state,
						  .poll = poll_ring_read,
						  .status = ASYNC_PENDING };

cleanup:
	destroy_ring_read(state);
	return (AsyncResult){ .status = ASYNC_ERROR, .error = setup_error };
}
