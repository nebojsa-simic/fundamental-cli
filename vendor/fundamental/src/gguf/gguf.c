#include "fundamental/gguf/gguf.h"
#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"

struct GGufFile {
	const uint8_t *data;
	uint64_t mapped_size;
	uint64_t tensor_count;
	uint64_t kv_count;
	const uint8_t *kv_start;
	const uint8_t *tensor_start;
	uint64_t data_start;
	/*
	 * Token array cursor cache. Lives in the handle (not in function
	 * statics) so a closed file can never hand a stale pointer to the
	 * next one, and two open files keep independent cursors.
	 */
	const uint8_t *token_vp;
	uint64_t token_total;
	uint64_t token_pos;
	const uint8_t *token_p;
	void *platform_handles[2];
};

static uint32_t read_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
		   ((uint32_t)p[3] << 24);
}

static uint64_t read_le64(const uint8_t *p)
{
	return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}

/*
 * True when n bytes starting at p fit before end. Comparing the remaining
 * length instead of computing p + n avoids pointer-overflow UB for
 * file-controlled 64-bit lengths; p <= end keeps the subtraction valid.
 */
static int fits(const uint8_t *p, const uint8_t *end, uint64_t n)
{
	return p <= end && (uint64_t)(end - p) >= n;
}

static const uint8_t *skip_str(const uint8_t *p, const uint8_t *end)
{
	if (!fits(p, end, 8))
		return NULL;
	uint64_t len = read_le64(p);
	p += 8;
	if (!fits(p, end, len))
		return NULL;
	return p + len;
}

static const uint8_t *skip_value(const uint8_t *p, const uint8_t *end,
								 uint32_t vtype)
{
	switch (vtype) {
	case 0:
	case 1:
	case 7:
		return fits(p, end, 1) ? p + 1 : NULL;
	case 2:
	case 3:
		return fits(p, end, 2) ? p + 2 : NULL;
	case 4:
	case 5:
	case 6:
		return fits(p, end, 4) ? p + 4 : NULL;
	case 8:
		return skip_str(p, end);
	case 9: {
		if (!fits(p, end, 12))
			return NULL;
		uint32_t et = read_le32(p);
		uint64_t n = read_le64(p + 4);
		const uint8_t *q = p + 12;
		if (et == 8) {
			/* Each element consumes at least 8 bytes, so the loop is
			 * bounded by the mapping even for a huge declared count. */
			for (uint64_t j = 0; j < n; j++) {
				q = skip_str(q, end);
				if (!q)
					return NULL;
			}
			return q;
		}
		uint64_t sz;
		switch (et) {
		case 0:
		case 1:
		case 7:
			sz = 1;
			break;
		case 2:
		case 3:
			sz = 2;
			break;
		case 4:
		case 5:
		case 6:
			sz = 4;
			break;
		case 10:
		case 11:
		case 12:
			sz = 8;
			break;
		default:
			/* Arrays of arrays and unknown element types are not
			 * supported by this reader. */
			return NULL;
		}
		if (n > (uint64_t)(end - q) / sz)
			return NULL;
		return q + n * sz;
	}
	case 10:
	case 11:
	case 12:
		return fits(p, end, 8) ? p + 8 : NULL;
	default:
		return NULL;
	}
}

static const uint8_t *find_kv(const GGufFile *f, String key, uint32_t *out_type)
{
	const uint8_t *p = f->kv_start;
	const uint8_t *end = f->data + f->mapped_size;
	uint64_t key_len = (uint64_t)fun_string_length(key);

	for (uint64_t i = 0; i < f->kv_count; i++) {
		if (!fits(p, end, 8))
			return NULL;
		uint64_t klen = read_le64(p);
		p += 8;
		if (!fits(p, end, klen))
			return NULL;
		const uint8_t *found_key = p;
		p += klen;
		if (!fits(p, end, 4))
			return NULL;
		uint32_t vt = read_le32(p);
		p += 4;
		/* Validates that the whole value (including string bodies and
		 * arrays) fits inside the mapping before anyone reads it. */
		const uint8_t *value_end = skip_value(p, end, vt);
		if (!value_end)
			return NULL;
		if (klen == key_len) {
			int match = 1;
			for (uint64_t j = 0; j < klen; j++) {
				if (found_key[j] != (uint8_t)key[j]) {
					match = 0;
					break;
				}
			}
			if (match) {
				*out_type = vt;
				return p;
			}
		}
		p = value_end;
	}
	return NULL;
}

static int mul_overflow(uint64_t a, uint64_t b, uint64_t *out)
{
	if (a != 0 && b > UINT64_MAX / a)
		return 1;
	*out = a * b;
	return 0;
}

/* Byte size of a tensor for the types this reader decodes. */
static int tensor_byte_size(uint32_t ttype, uint64_t total, uint64_t *out)
{
	uint64_t blocks;

	switch (ttype) {
	case GGUF_TYPE_F32:
		return !mul_overflow(total, 4, out);
	case GGUF_TYPE_F16:
		return !mul_overflow(total, 2, out);
	case GGUF_TYPE_Q8_0:
		if (total > UINT64_MAX - 31)
			return 0;
		blocks = (total + 31) / 32;
		return !mul_overflow(blocks, 34, out);
	case GGUF_TYPE_MXFP4:
		if (total > UINT64_MAX - 31)
			return 0;
		blocks = (total + 31) / 32;
		return !mul_overflow(blocks, 17, out);
	default:
		*out = 0;
		return 1;
	}
}

static const uint8_t *find_tensor_info(const GGufFile *f, String name,
									   uint64_t *out_offset, uint64_t *out_size,
									   uint32_t *out_type,
									   uint64_t *out_elements)
{
	const uint8_t *p = f->tensor_start;
	const uint8_t *end = f->data + f->mapped_size;
	uint64_t name_len = (uint64_t)fun_string_length(name);
	uint64_t raw_size = f->mapped_size - f->data_start;

	for (uint64_t i = 0; i < f->tensor_count; i++) {
		if (!fits(p, end, 8))
			return NULL;
		uint64_t nlen = read_le64(p);
		p += 8;
		if (nlen == 0)
			return NULL;
		if (!fits(p, end, nlen))
			return NULL;
		const uint8_t *found_name = p;
		p += nlen;

		if (!fits(p, end, 4))
			return NULL;
		uint32_t ndims = read_le32(p);
		p += 4;
		if (!fits(p, end, (uint64_t)ndims * 8))
			return NULL;
		uint64_t total = 1;
		int overflow = 0;
		for (uint32_t d = 0; d < ndims; d++) {
			uint64_t dim = read_le64(p);
			p += 8;
			if (mul_overflow(total, dim, &total))
				overflow = 1;
		}

		if (!fits(p, end, 12))
			return NULL;
		uint32_t ttype = read_le32(p);
		p += 4;
		uint64_t off = read_le64(p);
		p += 8;

		if (nlen == name_len) {
			int match = 1;
			for (uint64_t j = 0; j < nlen; j++) {
				if (found_name[j] != (uint8_t)name[j]) {
					match = 0;
					break;
				}
			}
			if (match) {
				uint64_t size;
				if (overflow || !tensor_byte_size(ttype, total, &size))
					return NULL;
				if (off > raw_size || size > raw_size - off)
					return NULL;
				if (out_offset)
					*out_offset = off;
				if (out_size)
					*out_size = size;
				if (out_type)
					*out_type = ttype;
				if (out_elements)
					*out_elements = total;
				return p;
			}
		}
	}
	return NULL;
}

extern void *_gguf_platform_open(const char *path, uint64_t *out_size,
								 void *handles[2]);
extern void _gguf_platform_close(void *data, uint64_t mapped_size,
								 void *handles[2]);

GGufFileHandleResult fun_gguf_open(String path)
{
	GGufFileHandleResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;

	GGufFile *f = (GGufFile *)fun_memory_allocate(sizeof(GGufFile)).value;
	if (!f) {
		result.error.code = ERROR_CODE_NULL_POINTER;
		result.error.message = "Failed to allocate GGufFile";
		result.value = NULL;
		return result;
	}

	f->token_vp = NULL;
	f->token_total = 0;
	f->token_pos = 0;
	f->token_p = NULL;
	f->data_start = 0;

	uint64_t size = 0;
	void *data = _gguf_platform_open(path, &size, f->platform_handles);
	if (!data) {
		fun_memory_free((Memory *)&f);
		result.error.code = ERROR_CODE_GGUF_NOT_FOUND;
		result.error.message = "Failed to open or mmap file";
		result.value = NULL;
		return result;
	}

	const uint8_t *p = (const uint8_t *)data;
	f->data = p;
	f->mapped_size = size;

	if (size < 24) {
		_gguf_platform_close((void *)f->data, f->mapped_size,
							 f->platform_handles);
		fun_memory_free((Memory *)&f);
		result.error.code = ERROR_CODE_GGUF_PARSE_ERROR;
		result.error.message = "File too small";
		result.value = NULL;
		return result;
	}

	uint32_t magic = read_le32(p);
	p += 4;
	if (magic != GGUF_MAGIC) {
		_gguf_platform_close((void *)f->data, f->mapped_size,
							 f->platform_handles);
		fun_memory_free((Memory *)&f);
		result.error.code = ERROR_CODE_GGUF_INVALID_MAGIC;
		result.error.message = "Invalid GGUF magic";
		result.value = NULL;
		return result;
	}

	p += 4;
	f->tensor_count = read_le64(p);
	p += 8;
	f->kv_count = read_le64(p);
	p += 8;

	f->kv_start = p;

	const uint8_t *end = f->data + f->mapped_size;

	for (uint64_t i = 0; i < f->kv_count; i++) {
		if (!fits(p, end, 8))
			goto parse_fail;
		uint64_t klen = read_le64(p);
		p += 8;
		if (!fits(p, end, klen))
			goto parse_fail;
		p += klen;
		if (!fits(p, end, 4))
			goto parse_fail;
		uint32_t vt = read_le32(p);
		p += 4;
		p = skip_value(p, end, vt);
		if (!p)
			goto parse_fail;
	}

	/* The tensor info table starts immediately after the last kv entry;
	 * the format defines no padding between the two tables. */
	f->tensor_start = p;

	{
		const uint8_t *tp = p;
		for (uint64_t i = 0; i < f->tensor_count; i++) {
			if (!fits(tp, end, 8))
				goto parse_fail;
			uint64_t nlen = read_le64(tp);
			tp += 8;
			if (nlen == 0)
				goto parse_fail;
			if (!fits(tp, end, nlen))
				goto parse_fail;
			tp += nlen;
			if (!fits(tp, end, 4))
				goto parse_fail;
			uint32_t ndims = read_le32(tp);
			tp += 4;
			if (!fits(tp, end, (uint64_t)ndims * 8))
				goto parse_fail;
			tp += (uint64_t)ndims * 8;
			if (!fits(tp, end, 12))
				goto parse_fail;
			tp += 12; /* type (u32) + offset (u64) */
		}

		uint64_t meta_end = (uint64_t)(tp - f->data);
		uint64_t alignment =
			(uint64_t)fun_gguf_get_metadata_u32(f, "general.alignment").value;
		if (alignment == 0) {
			alignment = 32;
		} else if ((alignment & (alignment - 1)) != 0) {
			goto parse_fail;
		}
		uint64_t pad = alignment - meta_end % alignment;
		if (pad == alignment)
			pad = 0;
		f->data_start = meta_end + pad;
		if (f->data_start > f->mapped_size)
			f->data_start = f->mapped_size;
	}

	result.value = f;
	return result;

parse_fail:
	_gguf_platform_close((void *)f->data, f->mapped_size, f->platform_handles);
	fun_memory_free((Memory *)&f);
	result.error.code = ERROR_CODE_GGUF_PARSE_ERROR;
	result.error.message = "Malformed GGUF table or alignment";
	result.value = NULL;
	return result;
}

void fun_gguf_close(GGufFile *file)
{
	if (!file)
		return;
	_gguf_platform_close((void *)file->data, file->mapped_size,
						 file->platform_handles);
	fun_memory_free((Memory *)&file);
}

StringResult fun_gguf_get_metadata_string(GGufFile *f, String key,
										  uint64_t *out_len)
{
	StringResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;
	if (out_len)
		*out_len = 0;

	uint32_t vt = 0;
	const uint8_t *vp = find_kv(f, key, &vt);
	if (!vp || vt != 8) {
		result.error.code = ERROR_CODE_GGUF_KEY_NOT_FOUND;
		result.error.message = "Key not found or wrong type";
		result.value = NULL;
		return result;
	}
	/* find_kv already validated the value length against the mapping. The
	 * pointer is not NUL-terminated; out_len is the only safe bound. */
	uint64_t len = read_le64(vp);
	vp += 8;
	result.value = (String)vp;
	if (out_len)
		*out_len = len;
	return result;
}

int32_tResult fun_gguf_get_metadata_i32(GGufFile *f, String key)
{
	int32_tResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;

	uint32_t vt = 0;
	const uint8_t *vp = find_kv(f, key, &vt);
	if (!vp || vt != 5) {
		result.error.code = ERROR_CODE_GGUF_KEY_NOT_FOUND;
		result.error.message = "Key not found or wrong type";
		result.value = 0;
		return result;
	}
	uint32_t raw = read_le32(vp);
	result.value = (int32_t)raw;
	return result;
}

uint32_tResult fun_gguf_get_metadata_u32(GGufFile *f, String key)
{
	uint32_tResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;

	uint32_t vt = 0;
	const uint8_t *vp = find_kv(f, key, &vt);
	if (!vp || vt != 4) {
		result.error.code = ERROR_CODE_GGUF_KEY_NOT_FOUND;
		result.error.message = "Key not found or wrong type";
		result.value = 0;
		return result;
	}
	result.value = read_le32(vp);
	return result;
}

floatResult fun_gguf_get_metadata_f32(GGufFile *f, String key)
{
	floatResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;

	uint32_t vt = 0;
	const uint8_t *vp = find_kv(f, key, &vt);
	if (!vp || vt != 6) {
		result.error.code = ERROR_CODE_GGUF_KEY_NOT_FOUND;
		result.error.message = "Key not found or wrong type";
		result.value = 0.0f;
		return result;
	}
	uint32_t raw = read_le32(vp);
	result.value = *(float *)&raw;
	return result;
}

int32_tResult fun_gguf_get_tensor_count(GGufFile *f)
{
	int32_tResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;
	result.value = (int32_t)f->tensor_count;
	return result;
}

uint64_tResult fun_gguf_get_tensor_offset(GGufFile *f, String name)
{
	uint64_tResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;

	uint64_t off = 0, sz = 0;
	uint32_t tp = 0;
	if (!find_tensor_info(f, name, &off, &sz, &tp, NULL)) {
		result.error.code = ERROR_CODE_GGUF_TENSOR_NOT_FOUND;
		result.error.message = "Tensor not found";
		result.value = 0;
		return result;
	}
	result.value = off;
	return result;
}

uint64_tResult fun_gguf_get_tensor_size(GGufFile *f, String name)
{
	uint64_tResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;

	uint64_t off = 0, sz = 0;
	uint32_t tp = 0;
	if (!find_tensor_info(f, name, &off, &sz, &tp, NULL)) {
		result.error.code = ERROR_CODE_GGUF_TENSOR_NOT_FOUND;
		result.error.message = "Tensor not found";
		result.value = 0;
		return result;
	}
	result.value = sz;
	return result;
}

uint64_tResult fun_gguf_get_tensor_elements(GGufFile *f, String name)
{
	uint64_tResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;

	uint64_t off = 0, sz = 0, elements = 0;
	uint32_t tp = 0;
	if (!find_tensor_info(f, name, &off, &sz, &tp, &elements)) {
		result.error.code = ERROR_CODE_GGUF_TENSOR_NOT_FOUND;
		result.error.message = "Tensor not found";
		result.value = 0;
		return result;
	}
	result.value = elements;
	return result;
}

uint32_tResult fun_gguf_get_tensor_type(GGufFile *f, String name)
{
	uint32_tResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;

	uint64_t off = 0, sz = 0;
	uint32_t tp = 0;
	if (!find_tensor_info(f, name, &off, &sz, &tp, NULL)) {
		result.error.code = ERROR_CODE_GGUF_TENSOR_NOT_FOUND;
		result.error.message = "Tensor not found";
		result.value = 0;
		return result;
	}
	result.value = tp;
	return result;
}

const uint8_t *fun_gguf_get_raw_data(const GGufFile *f)
{
	return f->data + f->data_start;
}

uint64_t fun_gguf_get_raw_size(const GGufFile *f)
{
	if (f->data_start > f->mapped_size)
		return 0;
	return f->mapped_size - f->data_start;
}

const uint8_t *fun_gguf_get_file_base(const GGufFile *f)
{
	return f->data;
}

uint64_t fun_gguf_get_file_size(const GGufFile *f)
{
	return f->mapped_size;
}

uint64_t fun_gguf_get_data_start(const GGufFile *f)
{
	return f->data_start;
}

const uint8_t *fun_gguf_get_kv_start(const GGufFile *f, uint64_t *count)
{
	*count = f->kv_count;
	return f->kv_start;
}

StringResult fun_gguf_get_token_string(const GGufFile *f, uint32_t index,
									   uint64_t *out_len)
{
	StringResult result;
	result.error.code = ERROR_CODE_NO_ERROR;
	result.error.message = NULL;
	result.value = NULL;
	if (out_len)
		*out_len = 0;

	/* The cursor cache is private per-handle state, not part of the
	 * caller-visible const contract. */
	GGufFile *mutable_file = (GGufFile *)f;
	const uint8_t *end = f->data + f->mapped_size;

	if (mutable_file->token_vp == NULL) {
		uint32_t vt = 0;
		const uint8_t *vp = find_kv(f, "tokenizer.ggml.tokens", &vt);
		if (!vp || vt != 9) {
			result.error.code = ERROR_CODE_GGUF_KEY_NOT_FOUND;
			result.error.message = "tokenizer.ggml.tokens not found";
			return result;
		}
		if (!fits(vp, end, 12) || read_le32(vp) != 8) {
			result.error.code = ERROR_CODE_GGUF_PARSE_ERROR;
			result.error.message = "Tokenizer tokens are not a string array";
			return result;
		}
		mutable_file->token_vp = vp;
		mutable_file->token_total = read_le64(vp + 4);
		mutable_file->token_p = vp + 12;
		mutable_file->token_pos = 0;
	}

	if (index >= mutable_file->token_total) {
		result.error.code = ERROR_CODE_GGUF_PARSE_ERROR;
		result.error.message = "Token index out of bounds";
		return result;
	}

	const uint8_t *p = mutable_file->token_p;
	uint64_t pos = mutable_file->token_pos;

	if (index < pos) {
		p = mutable_file->token_vp + 12;
		pos = 0;
	}
	while (pos < index) {
		if (!fits(p, end, 8)) {
			result.error.code = ERROR_CODE_GGUF_PARSE_ERROR;
			result.error.message = "Token overflow";
			return result;
		}
		uint64_t skip = read_le64(p);
		p += 8;
		if (!fits(p, end, skip)) {
			result.error.code = ERROR_CODE_GGUF_PARSE_ERROR;
			result.error.message = "Token overflow";
			return result;
		}
		p += skip;
		pos++;
	}

	if (!fits(p, end, 8)) {
		result.error.code = ERROR_CODE_GGUF_PARSE_ERROR;
		result.error.message = "Token overflow";
		return result;
	}
	uint64_t len = read_le64(p);
	p += 8;
	if (!fits(p, end, len)) {
		result.error.code = ERROR_CODE_GGUF_PARSE_ERROR;
		result.error.message = "Token overflow";
		return result;
	}

	mutable_file->token_p = p + len;
	mutable_file->token_pos = index + 1;
	result.value = (String)p;
	if (out_len)
		*out_len = len;
	return result;
}
