#ifndef LIBRARY_COMPRESSION_INTERNAL_H
#define LIBRARY_COMPRESSION_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "fundamental/error/error.h"

uint32_t fun_compression_crc32(const uint8_t *data, size_t length);
uint32_t fun_compression_adler32(const uint8_t *data, size_t length);

ErrorResult fun_compression_inflate(const uint8_t *input, size_t input_length,
									size_t *input_consumed, uint8_t *output,
									size_t output_capacity,
									size_t *output_length);

ErrorResult fun_compression_zlib_decompress(const uint8_t *input,
											size_t input_length,
											uint8_t *output,
											size_t output_capacity,
											size_t *output_length);

ErrorResult fun_compression_gzip_decompress(const uint8_t *input,
											size_t input_length,
											uint8_t *output,
											size_t output_capacity,
											size_t *output_length);

ErrorResult fun_compression_gzip_size(const uint8_t *input, size_t input_length,
									  size_t *size);

#endif // LIBRARY_COMPRESSION_INTERNAL_H