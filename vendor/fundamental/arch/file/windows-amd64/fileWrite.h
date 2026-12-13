#pragma once
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <windows.h>

/* First member of both write states; see fileRead.h. */
typedef struct {
	bool ring_based;
} FileWriteOpKind;

/*
 * Per-operation state for a ranged write on an open handle. The handle owns the
 * descriptor; an operation never closes it. An append handle ignores `offset`
 * and writes at the end of the file: the mmap strategy takes that position from
 * the size it reads before extending, the ring strategy submits offset -1.
 */
typedef struct {
	FileWriteOpKind kind;
	FileHandle *handle;
	uint64_t offset;
	const void *src;
	size_t length;
	HANDLE file_handle;
	HANDLE mapping_handle;
	LPVOID mapped_view;
	uint64_t adjusted_offset;
	uint64_t original_file_size;
	bool file_extended;
} MMapWriteState;

AsyncStatus poll_mmap_write(AsyncResult *result);
AsyncResult create_ring_write(FileHandle *h, uint64_t offset, const void *src,
							  size_t length, bool wrapper_owned);

/* See file_read_ring_hand_off: ownership transfer on cancellation. */
bool file_write_ring_hand_off(AsyncResult *inner);

/*
 * The one-shot write machine, shared by fun_write_memory_to_file and
 * fun_append_memory_to_file: open -> write_at -> flush -> close.
 */
typedef struct {
	String file_path;
	Memory input;
	uint64_t bytes_to_write;
	uint64_t offset;
	FileMode mode;
	FileDurabilityMode durability_mode;
	FileAdaptiveState *adaptive;
	FunFileFlags extra_flags;
} OneShotWriteRequest;

AsyncResult file_one_shot_write(OneShotWriteRequest request);
