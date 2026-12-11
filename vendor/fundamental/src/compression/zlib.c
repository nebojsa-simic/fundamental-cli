#include "compression_internal.h"

ErrorResult fun_compression_zlib_decompress(const uint8_t *input,
											size_t input_length,
											uint8_t *output,
											size_t output_capacity,
											size_t *output_length)
{
	if (input_length < 2)
		return ERROR_RESULT_COMPRESSION_TRUNCATED;

	uint8_t cmf = input[0];
	uint8_t flg = input[1];

	if ((cmf & 0x0F) != 8)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;
	if ((cmf >> 4) > 7)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;
	if ((((uint32_t)cmf << 8) + flg) % 31u != 0)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;
	if (flg & 0x20)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;

	size_t consumed = 0;
	ErrorResult result =
		fun_compression_inflate(input + 2, input_length - 2, &consumed, output,
								output_capacity, output_length);
	if (fun_error_is_error(result))
		return result;

	size_t trailer = consumed + 2;
	if (input_length < trailer + 4)
		return ERROR_RESULT_COMPRESSION_TRUNCATED;

	const uint8_t *t = input + trailer;
	uint32_t expected = ((uint32_t)t[0] << 24) | ((uint32_t)t[1] << 16) |
						((uint32_t)t[2] << 8) | (uint32_t)t[3];
	uint32_t actual = fun_compression_adler32(output, *output_length);

	if (expected != actual)
		return ERROR_RESULT_COMPRESSION_CHECKSUM_MISMATCH;

	return ERROR_RESULT_NO_ERROR;
}