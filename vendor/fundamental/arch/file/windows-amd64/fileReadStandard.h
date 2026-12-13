#pragma once

/*
 * UNREFERENCED: no build script compiles this header today; the Windows read
 * path selects mmap, and slice 5 of issue #18 removes the strategy switch
 * entirely. Kept consistent with the error taxonomy until then.
 */

#include <windows.h>
#include "fundamental/file/file.h"
#include "file_error.h"

typedef struct {
	Read parameters;
	HANDLE file_handle;
	bool file_opened;
} StandardReadState;

static AsyncStatus poll_standard_read(AsyncResult *result)
{
	StandardReadState *state = (StandardReadState *)result->state;

	if (!state->file_opened) {
		wchar_t wide_path_buffer[MAX_PATH];
		int chars_converted =
			MultiByteToWideChar(CP_UTF8, 0, state->parameters.file_path, -1,
								wide_path_buffer, MAX_PATH);
		if (chars_converted == 0) {
			result->error = file_error_from_win32(GetLastError(),
												  "MultiByteToWideChar error");
			goto cleanup;
		}

		state->file_handle = CreateFileW(wide_path_buffer, GENERIC_READ,
										 FILE_SHARE_READ, NULL, OPEN_EXISTING,
										 FILE_ATTRIBUTE_NORMAL, NULL);
		if (state->file_handle == INVALID_HANDLE_VALUE) {
			result->error = file_open_error_win32(state->parameters.file_path,
												  "CreateFileW error");
			goto cleanup;
		}

		state->file_opened = true;
		return ASYNC_PENDING;
	}

	LARGE_INTEGER distance_to_move;
	LARGE_INTEGER new_position;
	distance_to_move.QuadPart = state->parameters.offset;

	if (!SetFilePointerEx(state->file_handle, distance_to_move, &new_position,
						  FILE_BEGIN)) {
		result->error =
			file_io_error_from_win32(GetLastError(), "SetFilePointerEx error");
		goto cleanup;
	}

	DWORD bytes_read = 0;
	if (!ReadFile(state->file_handle, state->parameters.output,
				  (DWORD)state->parameters.bytes_to_read, &bytes_read, NULL)) {
		result->error =
			file_io_error_from_win32(GetLastError(), "ReadFile error");
		goto cleanup;
	}

	fun_memory_free((Memory *)&state);
	CloseHandle(state->file_handle);

	result->error = ERROR_RESULT_NO_ERROR;
	return ASYNC_COMPLETED;

cleanup:
	if (state) {
		if (state->file_handle != INVALID_HANDLE_VALUE) {
			CloseHandle(state->file_handle);
		}
		fun_memory_free((Memory *)&state);
	}
	return ASYNC_ERROR;
}

static AsyncResult create_standard_read(Read parameters)
{
	StandardReadState *state =
		(StandardReadState *)fun_memory_allocate(sizeof(StandardReadState))
			.value;
	*state = (StandardReadState){ .parameters = parameters,
								  .file_handle = INVALID_HANDLE_VALUE,
								  .file_opened = false };

	return (AsyncResult){
		.state = state,
		.poll = poll_standard_read,
		.status = ASYNC_PENDING,
	};
}
