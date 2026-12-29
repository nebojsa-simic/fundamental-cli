#ifndef LIBRARY_PROCESS_H
#define LIBRARY_PROCESS_H

#include <stddef.h>

#include "../async/async.h"
#include "../error/error.h"

/*
 * Process Module
 *
 * Asynchronous process spawning. Depends on the async module for its
 * future/await mechanism. All output memory is caller-allocated.
 *
 * Typical usage:
 *
 *   char out_buf[4096], err_buf[1024];
 *   ProcessResult proc = {
 *       .stdout_data     = out_buf,
 *       .stdout_capacity = sizeof(out_buf),
 *       .stderr_data     = err_buf,
 *       .stderr_capacity = sizeof(err_buf),
 *   };
 *
 *   AsyncResult ar = fun_process_spawn(exe, args, NULL, &proc);
 *   fun_async_await(&ar, -1);
 *   // proc.stdout_length, proc.stderr_length, proc.exit_code now valid
 *   fun_process_free(&proc);
 */

/* ------------------------------------------------------------------
 * ProcessSpawnOptions — optional spawn configuration
 * ------------------------------------------------------------------ */
typedef struct {
	const char **environment; /* NULL-terminated env vars; NULL = inherit */
	int inherit_environment; /* non-zero = inherit parent environment     */
} ProcessSpawnOptions;

/* ------------------------------------------------------------------
 * ProcessResult — caller-allocated output type.
 * Set stdout_data/stdout_capacity and stderr_data/stderr_capacity before
 * calling fun_process_spawn. The library fills in lengths and exit_code
 * on completion. _handle is set on successful spawn and NULL on failure.
 * ------------------------------------------------------------------ */
typedef struct {
	void *_handle; /* opaque OS handle; for terminate/free only   */
	char *stdout_data; /* caller-provided buffer                      */
	size_t stdout_capacity; /* size of stdout_data buffer                  */
	size_t stdout_length; /* bytes written on completion                 */
	char *stderr_data; /* caller-provided buffer                      */
	size_t stderr_capacity; /* size of stderr_data buffer                  */
	size_t stderr_length; /* bytes written on completion                 */
	int exit_code; /* process exit code on completion             */
} ProcessResult;

/* ------------------------------------------------------------------
 * fun_process_spawn — launch a process asynchronously.
 *
 * On success returns an AsyncResult in ASYNC_PENDING state immediately
 * with out->_handle set before returning (usable for terminate/free).
 * For a non-NULL out, failure returns ASYNC_ERROR synchronously with
 * out->_handle NULL. Pre-spawn failures (NULL executable, executable not
 * found, Windows command line too long including
 * ERROR_CODE_BUFFER_TOO_SMALL, pipe/spawn failure) leave no child started;
 * a post-spawn handle-allocation failure terminates the started child and
 * returns ASYNC_ERROR with _handle NULL.
 * On completion (after fun_async_await), out->stdout_length,
 * out->stderr_length, and out->exit_code are filled.
 *
 * args: NULL-terminated array; NULL means no arguments. args[0] is the
 * program name and is not delivered as an argument: argv[1..] receive
 * args[1..], and child argv[0] is platform-defined (the executable token
 * on Windows, args[0] on Linux). For every i >= 1, args[i] is delivered
 * as exactly one verbatim argument (argv[i]) on all platforms, byte-exact
 * for ASCII and characters representable in the active Windows ANSI code
 * page used by CreateProcessA (Linux passes raw bytes; Windows non-ASCII
 * conversion is out of scope). On Windows, a quoted and escaped command
 * line that does not fit the spawn command-line capacity fails with
 * ERROR_CODE_BUFFER_TOO_SMALL instead of truncating.
 * options: NULL uses defaults (inherit parent environment).
 * ------------------------------------------------------------------ */
AsyncResult fun_process_spawn(const char *executable, const char **args,
							  const ProcessSpawnOptions *options,
							  ProcessResult *out);

/* ------------------------------------------------------------------
 * fun_process_terminate — forcefully kill a running process.
 * Safe to call before fun_async_await completes.
 * ------------------------------------------------------------------ */
CanReturnError(void) fun_process_terminate(ProcessResult *out);

/* ------------------------------------------------------------------
 * fun_process_free — release all OS handles associated with the process.
 * Call after fun_async_await completes (or after terminate).
 * ------------------------------------------------------------------ */
CanReturnError(void) fun_process_free(ProcessResult *out);

#endif /* LIBRARY_PROCESS_H */
