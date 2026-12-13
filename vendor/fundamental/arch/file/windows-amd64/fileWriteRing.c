#include "fileWrite.h"
#include "fileAdaptive.h"
#include "file_error.h"

#include <windows.h>

#define WINAPI_FAMILY WINAPI_FAMILY_DESKTOP_APP
#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN10_NI

#include "ioringcompat.h"
#include <ioringapi.h>

typedef struct {
	HIORING io_ring;
	IORING_CREATE_FLAGS flags;
	IORING_INFO info;
} IoRingWriteContext;

typedef struct {
	Write parameters;
	IoRingWriteContext *global_context;
	HANDLE file_handle;
	uint64_t request_id;
	AsyncStatus async_status;
} RingWriteState;

static IoRingWriteContext global_write_context = { 0 };
static uint64_t next_write_request_id = 1;

static inline ErrorResult initialize_write_io_ring(IoRingWriteContext *ctx)
{
	IORING_CREATE_FLAGS flags =
		(IORING_CREATE_FLAGS){ .Advisory = IORING_CREATE_ADVISORY_FLAGS_NONE,
							   .Required = IORING_CREATE_REQUIRED_FLAGS_NONE };

	/*
	 * IORING_OP_WRITE needs version 3 (Windows 11 22H2+); a version-1 ring
	 * rejects BuildIoRingWriteFile with E_NOTIMPL.
	 */
	HRESULT hr = CreateIoRing(IORING_VERSION_3, flags, 0, 0, &ctx->io_ring);
	if (FAILED(hr))
		return file_error_from_hresult(hr, "CreateIoRing failed");

	GetIoRingInfo(ctx->io_ring, &ctx->info);
	return ERROR_RESULT_NO_ERROR;
}

/*
 * Request ids are non-zero so an all-zero completion record (what an empty
 * queue can produce) can never match a live request. Wrap skips 0.
 */
static inline uint64_t allocate_write_request_id(void)
{
	uint64_t id = next_write_request_id++;
	if (next_write_request_id == 0)
		next_write_request_id = 1;
	return id;
}

static inline void destroy_ring_write(RingWriteState *state)
{
	if (state->file_handle != INVALID_HANDLE_VALUE)
		CloseHandle(state->file_handle);
	void *mem = state;
	fun_memory_free(&mem);
}

static inline void finish_ring_write(AsyncResult *result)
{
	destroy_ring_write(result->state);
	result->state = NULL;
	result->poll = NULL;
}

static AsyncStatus poll_ring_write(AsyncResult *result)
{
	RingWriteState *state = result->state;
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
		uint64_t bytes = state->parameters.bytes_to_write;
		finish_ring_write(result);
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
		result->error =
			FAILED(hr) ?
				file_error_from_hresult(hr, "PopIoRingCompletion failed") :
				fun_error_result(ERROR_CODE_FILE_IO_FAILED,
								 "PopIoRingCompletion failed");
		finish_ring_write(result);
		return ASYNC_ERROR;
	}

	AsyncStatus status = SUCCEEDED(cqe.ResultCode) ? ASYNC_COMPLETED :
													 ASYNC_ERROR;
	if (cqe.UserData != state->request_id) {
		/* Shared-ring routing defect (#26): keep the historical behaviour. */
		state->async_status = status;
		if (status == ASYNC_ERROR && !fun_error_is_error(result->error))
			result->error =
				file_error_from_hresult(cqe.ResultCode, "IoRing write failed");
		return ASYNC_PENDING;
	}

	FileAdaptiveState *adaptive = state->parameters.adaptive;
	uint64_t bytes = state->parameters.bytes_to_write;
	if (status == ASYNC_ERROR) {
		result->error =
			file_error_from_hresult(cqe.ResultCode, "IoRing write failed");
	} else if (cqe.Information < bytes) {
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
	state->global_context = &global_write_context;
	state->file_handle = INVALID_HANDLE_VALUE;
	state->request_id = allocate_write_request_id();
	state->async_status = ASYNC_PENDING;
	state->parameters = parameters;

	if (!state->global_context->io_ring) {
		ErrorResult init = initialize_write_io_ring(state->global_context);
		if (fun_error_is_error(init)) {
			setup_error = init;
			goto cleanup;
		}
	}

	file = CreateFile(parameters.file_path, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
					  FILE_FLAG_OVERLAPPED, NULL);
	if (file == INVALID_HANDLE_VALUE) {
		setup_error =
			file_open_error_win32(parameters.file_path, "Failed to open file");
		goto cleanup;
	}

	state->file_handle = file;

	IORING_HANDLE_REF file_ref = IoRingHandleRefFromHandle(file);
	IORING_BUFFER_REF buffer_ref = IoRingBufferRefFromPointer(parameters.input);

	HRESULT hr = BuildIoRingWriteFile(state->global_context->io_ring, file_ref,
									  buffer_ref, parameters.bytes_to_write,
									  parameters.offset, FILE_WRITE_FLAGS_NONE,
									  state->request_id, IOSQE_FLAGS_NONE);
	if (FAILED(hr)) {
		setup_error =
			file_error_from_hresult(hr, "BuildIoRingWriteFile failed");
		goto cleanup;
	}

	UINT32 submitted;
	hr = SubmitIoRing(state->global_context->io_ring, 0, 1, &submitted);
	if (FAILED(hr)) {
		setup_error = file_error_from_hresult(hr, "SubmitIoRing failed");
		goto cleanup;
	}

	return (AsyncResult){ .state = state,
						  .poll = poll_ring_write,
						  .status = ASYNC_PENDING };

cleanup:
	destroy_ring_write(state);
	return (AsyncResult){ .status = ASYNC_ERROR, .error = setup_error };
}
