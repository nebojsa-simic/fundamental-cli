#include "fundamental/async/async.h"
#include "fundamental/error/error.h"

/* Arch-layer declarations (implemented per platform in arch/async/) */
extern unsigned long long arch_async_now_ms(void);
extern void arch_async_sleep_ms(unsigned int ms);

/*
 * Poll backoff for a still-pending operation. A short spin lets multi-step
 * poll implementations (e.g. file reads that yield for a few polls) finish
 * without a timer delay; after that the loop sleeps so a long wait does not
 * spin at 100% CPU. Note that Windows Sleep() can round a 1 ms request up to
 * the ~15.6 ms timer tick.
 */
#define ASYNC_POLL_SPIN_BUDGET 8
#define ASYNC_POLL_SLEEP_MS 1

static void set_timeout_error(AsyncResult *result)
{
	result->status = ASYNC_ERROR;
	result->error = ERROR_RESULT_ASYNC_TIMEOUT;
}

/*
 * Cancel a still-pending operation at its await deadline: pre-mark the
 * result with the timeout error and give the poll function one final call
 * so it can release the resources it owns, then re-assert the timeout
 * status/error so the deadline remains authoritative regardless of what
 * the final poll did.
 */
static void cancel_pending(AsyncResult *result)
{
	set_timeout_error(result);
	result->poll(result);
	set_timeout_error(result);
}

voidResult fun_async_await(AsyncResult *result, int timeout_ms)
{
	voidResult out;
	out.error = ERROR_RESULT_NO_ERROR;

	if (timeout_ms == 0) {
		result->status = result->poll(result);
		if (result->status == ASYNC_PENDING) {
			cancel_pending(result);
			out.error = ERROR_RESULT_ASYNC_TIMEOUT;
		} else if (result->status == ASYNC_ERROR) {
			out.error = result->error;
		}
		return out;
	}

	unsigned long long deadline = 0;
	if (timeout_ms > 0) {
		deadline = arch_async_now_ms() + (unsigned long long)timeout_ms;
	}

	unsigned int spins = 0;
	while (result->status == ASYNC_PENDING) {
		result->status = result->poll(result);

		if (result->status == ASYNC_PENDING) {
			if (timeout_ms > 0 && arch_async_now_ms() >= deadline) {
				cancel_pending(result);
				out.error = ERROR_RESULT_ASYNC_TIMEOUT;
				return out;
			}
			if (spins < ASYNC_POLL_SPIN_BUDGET) {
				spins++;
			} else {
				arch_async_sleep_ms(ASYNC_POLL_SLEEP_MS);
			}
		}
	}

	if (result->status == ASYNC_ERROR) {
		out.error = result->error;
	}
	return out;
}

/*
 * By-value sibling of fun_async_await(): the copy on the stack is driven to a
 * terminal state and only its error survives. The caller's copy is consumed by
 * contract - see the header comment.
 */
ErrorResult fun_async_await_result(AsyncResult result, int timeout_ms)
{
	return fun_async_await(&result, timeout_ms).error;
}

voidResult fun_async_await_all(AsyncResult **results, size_t count,
							   int timeout_ms)
{
	voidResult out;
	out.error = ERROR_RESULT_NO_ERROR;

	unsigned long long deadline = 0;
	if (timeout_ms > 0) {
		deadline = arch_async_now_ms() + (unsigned long long)timeout_ms;
	}

	unsigned int spins = 0;
	while (1) {
		int still_pending = 0;

		for (size_t i = 0; i < count; i++) {
			if (results[i]->status == ASYNC_PENDING) {
				results[i]->status = results[i]->poll(results[i]);
				if (results[i]->status == ASYNC_PENDING) {
					still_pending = 1;
				}
			}
		}

		if (!still_pending) {
			break;
		}

		if (timeout_ms == 0) {
			/* single pass — cancel all still-pending operations */
			for (size_t i = 0; i < count; i++) {
				if (results[i]->status == ASYNC_PENDING) {
					cancel_pending(results[i]);
					if (out.error.code == ERROR_CODE_NO_ERROR) {
						out.error = ERROR_RESULT_ASYNC_TIMEOUT;
					}
				}
			}
			return out;
		}

		if (timeout_ms > 0 && arch_async_now_ms() >= deadline) {
			for (size_t i = 0; i < count; i++) {
				if (results[i]->status == ASYNC_PENDING) {
					cancel_pending(results[i]);
					if (out.error.code == ERROR_CODE_NO_ERROR) {
						out.error = ERROR_RESULT_ASYNC_TIMEOUT;
					}
				}
			}
			return out;
		}

		if (spins < ASYNC_POLL_SPIN_BUDGET) {
			spins++;
		} else {
			arch_async_sleep_ms(ASYNC_POLL_SLEEP_MS);
		}
	}

	/* propagate first op error if no timeout error */
	if (out.error.code == ERROR_CODE_NO_ERROR) {
		for (size_t i = 0; i < count; i++) {
			if (results[i]->status == ASYNC_ERROR) {
				out.error = results[i]->error;
				break;
			}
		}
	}

	return out;
}
