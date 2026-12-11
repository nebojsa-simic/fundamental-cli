#include "compression_internal.h"

uint32_t fun_compression_adler32(const uint8_t *data, size_t length)
{
	uint32_t a = 1;
	uint32_t b = 0;

	for (size_t i = 0; i < length; i++) {
		a = (a + data[i]) % 65521u;
		b = (b + a) % 65521u;
	}

	return (b << 16) | a;
}