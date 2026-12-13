#pragma once
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"
#include "ring_layout.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Per-operation state for a ranged read on an open handle. The handle owns the
 * descriptor; an operation never closes it.
 */
typedef struct {
	FileHandle *handle;
	uint64_t offset;
	void *dest;
	size_t length; /* already clamped to the file's remaining bytes */
	size_t *got;
	int file_descriptor;
	void *mapped_address;
	bool mmap_valid;
	uint64_t adjusted_offset;
} MMapState;

typedef struct {
	FileHandle *handle;
	uint64_t offset;
	void *dest;
	size_t length;
	size_t *got;
	/* true when `length` was clamped to a known file size, so a short
	   completion is EOF; false for an unknown-size target (a pipe), where a
	   short completion is a normal transfer count. */
	bool exact;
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
	/* tracks bytes read so far for partial-completion re-submission */
	uint64_t bytes_transferred;
} RingReadState;

AsyncStatus poll_mmap(AsyncResult *result);
AsyncResult create_ring_read(FileHandle *h, uint64_t offset, void *dest,
							 size_t length, size_t *got, bool exact);
