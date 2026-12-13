#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"
#include "fileAdaptive.h"
#include "file_error.h"

#include <windows.h>

#define WINAPI_FAMILY WINAPI_FAMILY_DESKTOP_APP
#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN10_NI

#include "ring_shared.h"

// ------------------------------------------------------------------
// mmap-based append
// ------------------------------------------------------------------

typedef enum {
	MMAP_APPEND_OPEN,
	MMAP_APPEND_EXTEND,
	MMAP_APPEND_MAP,
} MMapAppendStep;

typedef struct {
	Append parameters;
	HANDLE file_handle;
	HANDLE mapping_handle;
	LPVOID mapped_view;
	uint64_t file_size;
	MMapAppendStep step;
} MMapAppendState;

static AsyncStatus poll_mmap_append(AsyncResult *result)
{
	MMapAppendState *state = (MMapAppendState *)result->state;
	FileAdaptiveState *adaptive = state->parameters.adaptive;
	uint64_t bytes = state->parameters.bytes_to_append;
	AsyncStatus final_status = ASYNC_COMPLETED;

	if (state->step == MMAP_APPEND_OPEN) {
		wchar_t wide_path[MAX_PATH];
		if (MultiByteToWideChar(CP_UTF8, 0, state->parameters.file_path, -1,
								wide_path, MAX_PATH) == 0) {
			result->error =
				file_error_from_win32(GetLastError(), "Path conversion failed");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}

		state->file_handle = CreateFileW(wide_path,
										 GENERIC_READ | GENERIC_WRITE,
										 FILE_SHARE_READ, NULL, OPEN_ALWAYS,
										 FILE_ATTRIBUTE_NORMAL, NULL);
		if (state->file_handle == INVALID_HANDLE_VALUE) {
			result->error = file_open_error_win32(state->parameters.file_path,
												  "Failed to open file");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}

		LARGE_INTEGER size;
		if (!GetFileSizeEx(state->file_handle, &size)) {
			result->error = file_io_error_from_win32(GetLastError(),
													 "Failed to get file size");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}
		state->file_size = (uint64_t)size.QuadPart;
		state->step = MMAP_APPEND_EXTEND;
		return ASYNC_PENDING;
	}

	if (state->step == MMAP_APPEND_EXTEND) {
		uint64_t new_size =
			state->file_size + state->parameters.bytes_to_append;
		LARGE_INTEGER new_pos;
		new_pos.QuadPart = new_size;
		if (!SetFilePointerEx(state->file_handle, new_pos, NULL, FILE_BEGIN) ||
			!SetEndOfFile(state->file_handle)) {
			result->error = file_io_error_from_win32(GetLastError(),
													 "Failed to extend file");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}

		state->mapping_handle = CreateFileMappingW(state->file_handle, NULL,
												   PAGE_READWRITE, 0, 0, NULL);
		if (!state->mapping_handle) {
			result->error = file_io_error_from_win32(
				GetLastError(), "Failed to create file mapping");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}
		state->step = MMAP_APPEND_MAP;
		return ASYNC_PENDING;
	}

	// MMAP_APPEND_MAP: map the appended region and copy
	SYSTEM_INFO sys_info;
	GetSystemInfo(&sys_info);
	uint64_t granularity = sys_info.dwAllocationGranularity;
	uint64_t aligned_offset = (state->file_size / granularity) * granularity;
	uint64_t view_size =
		state->parameters.bytes_to_append + (state->file_size - aligned_offset);

	DWORD offset_high = (DWORD)(aligned_offset >> 32);
	DWORD offset_low = (DWORD)(aligned_offset & 0xFFFFFFFF);

	state->mapped_view = MapViewOfFile(state->mapping_handle, FILE_MAP_WRITE,
									   offset_high, offset_low, view_size);
	if (!state->mapped_view) {
		result->error = file_io_error_from_win32(
			GetLastError(), "Failed to map view for append");
		final_status = ASYNC_ERROR;
		goto cleanup;
	}

	void *write_ptr =
		(char *)state->mapped_view + (state->file_size - aligned_offset);
	fun_memory_copy(state->parameters.input, write_ptr,
					state->parameters.bytes_to_append);

	if (!FlushViewOfFile(state->mapped_view, view_size) ||
		!FlushFileBuffers(state->file_handle)) {
		result->error =
			file_io_error_from_win32(GetLastError(), "Flush failed");
		final_status = ASYNC_ERROR;
	}

cleanup:
	if (state->mapped_view)
		UnmapViewOfFile(state->mapped_view);
	if (state->mapping_handle)
		CloseHandle(state->mapping_handle);
	if (state->file_handle != INVALID_HANDLE_VALUE)
		CloseHandle(state->file_handle);
	void *mem = state;
	fun_memory_free(&mem);
	if (final_status == ASYNC_COMPLETED)
		file_adaptive_update(adaptive, bytes);
	return final_status;
}

// ------------------------------------------------------------------
// ring-based append
// ------------------------------------------------------------------

typedef struct {
	Append parameters;
	RingShared *shared;
	HANDLE file_handle;
	RingRequest request;
} RingAppendState;

static RingShared global_append_context = { 0 };

/*
 * Release the state of a request the ring has finished with. Called either
 * after ring_shared_unregister() returned or from the ring drain with the lock
 * held, so it must not touch the ring.
 */
static void release_ring_append_state(void *owner)
{
	RingAppendState *state = (RingAppendState *)owner;
	if (state->file_handle != INVALID_HANDLE_VALUE)
		CloseHandle(state->file_handle);
	void *mem = state;
	fun_memory_free(&mem);
}

static inline void destroy_ring_append(RingAppendState *state)
{
	ring_shared_unregister(state->shared, &state->request);
	release_ring_append_state(state);
}

static inline void finish_ring_append(AsyncResult *result)
{
	destroy_ring_append((RingAppendState *)result->state);
	result->state = NULL;
	result->poll = NULL;
}

static AsyncStatus poll_ring_append(AsyncResult *result)
{
	RingAppendState *state = result->state;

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
		finish_ring_append(result);
		return ASYNC_ERROR;
	}

	FileAdaptiveState *adaptive = state->parameters.adaptive;
	uint64_t bytes = state->parameters.bytes_to_append;
	if (FAILED(completion.ResultCode)) {
		status = ASYNC_ERROR;
		result->error = file_error_from_hresult(completion.ResultCode,
												"IoRing append failed");
	} else if (completion.Information < bytes) {
		/* A partial append is not a success. */
		status = ASYNC_ERROR;
		result->error = fun_error_result(ERROR_CODE_FILE_IO_FAILED,
										 "IoRing append incomplete");
	}
	finish_ring_append(result);
	if (status == ASYNC_COMPLETED)
		file_adaptive_update(adaptive, bytes);
	return status;
}

static AsyncResult create_ring_append(Append parameters)
{
	MemoryResult mem_result = fun_memory_allocate(sizeof(RingAppendState));
	if (fun_error_is_error(mem_result.error))
		return (AsyncResult){ .status = ASYNC_ERROR,
							  .error = mem_result.error };

	HANDLE file = INVALID_HANDLE_VALUE;
	ErrorResult setup_error =
		fun_error_result(ERROR_CODE_FILE_IO_FAILED, "Ring append setup failed");
	RingAppendState *state = (RingAppendState *)mem_result.value;
	state->shared = &global_append_context;
	state->file_handle = INVALID_HANDLE_VALUE;
	state->parameters = parameters;
	ring_shared_init_request(&state->request, release_ring_append_state, state);

	/*
	 * IORING_OP_WRITE needs version 3 (Windows 11 22H2+); a version-1 ring
	 * rejects BuildIoRingWriteFile with E_NOTIMPL.
	 */
	ErrorResult ensure = ring_shared_ensure(state->shared, IORING_VERSION_3);
	if (fun_error_is_error(ensure)) {
		setup_error = ensure;
		goto cleanup;
	}

	// Open with FILE_APPEND_DATA so the OS handles the offset atomically
	file = CreateFile(parameters.file_path, FILE_APPEND_DATA, FILE_SHARE_READ,
					  NULL, OPEN_ALWAYS, FILE_FLAG_OVERLAPPED, NULL);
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

	// offset = -1 means append (FILE_USE_FILE_POINTER_POSITION)
	HRESULT hr = BuildIoRingWriteFile(state->shared->handle, file_ref,
									  buffer_ref, parameters.bytes_to_append,
									  (UINT64)-1, FILE_WRITE_FLAGS_NONE,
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
		 * The built append may already be queued in the ring, and a later
		 * submit flushes it: freeing the state or closing the handle here would
		 * let that flush write through a closed handle from a freed buffer.
		 * Keep the request registered as cancelled and let the drain release it
		 * when the record arrives. If the entry was never submitted, no record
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
						  .poll = poll_ring_append,
						  .status = ASYNC_PENDING };

cleanup:
	destroy_ring_append(state);
	return (AsyncResult){ .status = ASYNC_ERROR, .error = setup_error };
}

// ------------------------------------------------------------------
// dispatch
// ------------------------------------------------------------------

AsyncResult fun_append_memory_to_file(Append parameters)
{
	if (!parameters.file_path || !parameters.input)
		return (AsyncResult){ .status = ASYNC_ERROR,
							  .error = ERROR_RESULT_NULL_POINTER };

	if (parameters.bytes_to_append == 0)
		return (AsyncResult){ .status = ASYNC_COMPLETED,
							  .error = ERROR_RESULT_NO_ERROR };

	FileMode mode = parameters.mode;
	if (mode == FILE_MODE_AUTO)
		mode = file_adaptive_choose(parameters.adaptive);

	if (mode == FILE_MODE_RING_BASED)
		return create_ring_append(parameters);

	MemoryResult mem_result = fun_memory_allocate(sizeof(MMapAppendState));
	if (fun_error_is_error(mem_result.error))
		return (AsyncResult){ .status = ASYNC_ERROR,
							  .error = mem_result.error };

	MMapAppendState *state = (MMapAppendState *)mem_result.value;
	*state = (MMapAppendState){ .parameters = parameters,
								.file_handle = INVALID_HANDLE_VALUE,
								.step = MMAP_APPEND_OPEN };

	return (AsyncResult){ .state = state,
						  .poll = poll_mmap_append,
						  .status = ASYNC_PENDING };
}
