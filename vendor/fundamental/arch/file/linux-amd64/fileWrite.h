#pragma once
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"
#include "ring_layout.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Per-operation state for a ranged write on an open handle. The handle owns the
 * descriptor; an operation never closes it. An append handle ignores `offset`
 * and writes at the end of the file: the mmap strategy takes that position from
 * the size it reads before extending, the ring strategy submits offset -1.
 */
typedef struct {
	FileHandle *handle;
	uint64_t offset;
	const void *src;
	size_t length;
	int file_descriptor;
	void *mapped_address;
	bool mmap_valid;
	uint64_t adjusted_offset;
	uint64_t original_file_size;
	bool file_extended;
} MMapWriteState;

typedef struct {
	FileHandle *handle;
	uint64_t offset;
	const void *src;
	size_t length;
	bool append;
	/* ring file descriptors */
	int ring_fd;
	int file_fd;
	/* ring mmaps and their sizes (for munmap on cleanup) */
	void *sq_ring;
	void *cq_ring;
	void *sqes;
	uint64_t sq_ring_size;
	uint64_t cq_ring_size;
	uint64_t sqes_size;
	/* pointers derived from ring mmap + params offsets */
	uint32_t *sq_tail;
	uint32_t *sq_mask;
	uint32_t *sq_array;
	uint32_t *cq_head;
	uint32_t *cq_tail_ptr;
	uint32_t *cq_mask;
	struct io_uring_cqe *cqes_base;
	/* state flags */
	bool ring_initialized;
	bool io_submitted;
	bool cqe_consumed;
	/* tracks bytes written so far for partial-completion re-submission */
	uint64_t bytes_transferred;
} RingWriteState;

AsyncStatus poll_mmap_write(AsyncResult *result);
AsyncResult create_ring_write(FileHandle *h, uint64_t offset, const void *src,
							  size_t length);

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
