#include "fundamental/gguf/gguf.h"
#include "fundamental/math/math.h"

#include <stdint.h>

static const float kvalues_mxfp4[16] = { 0.0f,	0.5f,  1.0f,  1.5f,
										 2.0f,	3.0f,  4.0f,  6.0f,
										 -0.0f, -0.5f, -1.0f, -1.5f,
										 -2.0f, -3.0f, -4.0f, -6.0f };

extern const uint8_t *fun_gguf_get_raw_data(const GGufFile *f);

static voidResult ok_result(void)
{
	voidResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;
	return result;
}

/* Resolve a tensor's offset, declared element count and type, rejecting a type
 * mismatch. Returns 1 on success and fills out_offset/out_elements; on failure
 * the caller returns *result as-is. */
static int resolve_tensor(GGufFile *f, String name, uint32_t want_type,
						  uint64_t *out_offset, uint64_t *out_elements,
						  voidResult *result)
{
	uint64_tResult off_res = fun_gguf_get_tensor_offset(f, name);
	if (fun_error_is_error(off_res.error)) {
		result->error = off_res.error;
		return 0;
	}
	uint64_tResult el_res = fun_gguf_get_tensor_elements(f, name);
	if (fun_error_is_error(el_res.error)) {
		result->error = el_res.error;
		return 0;
	}
	uint32_tResult tp_res = fun_gguf_get_tensor_type(f, name);
	if (fun_error_is_error(tp_res.error)) {
		result->error = tp_res.error;
		return 0;
	}
	if (tp_res.value != want_type) {
		result->error.code = ERROR_CODE_GGUF_PARSE_ERROR;
		result->error.message = "Tensor type does not match dequantizer";
		return 0;
	}
	*out_offset = off_res.value;
	*out_elements = el_res.value;
	return 1;
}

static int capacity_ok(voidResult *result, uint64_t needed, uint64_t capacity)
{
	if (needed <= capacity)
		return 1;
	result->error.code = ERROR_CODE_BUFFER_TOO_SMALL;
	result->error.message = "Output buffer too small";
	return 0;
}

static int range_ok(voidResult *result, uint64_t elem_start,
					uint64_t elem_count, uint64_t elements)
{
	if (elem_start <= elements && elem_count <= elements - elem_start)
		return 1;
	result->error.code = ERROR_CODE_GGUF_PARSE_ERROR;
	result->error.message = "Element range outside tensor";
	return 0;
}

static float mxfp4_scale(uint8_t scale)
{
	if (scale == 0)
		return 0.0f;
	return *(float *)&(uint32_t){ (uint32_t)scale << 23 };
}

voidResult fun_gguf_dequant_f32(GGufFile *f, String name, float *out,
								uint64_t out_capacity)
{
	voidResult result = ok_result();
	uint64_t off = 0, elements = 0;

	if (!resolve_tensor(f, name, GGUF_TYPE_F32, &off, &elements, &result))
		return result;
	if (!capacity_ok(&result, elements, out_capacity))
		return result;

	const float *src = (const float *)(fun_gguf_get_raw_data(f) + off);
	for (uint64_t i = 0; i < elements; i++)
		out[i] = src[i];
	return result;
}

voidResult fun_gguf_dequant_f32_range(GGufFile *f, String name,
									  uint64_t elem_start, uint64_t elem_count,
									  float *out, uint64_t out_capacity)
{
	voidResult result = ok_result();
	uint64_t off = 0, elements = 0;

	if (!resolve_tensor(f, name, GGUF_TYPE_F32, &off, &elements, &result))
		return result;
	if (!range_ok(&result, elem_start, elem_count, elements))
		return result;
	if (!capacity_ok(&result, elem_count, out_capacity))
		return result;

	const float *src = (const float *)(fun_gguf_get_raw_data(f) + off);
	for (uint64_t i = 0; i < elem_count; i++)
		out[i] = src[elem_start + i];
	return result;
}

voidResult fun_gguf_dequant_q8_0(GGufFile *f, String name, float *out,
								 uint64_t out_capacity)
{
	voidResult result = ok_result();
	uint64_t off = 0, elements = 0;

	if (!resolve_tensor(f, name, GGUF_TYPE_Q8_0, &off, &elements, &result))
		return result;
	if (!capacity_ok(&result, elements, out_capacity))
		return result;

	const uint8_t *src = fun_gguf_get_raw_data(f) + off;
	uint64_t block_count = elements / 32 + (elements % 32 != 0);

	for (uint64_t b = 0; b < block_count; b++) {
		uint16_t d_raw = (uint16_t)src[b * 34] |
						 ((uint16_t)src[b * 34 + 1] << 8);
		float d = fun_math_fp16_to_f32(d_raw);
		const int8_t *q = (const int8_t *)(src + b * 34 + 2);
		uint64_t base = b * 32;
		for (uint64_t j = 0; j < 32 && base + j < elements; j++)
			out[base + j] = (float)q[j] * d;
	}
	return result;
}

voidResult fun_gguf_dequant_mxfp4(GGufFile *f, String name, float *out,
								  uint64_t out_capacity)
{
	voidResult result = ok_result();
	uint64_t off = 0, elements = 0;

	if (!resolve_tensor(f, name, GGUF_TYPE_MXFP4, &off, &elements, &result))
		return result;
	if (!capacity_ok(&result, elements, out_capacity))
		return result;

	const uint8_t *src = fun_gguf_get_raw_data(f) + off;
	uint64_t block_count = elements / 32 + (elements % 32 != 0);

	for (uint64_t b = 0; b < block_count; b++) {
		float scale_f = mxfp4_scale(src[b * 17]);
		uint64_t base = b * 32;
		for (uint64_t j = 0; j < 16; j++) {
			uint8_t byte = src[b * 17 + 1 + j];
			if (base + j < elements)
				out[base + j] = kvalues_mxfp4[byte & 0xF] * scale_f;
			if (base + j + 16 < elements)
				out[base + j + 16] = kvalues_mxfp4[(byte >> 4) & 0xF] * scale_f;
		}
	}
	return result;
}

voidResult fun_gguf_dequant_mxfp4_range(GGufFile *f, String name,
										uint64_t elem_start,
										uint64_t elem_count, float *out,
										uint64_t out_capacity)
{
	voidResult result = ok_result();
	uint64_t off = 0, elements = 0;

	if (!resolve_tensor(f, name, GGUF_TYPE_MXFP4, &off, &elements, &result))
		return result;
	if (!range_ok(&result, elem_start, elem_count, elements))
		return result;
	if (!capacity_ok(&result, elem_count, out_capacity))
		return result;

	const uint8_t *src = fun_gguf_get_raw_data(f) + off;
	uint64_t cached_block = UINT64_MAX;
	float scale_f = 0.0f;

	for (uint64_t i = 0; i < elem_count; i++) {
		uint64_t index = elem_start + i;
		uint64_t block = index / 32;
		uint64_t slot = index % 32;
		if (block != cached_block) {
			scale_f = mxfp4_scale(src[block * 17]);
			cached_block = block;
		}
		uint64_t byte_index = slot < 16 ? slot : slot - 16;
		uint8_t byte = src[block * 17 + 1 + byte_index];
		uint8_t nibble = slot < 16 ? (uint8_t)(byte & 0xF) :
									 (uint8_t)(byte >> 4);
		out[i] = kvalues_mxfp4[nibble] * scale_f;
	}
	return result;
}
