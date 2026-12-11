#include "compression_internal.h"

ErrorResult fun_compression_gzip_decompress(const uint8_t *input,
											size_t input_length,
											uint8_t *output,
											size_t output_capacity,
											size_t *output_length)
{
	if (input_length < 10)
		return ERROR_RESULT_COMPRESSION_TRUNCATED;

	if (input[0] != 0x1F || input[1] != 0x8B)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;
	if (input[2] != 8)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;

	uint8_t flags = input[3];
	if (flags & 0xE0)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;

	size_t pos = 10;

	if (flags & 0x04) {
		if (pos + 2 > input_length)
			return ERROR_RESULT_COMPRESSION_TRUNCATED;
		size_t xlen = (size_t)input[pos] | ((size_t)input[pos + 1] << 8);
		pos += 2;
		if (xlen > input_length - pos)
			return ERROR_RESULT_COMPRESSION_TRUNCATED;
		pos += xlen;
	}

	if (flags & 0x08) {
		while (pos < input_length && input[pos] != 0)
			pos++;
		if (pos >= input_length)
			return ERROR_RESULT_COMPRESSION_TRUNCATED;
		pos++;
	}

	if (flags & 0x10) {
		while (pos < input_length && input[pos] != 0)
			pos++;
		if (pos >= input_length)
			return ERROR_RESULT_COMPRESSION_TRUNCATED;
		pos++;
	}

	if (flags & 0x02) {
		if (pos + 2 > input_length)
			return ERROR_RESULT_COMPRESSION_TRUNCATED;
		uint32_t header_crc = fun_compression_crc32(input, pos) & 0xFFFFu;
		uint32_t stored = (uint32_t)input[pos] |
						  ((uint32_t)input[pos + 1] << 8);
		if (header_crc != stored)
			return ERROR_RESULT_COMPRESSION_CHECKSUM_MISMATCH;
		pos += 2;
	}

	size_t consumed = 0;
	ErrorResult result =
		fun_compression_inflate(input + pos, input_length - pos, &consumed,
								output, output_capacity, output_length);
	if (fun_error_is_error(result))
		return result;

	size_t trailer = pos + consumed;
	if (input_length < trailer + 8)
		return ERROR_RESULT_COMPRESSION_TRUNCATED;
	if (input_length > trailer + 8)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;

	const uint8_t *t = input + trailer;
	uint32_t expected_crc = (uint32_t)t[0] | ((uint32_t)t[1] << 8) |
							((uint32_t)t[2] << 16) | ((uint32_t)t[3] << 24);
	uint32_t expected_size = (uint32_t)t[4] | ((uint32_t)t[5] << 8) |
							 ((uint32_t)t[6] << 16) | ((uint32_t)t[7] << 24);
	uint32_t actual_crc = fun_compression_crc32(output, *output_length);
	uint32_t actual_size = (uint32_t)*output_length;

	if (expected_size != actual_size)
		return ERROR_RESULT_COMPRESSION_SIZE_MISMATCH;
	if (expected_crc != actual_crc)
		return ERROR_RESULT_COMPRESSION_CHECKSUM_MISMATCH;

	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_compression_gzip_size(const uint8_t *input, size_t input_length,
									  size_t *size)
{
	if (input == NULL || size == NULL)
		return ERROR_RESULT_NULL_POINTER;

	if (input_length < 20)
		return ERROR_RESULT_COMPRESSION_TRUNCATED;
	if (input[0] != 0x1F || input[1] != 0x8B)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;
	if (input[2] != 8)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;
	if (input[3] & 0xE0)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;

	const uint8_t *t = input + input_length - 4;
	*size = (size_t)((uint32_t)t[0] | ((uint32_t)t[1] << 8) |
					 ((uint32_t)t[2] << 16) | ((uint32_t)t[3] << 24));

	return ERROR_RESULT_NO_ERROR;
}