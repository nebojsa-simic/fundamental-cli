#pragma once
#include <stdint.h>

/*
 * Returns the system page size.
 *
 * Hosted builds query it with sysconf(_SC_PAGESIZE). Freestanding builds
 * cannot call libc and use the 4 KiB base page size that the Linux memory
 * allocator already assumes (see arch/memory/linux-amd64/memory.c).
 * The result is cached after the first call so repeated calls are cheap.
 */
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
#include <unistd.h>
#endif

static inline uint64_t get_page_size(void)
{
	static uint64_t cached = 0;
	if (cached == 0) {
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
		long sz = sysconf(_SC_PAGESIZE);
		cached = (sz > 0) ? (uint64_t)sz : 4096ULL;
#else
		cached = 4096ULL;
#endif
	}
	return cached;
}
