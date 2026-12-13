---
name: fundamental-async
description: Async future operations with Fundamental Library - await with timeout, poll
license: MIT
compatibility: Complements fundamental-expert skill
metadata:
  author: fundamental-library
  version: "2.0"
  category: async-operations
  related: fundamental-file-io, fundamental-process
---

# Fundamental Library - Async Operations Skill

I provide copy-paste examples for async operations using the Fundamental Library.

---

## Quick Reference

| Task | Function | Notes |
|------|----------|-------|
| Await result (indefinite) | `fun_async_await(&r, -1)` | Blocks until complete or error |
| Await with timeout | `fun_async_await(&r, 500)` | Returns error on expiry |
| One-shot await | `fun_async_await(&r, 0)` | Polls once; a still-pending op is **cancelled** with `ASYNC_TIMEOUT` |
| Await all | `fun_async_await_all(arr, n, -1)` | Wait for multiple operations |
| Await by value (error only) | `fun_async_await_result(op, -1)` | Consumes the result; returns its `ErrorResult` |
| Check status | `r.status` | `ASYNC_PENDING / COMPLETED / ERROR` |
| Check error | `r.error.code` | `ERROR_CODE_ASYNC_TIMEOUT` on expiry |

**Status Values:**
- `ASYNC_PENDING` — Operation in progress
- `ASYNC_COMPLETED` — Operation finished successfully
- `ASYNC_ERROR` — Operation failed or timed out

---

## Task: Await Async Result

Block until an async operation completes.

```c
#include "async/async.h"
#include "file/file.h"
#include "memory/memory.h"

void async_await_example(void)
{
    MemoryResult mem_result = fun_memory_allocate(4096);
    if (fun_error_is_error(mem_result.error)) {
        return;
    }

    AsyncResult result = fun_read_file_in_memory((Read){
        .file_path = "data.txt",
        .output = mem_result.value,
        .bytes_to_read = 4096
    });

    /* Block indefinitely until complete */
    voidResult wr = fun_async_await(&result, -1);
    (void)wr;

    if (result.status == ASYNC_COMPLETED) {
        /* Success - use the data */
    } else if (result.status == ASYNC_ERROR) {
        /* Handle error */
    }

    fun_memory_free(&mem_result.value);
}
```

---

## Task: Await By Value (error only)

For a freshly created result whose status you never inspect, this keeps the call
site to one line. It takes the result **by value**, awaits it, and returns only
the error. The result is consumed: do not await or inspect your copy afterwards.

```c
#include "async/async.h"

void one_shot_example(void)
{
    /* Consumes the result; you get the error, not the status. */
    ErrorResult e = fun_async_await_result(fun_something(...), -1);

    if (fun_error_is_error(e)) {
        /* e.code is the operation's error or ERROR_CODE_ASYNC_TIMEOUT */
        return;
    }
}
```

---

## Task: Await With Timeout

Returns `ERROR_CODE_ASYNC_TIMEOUT` and sets `status = ASYNC_ERROR` on expiry.

```c
#include "async/async.h"

void await_with_timeout_example(AsyncResult *op)
{
    /* Wait up to 500 ms */
    voidResult wr = fun_async_await(op, 500);

    if (fun_error_is_error(wr.error)) {
        if (wr.error.code == ERROR_CODE_ASYNC_TIMEOUT) {
            /* Operation did not complete in time */
        }
        return;
    }

    /* op->status == ASYNC_COMPLETED here */
}
```

**Timeout semantics:**
- `-1` — block indefinitely
- `0` — one-shot: poll once; a still-pending op is cancelled with
`ASYNC_TIMEOUT`
- `> 0` — deadline in milliseconds from now

While the operation is pending, the await polls it: a short bounded burst first
(so multi-step operations finish without a timer delay), then about 1 ms between
polls, so a blocked wait uses almost no CPU instead of spinning. The first poll
is immediate. On Windows the sleep can round up to the ~15.6 ms timer tick.

---

## Task: Check Async Status

```c
#include "async/async.h"

void check_status_example(AsyncResult *result)
{
    switch (result->status) {
        case ASYNC_PENDING:
            /* Still running */
            break;
        case ASYNC_COMPLETED:
            /* Finished successfully */
            break;
        case ASYNC_ERROR:
            /* Failed — check result->error.code */
            break;
    }
}
```

---

## Task: Poll Async Operation

Drive the operation's poll function yourself when you want to interleave
other work. `fun_async_await(&result, 0)` is **not** a non-blocking poll: on
a still-pending operation it cancels it and reports
`ERROR_CODE_ASYNC_TIMEOUT`.

```c
#include "async/async.h"
#include "file/file.h"

void async_poll_example(void)
{
    AsyncResult result = fun_read_file_in_memory(params);

    while (result.status == ASYNC_PENDING) {
        /* Do other work while waiting... */

        /* One non-blocking step of the operation. */
        result.poll(&result);
    }

    if (result.status == ASYNC_COMPLETED) {
        /* Success */
    } else {
        /* Error — result.error.code for details */
    }
}
```

---

## Task: Await Multiple Operations

```c
#include "async/async.h"

void await_all_example(void)
{
    AsyncResult r1 = async_op_1();
    AsyncResult r2 = async_op_2();

    AsyncResult *all[2] = { &r1, &r2 };
    voidResult wr = fun_async_await_all(all, 2, -1);
    (void)wr;

    /* Both r1 and r2 are now COMPLETED or ERROR */
}
```

---

## Async Error Handling

```c
AsyncResult result = some_async_operation(params);
voidResult wr = fun_async_await(&result, -1);
(void)wr;

if (result.status == ASYNC_ERROR) {
    switch (result.error.code) {
        case ERROR_CODE_ASYNC_TIMEOUT:
            /* Timed out */
            break;
        default:
            /* Other error */
            break;
    }
    return 1;
}

/* Success path */
```

---

## See Also

- **[fundamental-process.md](fundamental-process.md)** — Spawn processes, capture output
- **[fundamental-file-io.md](fundamental-file-io.md)** — Async file operations
- **[async/async.h](../../include/async/async.h)** — Complete async API
