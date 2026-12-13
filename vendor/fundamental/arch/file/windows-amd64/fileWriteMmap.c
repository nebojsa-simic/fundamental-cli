#include "fileWrite.h"
#include "fileAdaptive.h"
#include "file_error.h"

AsyncStatus poll_mmap_write(AsyncResult *result)
{
	MMapWriteState *state = (MMapWriteState *)result->state;
	FileHandle *handle = state->handle;
	uint64_t bytes = state->length;
	AsyncStatus final_status = ASYNC_COMPLETED;

	if (!state->file_extended) {
		if (GetFileType(state->file_handle) != FILE_TYPE_DISK) {
			/* Not a disk file (a pipe): the size is meaningless and no mapping
			   can be made. Report the documented "strategy cannot serve it"
			   failure instead of reading an indeterminate size. */
			result->error = fun_error_result(ERROR_CODE_FILE_IO_FAILED,
											 "Target is not a disk file");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}

		LARGE_INTEGER file_size = { 0 };
		if (!GetFileSizeEx(state->file_handle, &file_size)) {
			result->error = file_io_error_from_win32(GetLastError(),
													 "Failed to get file size");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}

		state->original_file_size = (uint64_t)file_size.QuadPart;
		if (handle->flags & FUN_FILE_APPEND)
			state->offset = state->original_file_size;

		if (state->offset > UINT64_MAX - state->length) {
			result->error = ERROR_RESULT_INTEGER_OVERFLOW;
			final_status = ASYNC_ERROR;
			goto cleanup;
		}
		uint64_t required_size = state->offset + state->length;

		if (required_size > state->original_file_size) {
			LARGE_INTEGER new_pos;
			new_pos.QuadPart = (LONGLONG)required_size;
			if (!SetFilePointerEx(state->file_handle, new_pos, NULL,
								  FILE_BEGIN) ||
				!SetEndOfFile(state->file_handle)) {
				result->error = file_io_error_from_win32(
					GetLastError(), "Failed to extend file");
				final_status = ASYNC_ERROR;
				goto cleanup;
			}
		}
		state->file_extended = true;
		return ASYNC_PENDING;
	}

	if (!state->mapping_handle) {
		state->mapping_handle = CreateFileMappingW(state->file_handle, NULL,
												   PAGE_READWRITE, 0, 0, NULL);
		if (!state->mapping_handle) {
			result->error = file_io_error_from_win32(
				GetLastError(), "Failed to create file mapping");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}
		return ASYNC_PENDING;
	}

	if (!state->mapped_view) {
		SYSTEM_INFO sys_info;
		GetSystemInfo(&sys_info);
		uint64_t granularity = sys_info.dwAllocationGranularity;
		state->adjusted_offset = state->offset / granularity * granularity;
		uint64_t view_size =
			state->length + (state->offset - state->adjusted_offset);
		DWORD offset_high = (DWORD)(state->adjusted_offset >> 32);
		DWORD offset_low = (DWORD)(state->adjusted_offset & 0xFFFFFFFF);

		state->mapped_view = MapViewOfFile(state->mapping_handle,
										   FILE_MAP_WRITE, offset_high,
										   offset_low, (SIZE_T)view_size);
		if (!state->mapped_view) {
			result->error = file_io_error_from_win32(
				GetLastError(), "Failed to map view of file");
			final_status = ASYNC_ERROR;
			goto cleanup;
		}

		uint64_t actual_offset = state->offset - state->adjusted_offset;
		void *write_location = (char *)state->mapped_view + actual_offset;
		fun_memory_copy((Memory)state->src, write_location, state->length);

		/* Hand the view's pages to the file cache before unmapping. The durable
		   step (FlushFileBuffers) belongs to fun_file_flush, not to every
		   write. */
		if (!FlushViewOfFile(state->mapped_view, (SIZE_T)view_size)) {
			result->error = file_io_error_from_win32(GetLastError(),
													 "Failed to flush view");
			final_status = ASYNC_ERROR;
		}
	}

cleanup:
	if (state->mapped_view)
		UnmapViewOfFile(state->mapped_view);
	if (state->mapping_handle)
		CloseHandle(state->mapping_handle);
	fun_memory_free((Memory *)&state);
	if (final_status == ASYNC_COMPLETED)
		file_adaptive_update(&handle->adaptive, bytes);
	return final_status;
}
