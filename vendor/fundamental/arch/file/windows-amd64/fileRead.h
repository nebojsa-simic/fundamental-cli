#pragma once
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <windows.h>

/* First member of every read/write state, so the one-shot wrapper can tell a
   registry-backed ring operation from a synchronous strategy. */
typedef struct {
	bool ring_based;
} FileOpKind;

/*
 * Per-operation state for a ranged read on an open handle. The handle owns the
 * descriptor; an operation never closes it.
 */
typedef struct {
	FileOpKind kind;
	FileHandle *handle;
	uint64_t offset;
	void *dest;
	size_t length; /* already clamped to the file's remaining bytes */
	size_t *got;
	HANDLE file_handle;
	HANDLE mapping_handle;
	LPVOID mapped_view;
	uint64_t adjusted_offset;
} MMapState;

AsyncStatus poll_mmap(AsyncResult *result);
AsyncResult create_ring_read(FileHandle *h, uint64_t offset, void *dest,
							 size_t length, size_t *got, bool exact,
							 bool wrapper_owned);

/*
 * Cancellation hand-off: a cancelled ring read may still reference the native
 * handle when its record is later drained, so the state takes ownership and the
 * release callback closes it. Returns true when ownership was transferred (the
 * caller must not close the native itself).
 */
bool file_read_ring_hand_off(AsyncResult *inner);
