#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "../memory/memory.h"
#include "../string/string.h"
#include "../error/error.h"
#include "../async/async.h"

// ------------------------------------------------------------------
// File I/O Core Types
// ------------------------------------------------------------------

/*
 * I/O strategy for a read, write or append.
 *
 * FILE_MODE_AUTO        - Follow the caller's FileAdaptiveState EMA: below
 *                         FILE_IOPS_DB_THRESHOLD mmap, above io_uring/IoRing.
 * FILE_MODE_MMAP        - Map the requested range and copy. Needs no ring.
 * FILE_MODE_RING_BASED  - Submit to the process-wide ring. There is NO
 *                         fallback: if io_uring_setup (Linux) or CreateIoRing
 *                         (Windows) is refused or unavailable - hardened
 *                         kernels, container seccomp profiles, Windows builds
 *                         before 22000 - the operation fails with the platform
 *                         error instead of degrading to a synchronous path.
 *
 * These strategies and thresholds are measured. Read AGENTS.md ("File I/O: the
 * read/write strategies are measured, not incidental") before changing the
 * strategy set or adding a synchronous read/write mechanism.
 */
typedef enum {
	FILE_MODE_AUTO,
	FILE_MODE_MMAP,
	FILE_MODE_RING_BASED,
} FileMode;

/*
 * Controls how writes are flushed to storage.
 *
 * FILE_DURABILITY_ASYNC  - Default. Data lands in page cache; fastest but
 *                          may be lost on crash before OS flushes to disk.
 * FILE_DURABILITY_SYNC   - fsync()/FlushFileBuffers() after the write, so data
 *                          is on disk when the operation reports completion.
 *                          With FILE_MODE_MMAP the view is unmapped first; the
 *                          mapping hand-off (FlushViewOfFile) always happens in
 *                          the write strategy.
 * FILE_DURABILITY_FULL   - Same call as SYNC on the file path: fsync()/
 *                          FlushFileBuffers() (data and metadata).
 */
typedef enum {
	FILE_DURABILITY_ASYNC = 0, /* default - page cache only */
	FILE_DURABILITY_SYNC, /* fsync/FlushFileBuffers after write */
	FILE_DURABILITY_FULL, /* fsync/FlushFileBuffers (data + metadata) */
} FileDurabilityMode;

// Per-handle EMA state for adaptive mode switching.
// Zero-initialise before first use; pass NULL to disable tracking.
// The fields are atomic so concurrent positioned operations on one FileHandle
// do not race: two updates are last-writer-wins, which can only make the
// strategy estimate older, never corrupt a transfer.
typedef struct {
	_Atomic float iops_ema; // exponential moving average of ops/sec
	_Atomic float bytes_ema; // exponential moving average of bytes/sec
	_Atomic uint64_t last_op_ns; // monotonic timestamp of last completed op (ns)
} FileAdaptiveState;

// ------------------------------------------------------------------
// Caller-owned file handle
// ------------------------------------------------------------------

/*
 * Access and target policy for fun_file_open().
 *
 * FUN_FILE_READ            - the handle serves read_at / read_whole.
 * FUN_FILE_WRITE           - the handle serves write_at / flush; creates the
 *                            target unless FUN_FILE_REQUIRE_EXISTING is set.
 * FUN_FILE_FOLLOW_LINKS    - resolve symbolic links and accept a non-regular
 *                            target the platform can open. Without it a link or
 *                            non-regular target is refused.
 * FUN_FILE_REQUIRE_EXISTING- never create; a missing target is an error.
 * FUN_FILE_TRUNCATE        - empty the target when the open completes.
 * FUN_FILE_APPEND          - write_at takes its offset from the end of the
 *                            file; a non-zero offset is rejected.
 */
typedef enum {
	FUN_FILE_READ = 1 << 0,
	FUN_FILE_WRITE = 1 << 1,
	FUN_FILE_FOLLOW_LINKS = 1 << 2,
	FUN_FILE_REQUIRE_EXISTING = 1 << 3,
	FUN_FILE_TRUNCATE = 1 << 4,
	FUN_FILE_APPEND = 1 << 5,
} FunFileFlags;

/*
 * A caller-owned file object. Zero-initialise it and pass it to
 * fun_file_open(); do not move or copy it, and do not close it while an
 * operation on it is still pending - a copy or a close-while-pending hands the
 * same descriptor to two owners. `native_handle` is platform-private (fd or
 * HANDLE) - never use it directly.
 *
 * The handle owns the adaptive EMA, so read_at / write_at take no mode: the
 * FileMode chosen at open is used for every operation, and a
 * FILE_MODE_AUTO handle consults `adaptive` per operation. fun_file_close()
 * clears the whole handle, including that history.
 *
 * On Linux a target created by this call is created 0644 (masked by umask),
 * matching the one-shot functions.
 */
typedef struct FileHandle {
	intptr_t native_handle;
	bool is_open;
	FunFileFlags flags;
	FileMode mode;
	/* Set when a cancelled one-shot ring request owns the native: the release
	   closes it, so fun_file_close must only reset the handle. Internal. */
	bool ring_owns_native;
	FileAdaptiveState adaptive;
} FileHandle;

/*
 * Open a file into a handle.
 *
 * Returns a terminal AsyncResult: ASYNC_COMPLETED on success, ASYNC_ERROR with
 * a documented file error otherwise. An already-open handle is refused with
 * ERROR_CODE_FILE_INVALID_ARGUMENT. A read-only open never creates the target.
 */
AsyncResult fun_file_open(FileHandle *h, String path, FunFileFlags flags,
						  FileMode mode);

/* Size of the open file, from the handle (fstat / GetFileSizeEx). */
AsyncResult fun_file_size_of(FileHandle *h, uint64_t *size);

/*
 * Read up to `capacity` bytes at `offset` into `dest`.
 *
 * `*got` is the number of bytes delivered and is written only on success.
 * For a regular file the request is clamped to the bytes that remain, so
 * `*got < capacity` means the end of the file was reached and `*got == 0`
 * means the read started at or past it. For a target whose size is unknown
 * (a pipe) `capacity` is requested and the actual count is reported.
 * `*got` is meaningful only once the result is terminal.
 */
AsyncResult fun_file_read_at(FileHandle *h, uint64_t offset, void *dest,
							 size_t capacity, size_t *got);

/*
 * Write `length` bytes at `offset`, extending the file when needed.
 * ASYNC_COMPLETED means exactly `length` bytes were written.
 * On FUN_FILE_APPEND handles `offset` must be 0; the data is written at the end
 * of the file as observed when the write starts.
 */
AsyncResult fun_file_write_at(FileHandle *h, uint64_t offset, const void *src,
							  size_t length);

/*
 * Read the file from offset 0 into `dest`, reporting the byte count in
 * `*total`. Fails with ERROR_CODE_BUFFER_TOO_SMALL when the file is longer than
 * the capacity fun_memory_size() reports for `dest`, without copying a prefix.
 */
AsyncResult fun_file_read_whole(FileHandle *h, Memory dest, size_t *total);

/*
 * Apply durability to the handle. FILE_DURABILITY_ASYNC completes without a
 * syscall; SYNC and FULL issue fsync() / FlushFileBuffers() and complete only
 * when the platform call succeeds. A synchronous mode on a read-only handle is
 * refused.
 */
AsyncResult fun_file_flush(FileHandle *h, FileDurabilityMode mode);

/*
 * Release the handle. Completion records still registered for the handle are
 * drained first; if a cancelled transfer still references it the close fails
 * with ERROR_CODE_FILE_IO_FAILED and the handle stays open (retry after a
 * later ring operation of the same kind). Closing a closed handle reports
 * ERROR_CODE_FILE_NOT_OPEN.
 */
AsyncResult fun_file_close(FileHandle *h);

typedef struct Read {
	String file_path; // REQUIRED - Path to file
	Memory output; // REQUIRED - Pre-allocated buffer
	uint64_t bytes_to_read; // REQUIRED - Exact bytes to read
	uint64_t offset; // OPTIONAL - Default 0
	FileMode mode; // OPTIONAL - Default AUTO
	FileAdaptiveState *adaptive; // OPTIONAL - Pass to enable adaptive switching
} Read;

typedef struct Write {
	String file_path; // REQUIRED - Path to file
	Memory input; // REQUIRED - Data to write
	uint64_t bytes_to_write; // REQUIRED - Exact bytes to write
	uint64_t offset; // OPTIONAL - Default 0
	FileMode mode; // OPTIONAL - Default AUTO
	FileDurabilityMode durability_mode; // OPTIONAL - Default ASYNC
	FileAdaptiveState *adaptive; // OPTIONAL - Pass to enable adaptive switching
} Write;

typedef struct Append {
	String file_path; // REQUIRED - Path to file
	Memory input; // REQUIRED - Data to append
	uint64_t bytes_to_append; // REQUIRED - Exact bytes to append
	FileMode mode; // OPTIONAL - Default AUTO
	FileDurabilityMode durability_mode; // OPTIONAL - Default ASYNC
	FileAdaptiveState *adaptive; // OPTIONAL - Pass to enable adaptive switching
} Append;

// ------------------------------------------------------------------
// Core File Operations (Explicit Required Parameters)
// ------------------------------------------------------------------

/*
 * Buffer lifetime with the ring strategy: a FILE_MODE_RING_BASED operation (or
 * one selected by FILE_MODE_AUTO) that is cancelled by its await deadline, whose
 * submit fails after the request was built, or whose completion queue cannot be
 * read may still have a transfer in flight. The OS can still read or write the
 * caller's buffer until that transfer's completion is drained by the next poll,
 * cancellation or ring-based create of the same kind, so the buffer must stay
 * allocated until then - and for the rest of the process when no drain can
 * happen (an unreadable completion queue, or a failed submit whose entry is
 * never flushed). A deferred request also keeps its target open until that
 * drain, so a later open that requires exclusive access (see fun_lock_file) can
 * fail with ERROR_CODE_FILE_IO_FAILED. File handles share read, write and
 * delete access, so a deferred request no longer blocks another process's write
 * or an atomic replace. On the unreadable-queue path the handle is closed at
 * once while the OS may still touch the buffer.
 */

/**
 * Read exact number of bytes from file
 *
 * @param parameters {
 *   .file_path      REQUIRED - Target file path,
 *   .output         REQUIRED - Pre-allocated buffer,
 *   .bytes_to_read  REQUIRED - Must match buffer capacity,
 *   .offset         OPTIONAL - Start position (default 0),
 *   .mode           OPTIONAL - I/O strategy (default AUTO),
 *   .adaptive       OPTIONAL - EMA state for adaptive switching
 * }
 *
 * @return AsyncResult with operation status
 */
AsyncResult fun_read_file_in_memory(Read parameters);

/**
 * Write exact number of bytes to file
 *
 * @param parameters {
 *   .file_path        REQUIRED - Target path,
 *   .input            REQUIRED - Source buffer,
 *   .bytes_to_write   REQUIRED - Must match buffer size,
 *   .offset           OPTIONAL - Write position (default 0),
 *   .mode             OPTIONAL - I/O strategy (default AUTO),
 *   .durability_mode  OPTIONAL - Flush guarantee (default ASYNC):
 *                       FILE_DURABILITY_ASYNC - page cache only, fastest
 *                       FILE_DURABILITY_SYNC  - fsync/FlushFileBuffers after write
 *                       FILE_DURABILITY_FULL  - fsync/FlushFileBuffers after write
 *   .adaptive         OPTIONAL - EMA state for adaptive switching
 * }
 */
AsyncResult fun_write_memory_to_file(Write parameters);

/**
 * Append exact number of bytes to file
 *
 * @param parameters {
 *   .file_path        REQUIRED - Target path,
 *   .input            REQUIRED - Source buffer,
 *   .bytes_to_append  REQUIRED - Must match buffer size,
 *   .mode             OPTIONAL - I/O strategy (default AUTO),
 *   .durability_mode  OPTIONAL - Flush guarantee (default ASYNC):
 *                       FILE_DURABILITY_ASYNC - page cache only, fastest
 *                       FILE_DURABILITY_SYNC  - fsync() after append
 *                       FILE_DURABILITY_FULL  - fsync() after append
 *   .adaptive         OPTIONAL - EMA state for adaptive switching
 * }
 */
AsyncResult fun_append_memory_to_file(Append parameters);

// ------------------------------------------------------------------
// File Locking
// ------------------------------------------------------------------

/*
 * Opaque handle representing an acquired file lock.
 * Initialised by fun_lock_file() / fun_file_lock_with_timeout().
 * Must be released with fun_unlock_file().
 */
typedef struct FileLockHandle {
	void *state; /* implementation-specific data; NULL means not locked */
} FileLockHandle;

/*
 * Acquire an exclusive lock on a file.
 *
 * Equivalent to fun_file_lock_with_timeout(filePath, 5000, outLockHandle).
 * Retries every 100 ms up to the 5-second default.
 *
 * @param filePath      Path of the file to lock (must already exist).
 * @param outLockHandle Receives the lock handle on success.
 * @return              OK on success; ERROR_CODE_LOCK_TIMEOUT if no lock
 *                      could be acquired within 5 seconds; other error codes
 *                      on system failures.
 */
ErrorResult fun_lock_file(String filePath, FileLockHandle *outLockHandle);

/*
 * Acquire an exclusive lock on a file with an explicit timeout.
 *
 * Retries a non-blocking exclusive acquire every ~100 ms against a monotonic
 * clock: flock(LOCK_EX | LOCK_NB) on Linux, an exclusive CreateFileW on
 * Windows.  If timeout_ms elapses without acquiring the lock the function
 * returns ERROR_CODE_LOCK_TIMEOUT (15).
 *
 * @param filePath      Path of the file to lock (must already exist).
 * @param timeout_ms    Maximum wait in milliseconds (0 = one attempt only).
 * @param outLockHandle Receives the lock handle on success.
 * @return              OK on success; ERROR_CODE_LOCK_TIMEOUT on timeout;
 *                      other error codes on system failures.
 */
ErrorResult fun_file_lock_with_timeout(String filePath, uint32_t timeout_ms,
									   FileLockHandle *outLockHandle);

/*
 * Release a previously acquired file lock.
 *
 * The lock handle is invalidated after this call.  Passing a handle whose
 * .state is NULL returns an error without crashing.
 */
ErrorResult fun_unlock_file(FileLockHandle lockHandle);

// ------------------------------------------------------------------
// File Change Notification
// ------------------------------------------------------------------

typedef void (*FileChangeCallback)(String filePath);

/*
 * Register a callback to fire whenever the file at filePath changes.
 *
 * Returns an AsyncResult whose .state must be passed to
 * fun_unregister_file_change_notification() to clean up resources.
 */
AsyncResult fun_register_file_change_notification(String filePath,
												  FileChangeCallback callback);

/*
 * Unregister a file change notification.
 *
 * MIGRATION NOTE (harden-file-module): the old signature accepted a
 * String filePath; the new signature accepts the opaque void *state
 * returned in AsyncResult.state by fun_register_file_change_notification().
 *
 *   Old (removed):
 *     fun_unregister_file_change_notification(filePath);
 *   New:
 *     AsyncResult reg = fun_register_file_change_notification(...);
 *     fun_unregister_file_change_notification(reg.state);
 *
 * Passing NULL returns an error without crashing.
 */
AsyncResult fun_unregister_file_change_notification(void *state);
