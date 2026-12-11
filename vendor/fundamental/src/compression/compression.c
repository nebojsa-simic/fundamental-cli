#include "fundamental/compression/compression.h"

#include "compression_internal.h"

static int format_supported(FunCompressionFormat format)
{
	return format == FUN_COMPRESSION_RAW_DEFLATE ||
		   format == FUN_COMPRESSION_ZLIB || format == FUN_COMPRESSION_GZIP;
}

size_tResult fun_compression_decompress(FunCompressionFormat format,
										const uint8_t *input,
										size_t input_length, uint8_t *output,
										size_t output_capacity)
{
	size_tResult result = { .value = 0, .error = ERROR_RESULT_NO_ERROR };

	if (!format_supported(format)) {
		result.error = ERROR_RESULT_COMPRESSION_UNSUPPORTED;
		return result;
	}

	if (input == NULL || output == NULL) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	size_t written = 0;
	ErrorResult error;

	if (format == FUN_COMPRESSION_RAW_DEFLATE) {
		size_t consumed = 0;
		error = fun_compression_inflate(input, input_length, &consumed, output,
										output_capacity, &written);
	} else if (format == FUN_COMPRESSION_ZLIB) {
		error = fun_compression_zlib_decompress(input, input_length, output,
												output_capacity, &written);
	} else {
		error = fun_compression_gzip_decompress(input, input_length, output,
												output_capacity, &written);
	}

	if (fun_error_is_error(error)) {
		result.error = error;
		result.value = 0;
		return result;
	}

	result.value = written;
	return result;
}

size_tResult fun_compression_uncompressed_size(FunCompressionFormat format,
											   const uint8_t *input,
											   size_t input_length)
{
	size_tResult result = { .value = 0, .error = ERROR_RESULT_NO_ERROR };

	if (input == NULL) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	if (format != FUN_COMPRESSION_GZIP) {
		result.error = ERROR_RESULT_COMPRESSION_UNSUPPORTED;
		return result;
	}

	size_t size = 0;
	ErrorResult error = fun_compression_gzip_size(input, input_length, &size);
	if (fun_error_is_error(error)) {
		result.error = error;
		return result;
	}

	result.value = size;
	return result;
}