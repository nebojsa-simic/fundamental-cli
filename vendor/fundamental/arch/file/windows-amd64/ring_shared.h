#pragma once

/*
 * Shared completion routing for the Windows IoRing file strategies.
 *
 * Every strategy keeps one process-wide ring. Several requests can be in
 * flight on it at once, and PopIoRingCompletion() hands back whichever record
 * is at the head of the completion queue, so a record has to be delivered to
 * the request that submitted it (`IORING_CQE.UserData` holds its id) instead of
 * being applied to whoever happened to poll. A record whose request is gone is
 * discarded; it never completes another request.
 *
 * Include ring_ntddi.h before <windows.h> (and this header after it) so the
 * Windows version macros are pinned first: <ioringapi.h> gates its
 * declarations on NTDDI_VERSION, and winbase.h's FILE_WRITE_FLAGS /
 * FILE_FLUSH_MODE declarations depend on the NTDDI_VERSION in effect when
 * <windows.h> is first included. Define WINAPI_FAMILY before <windows.h> where
 * the strategy defines it.
 */

#include <stdbool.h>
#include <stdint.h>
#include <windows.h>

#include "ioringcompat.h"
#include <ioringapi.h>

#include "fundamental/async/async.h"
#include "file_error.h"

typedef struct RingRequest {
	uint64_t id; /* IORING_CQE.UserData, never 0 */
	bool has_completion;
	bool cancelled;
	IORING_CQE completion;
	/* Frees the request's state. Called with the ring lock held, so it must
	   only close the handle and release the memory - never touch the ring. */
	void (*release)(void *owner);
	void *owner;
	/* Opaque tag used by close to find requests that still reference a
	   caller-owned FileHandle. Never dereferenced by the ring. */
	void *handle_tag;
	struct RingRequest *next;
} RingRequest;

typedef struct {
	HIORING handle;
	RingRequest *pending;
	uint64_t next_id;
	SRWLOCK lock; /* zero-initialised is SRWLOCK_INIT */
} RingShared;

/*
 * The two process-wide registries. They live in fileHandle.c so that
 * fun_file_close can drain them and ask whether a cancelled request still
 * references its handle; the strategy TUs use them instead of owning statics.
 */
extern RingShared file_ring_read_context;
extern RingShared file_ring_write_context;

static inline void ring_shared_init_request(RingRequest *request,
											void (*release)(void *owner),
											void *owner)
{
	request->id = 0;
	request->has_completion = false;
	request->cancelled = false;
	request->completion = (IORING_CQE){ 0 };
	request->release = release;
	request->owner = owner;
	request->handle_tag = NULL;
	request->next = NULL;
}

static inline void ring_shared_lock(RingShared *shared)
{
	AcquireSRWLockExclusive(&shared->lock);
}

static inline void ring_shared_unlock(RingShared *shared)
{
	ReleaseSRWLockExclusive(&shared->lock);
}

/*
 * Request ids are non-zero so an all-zero completion record (what an empty
 * queue can produce) can never match a live request. Wrap skips 0.
 */
static inline uint64_t ring_shared_allocate_id(RingShared *shared)
{
	if (shared->next_id == 0)
		shared->next_id = 1;

	uint64_t id = shared->next_id++;
	if (shared->next_id == 0)
		shared->next_id = 1;
	return id;
}

/* The ring lock must be held. */
static inline void ring_shared_register(RingShared *shared,
										RingRequest *request)
{
	request->next = shared->pending;
	shared->pending = request;
}

static inline void ring_shared_unlink_locked(RingShared *shared,
											 RingRequest *request)
{
	RingRequest **link = &shared->pending;
	while (*link) {
		if (*link == request) {
			*link = request->next;
			request->next = NULL;
			return;
		}
		link = &(*link)->next;
	}
}

static inline void ring_shared_unregister(RingShared *shared,
										  RingRequest *request)
{
	ring_shared_lock(shared);
	ring_shared_unlink_locked(shared, request);
	ring_shared_unlock(shared);
}

static inline RingRequest *ring_shared_find_locked(RingShared *shared,
												   uint64_t id)
{
	for (RingRequest *request = shared->pending; request;
		 request = request->next) {
		if (request->id == id)
			return request;
	}
	return NULL;
}

/*
 * Release every cancelled request that already holds a completion. A drain can
 * store a record in a slot before its request is cancelled, and no further
 * record will arrive for that id, so the cancellation has to reap such an entry
 * itself. The ring lock must be held; `next` is saved before the release frees
 * the node.
 */
static inline void ring_shared_reap_cancelled_locked(RingShared *shared)
{
	RingRequest **link = &shared->pending;
	while (*link) {
		RingRequest *request = *link;
		if (request->cancelled && request->has_completion) {
			*link = request->next;
			request->next = NULL;
			request->release(request->owner);
			continue;
		}
		link = &request->next;
	}
}

/*
 * Drain the completion queue into the owners' slots. A cancelled owner that now
 * holds a completion is unlinked and released. A record with no registered
 * owner, or for an owner whose slot is already filled, is dropped. The ring lock
 * must be held.
 */
static inline ErrorResult ring_shared_drain_locked(RingShared *shared)
{
	for (;;) {
		IORING_CQE completion = { 0 };
		HRESULT hr = PopIoRingCompletion(shared->handle, &completion);

		if (hr == S_FALSE)
			return ERROR_RESULT_NO_ERROR;
		if (hr != S_OK) {
			/* Only S_OK carries a record. Fail closed instead of reading one
			   that may not have been written; the queue stays for a later
			   drain. */
			return FAILED(hr) ?
					   file_error_from_hresult(hr,
											   "PopIoRingCompletion failed") :
					   fun_error_result(ERROR_CODE_FILE_IO_FAILED,
										"PopIoRingCompletion failed");
		}

		RingRequest *owner =
			ring_shared_find_locked(shared, completion.UserData);
		if (!owner)
			continue;

		if (owner->cancelled) {
			ring_shared_unlink_locked(shared, owner);
			owner->release(owner->owner);
			continue;
		}

		if (!owner->has_completion) {
			owner->completion = completion;
			owner->has_completion = true;
		}
	}
}

/*
 * Create the ring once. The handle is re-tested under the lock, so two
 * concurrent first operations cannot both create one (the loser would leak its
 * ring and its completion would never be observable). An existing ring is
 * drained once, so a timed-out request whose completion has landed is released
 * even when that ring is never polled again.
 */
static inline ErrorResult ring_shared_ensure(RingShared *shared,
											 IORING_VERSION version)
{
	ErrorResult error = ERROR_RESULT_NO_ERROR;

	ring_shared_lock(shared);
	if (!shared->handle) {
		IORING_CREATE_FLAGS flags = {
			.Advisory = IORING_CREATE_ADVISORY_FLAGS_NONE,
			.Required = IORING_CREATE_REQUIRED_FLAGS_NONE
		};
		HIORING ring = NULL;
		HRESULT hr = CreateIoRing(version, flags, 0, 0, &ring);
		if (FAILED(hr)) {
			error = file_error_from_hresult(hr, "CreateIoRing failed");
		} else {
			shared->handle = ring;
			shared->pending = NULL;
			shared->next_id = 1;
		}
	} else {
		/* Reclaim requests completed since their last poll; a queue fault is
		   left for the next poll to report. */
		(void)ring_shared_drain_locked(shared);
		ring_shared_reap_cancelled_locked(shared);
	}
	ring_shared_unlock(shared);

	return error;
}

/*
 * Poll one request: drain the queue into the owners' slots, then report whether
 * this request's own record arrived. A cancelled request never exposes `poll`
 * (the cancel and finish paths clear it), so the drain never releases the
 * request being polled. The completion is consumed from its slot, and the
 * caller applies the status and byte checks.
 */
static inline AsyncStatus ring_shared_poll(RingShared *shared,
										   RingRequest *request,
										   IORING_CQE *completion,
										   ErrorResult *error)
{
	AsyncStatus status = ASYNC_PENDING;

	ring_shared_lock(shared);
	ErrorResult drain_error = ring_shared_drain_locked(shared);
	if (fun_error_is_error(drain_error)) {
		*error = drain_error;
		status = ASYNC_ERROR;
	} else if (request->has_completion) {
		*completion = request->completion;
		request->has_completion = false;
		status = ASYNC_COMPLETED;
	}
	ring_shared_unlock(shared);

	return status;
}

/*
 * Cancel a request whose result has already been reported as a timeout: mark it
 * cancelled, drain once and reap it when its completion already landed. This may
 * release the request's owner state, so the caller must not touch either
 * afterwards.
 */
static inline void ring_shared_cancel(RingShared *shared, RingRequest *request)
{
	ring_shared_lock(shared);
	request->cancelled = true;
	/* A failing drain leaves the request registered; the next drain retries and
	   the timeout status has already been decided, so the error is not
	   propagated. */
	(void)ring_shared_drain_locked(shared);
	ring_shared_reap_cancelled_locked(shared);
	ring_shared_unlock(shared);
}

/*
 * Report the await cancellation of a ring operation. The result is detached
 * before the cancel, because the cancel may release the request state that
 * result->state pointed at.
 */
static inline AsyncStatus ring_shared_cancel_result(RingShared *shared,
													RingRequest *request,
													AsyncResult *result)
{
	result->state = NULL;
	result->poll = NULL;
	ring_shared_cancel(shared, request);
	return ASYNC_ERROR;
}

/*
 * Clear a request's handle tag when ownership of the native moves to the
 * release (or the requesting handle is about to be freed). Without this, a
 * later handle that reuses the address would make fun_file_close refuse
 * spuriously. The lock is taken because a concurrent close may be comparing.
 */
static inline void ring_shared_clear_tag(RingShared *shared,
										 RingRequest *request)
{
	ring_shared_lock(shared);
	request->handle_tag = NULL;
	ring_shared_unlock(shared);
}

/*
 * True when a registered request still references `tag` (a FileHandle
 * pointer). Callers use this from fun_file_close: a cancelled request keeps
 * its record (and the file handle the OS may still use) until a drain reaps it.
 * A registry without a created ring cannot hold requests, so it is skipped.
 */
static inline bool ring_shared_references(RingShared *shared, const void *tag)
{
	bool found = false;
	if (!shared->handle)
		return false;

	ring_shared_lock(shared);
	for (RingRequest *request = shared->pending; request;
		 request = request->next) {
		if (request->handle_tag == tag) {
			found = true;
			break;
		}
	}
	ring_shared_unlock(shared);
	return found;
}

/*
 * Drain and reap an existing registry once. Never creates a ring, so a close
 * does not build a completion queue just to tear it down. A queue that cannot
 * be read is ignored here: the timeout status of the request that is being
 * closed has already been decided by the await.
 */
static inline void ring_shared_settle(RingShared *shared)
{
	if (!shared->handle)
		return;

	ring_shared_lock(shared);
	(void)ring_shared_drain_locked(shared);
	ring_shared_reap_cancelled_locked(shared);
	ring_shared_unlock(shared);
}
