#include "fileRead.h"
#include "fileAdaptive.h"
#include "file_error.h"
#include "fileHandle.h"

static DWORD get_allocation_granularity()
{
	SYSTEM_INFO si;
	GetSystemInfo(&si);
	return si.dwAllocationGranularity;
}

AsyncStatus poll_mmap(AsyncResult *result)
{
	MMapState *state = (MMapState *)result->state;
	uint64_t bytes = state->length;
	AsyncStatus final_status = ASYNC_COMPLETED;

	if (!state->mapping_handle) {
		if (GetFileType(state->file_handle) != FILE_TYPE_DISK) {
			result->error = ERROR_RESULT_FILE_NOT_REGULAR;
			final_status = ASYNC_ERROR;
			goto cleanup;
		}

		LARGE_INTEGER file_size;
		if (!GetFileSizeEx(state->file_handle, &file_size)) {
			result->error =
				file_io_error_from_win32(GetLastError(), "GetFileSizeEx error");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}

		/* A view past the end of the file faults on first access. The
		   constructor clamped the request, but the file may have shrunk. */
		uint64_t size = (uint64_t)file_size.QuadPart;
		if (state->offset > size || state->length > size - state->offset) {
			result->error = ERROR_RESULT_FILE_EOF;
			final_status = ASYNC_ERROR;
			goto cleanup;
		}

		state->mapping_handle = CreateFileMappingW(state->file_handle, NULL,
												   PAGE_READONLY, 0, 0, NULL);
		if (!state->mapping_handle) {
			result->error = file_io_error_from_win32(
				GetLastError(), "CreateFileMappingW error");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}
		return ASYNC_PENDING;
	}

	if (!state->mapped_view) {
		DWORD granularity = get_allocation_granularity();
		state->adjusted_offset = state->offset / granularity * granularity;
		DWORD offset_high = (DWORD)(state->adjusted_offset >> 32);
		DWORD offset_low = (DWORD)(state->adjusted_offset & 0xFFFFFFFF);
		SIZE_T view_size =
			state->length + (state->offset - state->adjusted_offset);

		state->mapped_view = MapViewOfFile(state->mapping_handle, FILE_MAP_READ,
										   offset_high, offset_low, view_size);
		if (!state->mapped_view) {
			result->error =
				file_io_error_from_win32(GetLastError(), "MapViewOfFile error");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}
		return ASYNC_PENDING;
	}

	BYTE *data_ptr =
		(BYTE *)state->mapped_view + (state->offset - state->adjusted_offset);
	voidResult copy_result =
		fun_memory_copy(data_ptr, state->dest, state->length);
	if (fun_error_is_error(copy_result.error)) {
		result->error = copy_result.error;
		final_status = ASYNC_ERROR;
	} else {
		*state->got = state->length;
	}

cleanup:
	if (state) {
		if (state->mapped_view)
			UnmapViewOfFile(state->mapped_view);
		if (state->mapping_handle)
			CloseHandle(state->mapping_handle);
		FileHandle *handle = state->handle;
		fun_memory_free((Memory *)&state);
		if (final_status == ASYNC_COMPLETED)
			file_adaptive_update(&handle->adaptive, bytes);
	}
	return final_status;
}
