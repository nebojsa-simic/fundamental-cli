#ifndef LIBRARY_COMPRESSION_H
#define LIBRARY_COMPRESSION_H

#include <stddef.h>
#include <stdint.h>

#include "../error/error.h"

typedef enum {
	FUN_COMPRESSION_RAW_DEFLATE = 0,
	FUN_COMPRESSION_ZLIB = 1,
	FUN_COMPRESSION_GZIP = 2,
} FunCompressionFormat;

CanReturnError(size_t)
	fun_compression_decompress(FunCompressionFormat format,
							   const uint8_t *input, size_t input_length,
							   uint8_t *output, size_t output_capacity);

CanReturnError(size_t)
	fun_compression_uncompressed_size(FunCompressionFormat format,
									  const uint8_t *input,
									  size_t input_length);

#endif // LIBRARY_COMPRESSION_H