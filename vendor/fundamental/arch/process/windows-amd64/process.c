#include "fundamental/process/process.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define WIN_PROCESS_COMMAND_LINE_CAPACITY 4096

/* ------------------------------------------------------------------
 * Bounded command-line writer (MSVC CRT / CommandLineToArgvW rules).
 * Tracks the escaped command-line length clamped at the buffer
 * capacity so the destination is never overrun.
 * ------------------------------------------------------------------ */
typedef struct {
	char *buffer;
	size_t capacity;
	size_t length;
} WinProcessCommandLine;

static void win_process_cmdline_emit_char(WinProcessCommandLine *cl, char c)
{
	if (cl->length >= cl->capacity)
		return;
	cl->buffer[cl->length++] = c;
}

static void win_process_cmdline_emit_backslashes(WinProcessCommandLine *cl,
												 size_t count)
{
	for (size_t i = 0; i < count && cl->length < cl->capacity; i++) {
		cl->buffer[cl->length++] = '\\';
	}
}

static bool win_process_argument_needs_quoting(const char *argument)
{
	if (*argument == '\0')
		return true;
	for (const char *p = argument; *p != '\0'; p++) {
		if (*p == ' ' || *p == '\t' || *p == '"')
			return true;
	}
	return false;
}

static void win_process_cmdline_append_argument(WinProcessCommandLine *cl,
												const char *argument)
{
	if (!win_process_argument_needs_quoting(argument)) {
		for (const char *p = argument; *p != '\0'; p++)
			win_process_cmdline_emit_char(cl, *p);
		return;
	}

	win_process_cmdline_emit_char(cl, '"');
	const char *p = argument;
	while (*p != '\0' && cl->length < cl->capacity) {
		size_t backslashes = 0;
		while (*p == '\\') {
			backslashes++;
			p++;
		}
		if (*p == '"') {
			/* 2n+1 backslashes followed by the literal quote */
			win_process_cmdline_emit_backslashes(cl, backslashes * 2 + 1);
			win_process_cmdline_emit_char(cl, '"');
			p++;
		} else if (*p == '\0') {
			/* 2n backslashes before the closing quote */
			win_process_cmdline_emit_backslashes(cl, backslashes * 2);
			break;
		} else {
			win_process_cmdline_emit_backslashes(cl, backslashes);
			win_process_cmdline_emit_char(cl, *p);
			p++;
		}
	}
	win_process_cmdline_emit_char(cl, '"');
}

static void win_process_cleanup_pipes(HANDLE *stdout_read, HANDLE *stdout_write,
									  HANDLE *stderr_read, HANDLE *stderr_write)
{
	HANDLE *handles[4] = { stdout_read, stdout_write, stderr_read,
						   stderr_write };
	for (int i = 0; i < 4; i++) {
		if (*handles[i] != NULL) {
			CloseHandle(*handles[i]);
			*handles[i] = NULL;
		}
	}
}

/* ------------------------------------------------------------------
 * Internal handle layout stored in ProcessResult->_handle.
 * We allocate a small struct on the heap — the only internal allocation
 * in this module, necessary to hold multiple OS handles across calls.
 * ------------------------------------------------------------------ */
typedef struct {
	HANDLE hProcess;
	HANDLE hThread;
	HANDLE hStdout;
	HANDLE hStderr;
} WinProcHandles;

static AsyncStatus win_process_poll(AsyncResult *result)
{
	ProcessResult *out = (ProcessResult *)result->state;
	if (out == NULL || out->_handle == NULL) {
		return ASYNC_ERROR;
	}

	WinProcHandles *h = (WinProcHandles *)out->_handle;

	DWORD exit_code = 0;
	if (!GetExitCodeProcess(h->hProcess, &exit_code)) {
		return ASYNC_ERROR;
	}

	if (exit_code == STILL_ACTIVE) {
		return ASYNC_PENDING;
	}

	/* Process has exited — drain pipes */
	out->exit_code = (int)exit_code;

	if (h->hStdout != NULL && out->stdout_data != NULL) {
		DWORD bytes_read = 0;
		DWORD available = 0;
		while (PeekNamedPipe(h->hStdout, NULL, 0, NULL, &available, NULL) &&
			   available > 0 && out->stdout_length < out->stdout_capacity) {
			DWORD to_read = (DWORD)(out->stdout_capacity - out->stdout_length);
			if (to_read > available)
				to_read = available;
			if (!ReadFile(h->hStdout, out->stdout_data + out->stdout_length,
						  to_read, &bytes_read, NULL))
				break;
			out->stdout_length += bytes_read;
		}
		CloseHandle(h->hStdout);
		h->hStdout = NULL;
	}

	if (h->hStderr != NULL && out->stderr_data != NULL) {
		DWORD bytes_read = 0;
		DWORD available = 0;
		while (PeekNamedPipe(h->hStderr, NULL, 0, NULL, &available, NULL) &&
			   available > 0 && out->stderr_length < out->stderr_capacity) {
			DWORD to_read = (DWORD)(out->stderr_capacity - out->stderr_length);
			if (to_read > available)
				to_read = available;
			if (!ReadFile(h->hStderr, out->stderr_data + out->stderr_length,
						  to_read, &bytes_read, NULL))
				break;
			out->stderr_length += bytes_read;
		}
		CloseHandle(h->hStderr);
		h->hStderr = NULL;
	}

	result->status = ASYNC_COMPLETED;
	return ASYNC_COMPLETED;
}

AsyncResult fun_process_arch_spawn(const char *executable, const char **args,
								   const ProcessSpawnOptions *options,
								   ProcessResult *out)
{
	(void)options;

	AsyncResult result;
	result.poll = win_process_poll;
	result.state = out;
	result.status = ASYNC_PENDING;
	result.error = ERROR_RESULT_NO_ERROR;

	/* Reset output fields */
	out->stdout_length = 0;
	out->stderr_length = 0;
	out->exit_code = 0;

	SECURITY_ATTRIBUTES sa = { 0 };
	sa.nLength = sizeof(SECURITY_ATTRIBUTES);
	sa.bInheritHandle = TRUE;

	HANDLE stdout_read = NULL, stdout_write = NULL;
	HANDLE stderr_read = NULL, stderr_write = NULL;

	if (!CreatePipe(&stdout_read, &stdout_write, &sa, 0)) {
		result.status = ASYNC_ERROR;
		result.error = fun_error_result(ERROR_CODE_PROCESS_SPAWN_FAILED,
										"Failed to create stdout pipe");
		return result;
	}
	if (!CreatePipe(&stderr_read, &stderr_write, &sa, 0)) {
		win_process_cleanup_pipes(&stdout_read, &stdout_write, &stderr_read,
								  &stderr_write);
		result.status = ASYNC_ERROR;
		result.error = fun_error_result(ERROR_CODE_PROCESS_SPAWN_FAILED,
										"Failed to create stderr pipe");
		return result;
	}

	SetHandleInformation(stdout_read, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(stderr_read, HANDLE_FLAG_INHERIT, 0);

	/* Build command line: the executable token is always quoted and each
	 * argument is quoted/escaped per MSVC CRT rules into a bounded buffer. */
	char cmd_line[WIN_PROCESS_COMMAND_LINE_CAPACITY];
	WinProcessCommandLine cl = { .buffer = cmd_line,
								 .capacity = sizeof(cmd_line),
								 .length = 0 };
	win_process_cmdline_emit_char(&cl, '"');
	for (const char *p = executable; *p != '\0'; p++)
		win_process_cmdline_emit_char(&cl, *p);
	win_process_cmdline_emit_char(&cl, '"');
	if (args != NULL) {
		for (int i = 1; args[i] != NULL && cl.length < cl.capacity; i++) {
			win_process_cmdline_emit_char(&cl, ' ');
			win_process_cmdline_append_argument(&cl, args[i]);
		}
	}
	if (cl.length + 1 > cl.capacity) {
		win_process_cleanup_pipes(&stdout_read, &stdout_write, &stderr_read,
								  &stderr_write);
		result.status = ASYNC_ERROR;
		result.error = fun_error_result(ERROR_CODE_BUFFER_TOO_SMALL,
										"Command line too long");
		return result;
	}
	cmd_line[cl.length] = '\0';

	STARTUPINFOA si = { 0 };
	si.cb = sizeof(STARTUPINFOA);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	si.hStdOutput = stdout_write;
	si.hStdError = stderr_write;

	PROCESS_INFORMATION pi = { 0 };

	if (!CreateProcessA(NULL, cmd_line, NULL, NULL, TRUE, 0, NULL, NULL, &si,
						&pi)) {
		DWORD err = GetLastError();
		win_process_cleanup_pipes(&stdout_read, &stdout_write, &stderr_read,
								  &stderr_write);
		result.status = ASYNC_ERROR;
		if (err == ERROR_FILE_NOT_FOUND) {
			result.error = fun_error_result(ERROR_CODE_PROCESS_NOT_FOUND,
											"Executable not found");
		} else {
			result.error = fun_error_result(ERROR_CODE_PROCESS_SPAWN_FAILED,
											"Failed to create process");
		}
		return result;
	}

	/* Close the inherited write ends now and NULL them so the shared
	 * cleanup helper skips them on the post-spawn failure path. */
	if (stdout_write != NULL) {
		CloseHandle(stdout_write);
		stdout_write = NULL;
	}
	if (stderr_write != NULL) {
		CloseHandle(stderr_write);
		stderr_write = NULL;
	}

	/* Store handles — use caller's _handle field with a stack-local struct.
	 * We allocate with LocalAlloc (Windows heap, no stdlib) to persist
	 * across poll calls. */
	WinProcHandles *h =
		(WinProcHandles *)LocalAlloc(LMEM_ZEROINIT, sizeof(WinProcHandles));
	if (h == NULL) {
		TerminateProcess(pi.hProcess, 1);
		if (pi.hProcess != NULL) {
			CloseHandle(pi.hProcess);
			pi.hProcess = NULL;
		}
		if (pi.hThread != NULL) {
			CloseHandle(pi.hThread);
			pi.hThread = NULL;
		}
		win_process_cleanup_pipes(&stdout_read, &stdout_write, &stderr_read,
								  &stderr_write);
		result.status = ASYNC_ERROR;
		result.error = fun_error_result(ERROR_CODE_PROCESS_SPAWN_FAILED,
										"Failed to allocate process handles");
		return result;
	}

	h->hProcess = pi.hProcess;
	h->hThread = pi.hThread;
	h->hStdout = stdout_read;
	h->hStderr = stderr_read;
	out->_handle = h;

	return result;
}

voidResult fun_process_arch_terminate(ProcessResult *out)
{
	voidResult r;
	r.error = ERROR_RESULT_NO_ERROR;

	if (out->_handle == NULL) {
		return r;
	}

	WinProcHandles *h = (WinProcHandles *)out->_handle;
	if (h->hProcess != NULL) {
		if (!TerminateProcess(h->hProcess, 1)) {
			r.error = fun_error_result(ERROR_CODE_PROCESS_TERMINATE_FAILED,
									   "Failed to terminate process");
		}
	}
	return r;
}

voidResult fun_process_arch_free(ProcessResult *out)
{
	voidResult r;
	r.error = ERROR_RESULT_NO_ERROR;

	if (out->_handle == NULL) {
		return r;
	}

	WinProcHandles *h = (WinProcHandles *)out->_handle;

	if (h->hStdout != NULL) {
		CloseHandle(h->hStdout);
		h->hStdout = NULL;
	}
	if (h->hStderr != NULL) {
		CloseHandle(h->hStderr);
		h->hStderr = NULL;
	}
	if (h->hThread != NULL) {
		CloseHandle(h->hThread);
		h->hThread = NULL;
	}
	if (h->hProcess != NULL) {
		CloseHandle(h->hProcess);
		h->hProcess = NULL;
	}

	LocalFree(h);
	out->_handle = NULL;
	return r;
}
