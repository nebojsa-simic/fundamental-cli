#ifndef LIBRARY_RANDOM_H
#define LIBRARY_RANDOM_H

#include <stddef.h>
#include <stdint.h>

#include "../error/error.h"

/*
 * Random module — cryptographically secure random bytes from the OS.
 */

/* Fill out[0..len) with random bytes. Returns 0 on success, -1 on failure. */
int fun_random_bytes(uint8_t *out, size_t len);

/* Mix an additional entropy value into the generator state (e.g. at startup). */
void fun_random_add_entropy(uint64_t value);

#endif /* LIBRARY_RANDOM_H */