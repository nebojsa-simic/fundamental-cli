#pragma once
#include "../error/error.h"
#include <stddef.h>

typedef enum { ASYNC_PENDING, ASYNC_COMPLETED, ASYNC_ERROR } AsyncStatus;

typedef struct AsyncResult AsyncResult;
typedef AsyncStatus (*AsyncPollFn)(AsyncResult *result);

struct AsyncResult {
	AsyncPollFn poll;
	void *state;
	AsyncStatus status;
	ErrorResult error;
};

/*
 * Wait until result completes or timeout_ms elapses.
 *   timeout_ms = -1 : block indefinitely
 *   timeout_ms =  0 : poll once and return immediately; if the operation is
 *                     still pending, it is cancelled (see below)
 *   timeout_ms >  0 : wait up to timeout_ms milliseconds
 *
 * While the result is pending the await polls it. A short bounded spin lets
 * multi-step operations finish immediately; if the operation is still
 * pending, the await then sleeps briefly between polls so a blocked wait
 * does not burn CPU. The first poll is immediate. The deadline clock and the
 * sleep are both tick-quantized (Windows rounds 1 ms up to the ~15.6 ms timer
 * tick), so a pending wait can return up to one tick before or after its
 * deadline.
 *
 * On timeout: result->status is set to ASYNC_ERROR,
 * result->error is set to ERROR_RESULT_ASYNC_TIMEOUT,
 * and that error is returned. The operation is then cancelled: the poll
 * function is invoked exactly one more time with the timeout error
 * pre-marked in result->error so it can release the resources it owns;
 * implementations detect this by checking
 * result->error.code == ERROR_CODE_ASYNC_TIMEOUT at entry. The timeout
 * status/error are re-asserted afterwards. Poll functions that own no
 * resources (or ignore the marker) need no changes, though an
 * implementation that ignores the marker still receives the extra final
 * poll, which may advance a non-network operation (e.g. a process poll)
 * one step before the timeout is returned. A result that timed
 * out is terminal and must not be polled again by the caller.
 */
CanReturnError(void) fun_async_await(AsyncResult *result, int timeout_ms);

/*
 * Await a result by value and return only its error.
 *
 * Convenience over fun_async_await() for a freshly created result whose status
 * the caller does not need to inspect afterwards:
 *
 *   ErrorResult e = fun_async_await_result(fun_file_open(&h, p, flags, mode), -1);
 *   if (fun_error_is_error(e)) { report(e); return; }
 *
 * The result is consumed. A completed operation has already released what its
 * state pointed at, so the AsyncResult the caller holds must not be awaited,
 * polled or inspected afterwards - use fun_async_await() when the result has
 * to stay observable. Byte counts are unaffected: they travel through the
 * operation's own size_t pointer arguments.
 *
 * @param result      Result to await, taken by value.
 * @param timeout_ms  -1 blocks indefinitely, 0 polls once and cancels a still
 *                    pending operation, >0 waits that many milliseconds.
 * @return ERROR_RESULT_NO_ERROR when the operation completed; the operation's
 *         own error, or ERROR_RESULT_ASYNC_TIMEOUT, otherwise.
 */
ErrorResult fun_async_await_result(AsyncResult result, int timeout_ms);

/*
 * Wait until all results complete or timeout_ms elapses.
 * Timeout applies as wall-clock across all results.
 * Each pending result gets the same bounded spin, then sleep between polls, as
 * fun_async_await. Any result still pending at deadline is cancelled (see
 * fun_async_await) and set to ASYNC_ERROR / ERROR_RESULT_ASYNC_TIMEOUT.
 * Returns the first timeout error encountered.
 */
CanReturnError(void)
	fun_async_await_all(AsyncResult **results, size_t count, int timeout_ms);
