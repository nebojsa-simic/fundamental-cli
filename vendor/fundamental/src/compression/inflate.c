#include "compression_internal.h"

typedef struct {
	const uint8_t *data;
	size_t length;
	size_t pos;
	uint32_t buffer;
	int count;
	int overflow;
} BitReader;

typedef struct {
	short count[16];
	short symbol[288];
} Huffman;

typedef struct {
	BitReader *br;
	uint8_t *out;
	size_t out_len;
	size_t out_cap;
} InflateState;

static const uint16_t length_base[29] = { 3,   4,	5,	 6,	  7,  8,  9,  10,
										  11,  13,	15,	 17,  19, 23, 27, 31,
										  35,  43,	51,	 59,  67, 83, 99, 115,
										  131, 163, 195, 227, 258 };

static const uint8_t length_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1,
										  1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
										  4, 4, 4, 4, 5, 5, 5, 5, 0 };

static const uint16_t dist_base[30] = { 1,	  2,	3,	  4,	 5,		7,
										9,	  13,	17,	  25,	 33,	49,
										65,	  97,	129,  193,	 257,	385,
										513,  769,	1025, 1537,	 2049,	3073,
										4097, 6145, 8193, 12289, 16385, 24577 };

static const uint8_t dist_extra[30] = { 0, 0, 0,  0,  1,  1,  2,  2,  3,  3,
										4, 4, 5,  5,  6,  6,  7,  7,  8,  8,
										9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static int bits(BitReader *br, int need)
{
	while (br->count < need) {
		if (br->pos >= br->length) {
			br->overflow = 1;
			return -1;
		}
		br->buffer |= (uint32_t)br->data[br->pos++] << br->count;
		br->count += 8;
	}

	uint32_t mask = need == 0 ? 0u : ((1u << need) - 1u);
	int value = (int)(br->buffer & mask);
	br->buffer >>= need;
	br->count -= need;
	return value;
}

static void align(BitReader *br)
{
	br->buffer = 0;
	br->count = 0;
}

static int huffman_build(Huffman *h, const uint8_t *lengths, int n)
{
	for (int len = 0; len <= 15; len++)
		h->count[len] = 0;

	for (int s = 0; s < n; s++) {
		int len = lengths[s];
		if (len > 15)
			return 0;
		h->count[len]++;
	}

	int left = 1;
	for (int len = 1; len <= 15; len++) {
		left <<= 1;
		left -= h->count[len];
		if (left < 0)
			return 0;
	}

	int used = n - h->count[0];
	if (left > 0 && used > 1)
		return 0;

	short offsets[16];
	offsets[1] = 0;
	for (int len = 1; len < 15; len++)
		offsets[len + 1] = offsets[len] + h->count[len];

	for (int s = 0; s < n; s++) {
		if (lengths[s])
			h->symbol[offsets[lengths[s]]++] = (short)s;
	}

	return 1;
}

static int huffman_decode(BitReader *br, const Huffman *h)
{
	int code = 0;
	int first = 0;
	int index = 0;

	for (int len = 1; len <= 15; len++) {
		int bit = bits(br, 1);
		if (bit < 0)
			return -1;
		code |= bit;
		int count = h->count[len];
		if (code - first < count)
			return h->symbol[index + (code - first)];
		index += count;
		first = (first + count) << 1;
		code <<= 1;
	}

	return -1;
}

static void build_fixed(Huffman *lit, Huffman *dist)
{
	uint8_t lengths[288];

	for (int i = 0; i < 144; i++)
		lengths[i] = 8;
	for (int i = 144; i < 256; i++)
		lengths[i] = 9;
	for (int i = 256; i < 280; i++)
		lengths[i] = 7;
	for (int i = 280; i < 288; i++)
		lengths[i] = 8;
	huffman_build(lit, lengths, 288);

	for (int i = 0; i < 32; i++)
		lengths[i] = 5;
	huffman_build(dist, lengths, 32);
}

static ErrorResult decode_codes(InflateState *state, const Huffman *lit,
								const Huffman *dist)
{
	for (;;) {
		int sym = huffman_decode(state->br, lit);
		if (sym < 0)
			return state->br->overflow ? ERROR_RESULT_COMPRESSION_TRUNCATED :
										 ERROR_RESULT_COMPRESSION_INVALID_DATA;

		if (sym < 256) {
			if (state->out_len >= state->out_cap)
				return ERROR_RESULT_BUFFER_TOO_SMALL;
			state->out[state->out_len++] = (uint8_t)sym;
			continue;
		}

		if (sym == 256)
			return ERROR_RESULT_NO_ERROR;

		if (sym > 285)
			return ERROR_RESULT_COMPRESSION_INVALID_DATA;

		int idx = sym - 257;
		size_t len = length_base[idx];
		if (length_extra[idx]) {
			int extra = bits(state->br, length_extra[idx]);
			if (extra < 0)
				return ERROR_RESULT_COMPRESSION_TRUNCATED;
			len += (size_t)extra;
		}

		int dsym = huffman_decode(state->br, dist);
		if (dsym < 0)
			return state->br->overflow ? ERROR_RESULT_COMPRESSION_TRUNCATED :
										 ERROR_RESULT_COMPRESSION_INVALID_DATA;
		if (dsym > 29)
			return ERROR_RESULT_COMPRESSION_INVALID_DATA;

		size_t distance = dist_base[dsym];
		if (dist_extra[dsym]) {
			int extra = bits(state->br, dist_extra[dsym]);
			if (extra < 0)
				return ERROR_RESULT_COMPRESSION_TRUNCATED;
			distance += (size_t)extra;
		}

		if (distance > state->out_len)
			return ERROR_RESULT_COMPRESSION_INVALID_DATA;
		if (len > state->out_cap - state->out_len)
			return ERROR_RESULT_BUFFER_TOO_SMALL;

		for (size_t k = 0; k < len; k++) {
			state->out[state->out_len] = state->out[state->out_len - distance];
			state->out_len++;
		}
	}
}

static ErrorResult decode_stored(InflateState *state, int final)
{
	(void) final;
	align(state->br);

	int len = bits(state->br, 16);
	if (len < 0)
		return ERROR_RESULT_COMPRESSION_TRUNCATED;
	int nlen = bits(state->br, 16);
	if (nlen < 0)
		return ERROR_RESULT_COMPRESSION_TRUNCATED;

	if ((len ^ 0xFFFF) != nlen)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;

	size_t count = (size_t)len;
	if (count > state->out_cap - state->out_len)
		return ERROR_RESULT_BUFFER_TOO_SMALL;

	for (size_t i = 0; i < count; i++) {
		if (state->br->pos >= state->br->length)
			return ERROR_RESULT_COMPRESSION_TRUNCATED;
		state->out[state->out_len++] = state->br->data[state->br->pos++];
	}

	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult decode_dynamic(InflateState *state, int final)
{
	(void) final;

	static const uint8_t order[19] = { 16, 17, 18, 0, 8,  7, 9,	 6, 10, 5,
									   11, 4,  12, 3, 13, 2, 14, 1, 15 };

	int hlit = bits(state->br, 5);
	if (hlit < 0)
		return ERROR_RESULT_COMPRESSION_TRUNCATED;
	hlit += 257;
	int hdist = bits(state->br, 5);
	if (hdist < 0)
		return ERROR_RESULT_COMPRESSION_TRUNCATED;
	hdist += 1;
	int hclen = bits(state->br, 4);
	if (hclen < 0)
		return ERROR_RESULT_COMPRESSION_TRUNCATED;
	hclen += 4;

	if (hlit > 286 || hdist > 32)
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;

	uint8_t cl_lengths[19];
	for (int i = 0; i < 19; i++)
		cl_lengths[i] = 0;

	for (int i = 0; i < hclen; i++) {
		int value = bits(state->br, 3);
		if (value < 0)
			return ERROR_RESULT_COMPRESSION_TRUNCATED;
		cl_lengths[order[i]] = (uint8_t)value;
	}

	Huffman cl;
	if (!huffman_build(&cl, cl_lengths, 19))
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;

	uint8_t lengths[320];
	int total = hlit + hdist;
	int i = 0;

	while (i < total) {
		int sym = huffman_decode(state->br, &cl);
		if (sym < 0)
			return state->br->overflow ? ERROR_RESULT_COMPRESSION_TRUNCATED :
										 ERROR_RESULT_COMPRESSION_INVALID_DATA;

		if (sym < 16) {
			lengths[i++] = (uint8_t)sym;
		} else if (sym == 16) {
			if (i == 0)
				return ERROR_RESULT_COMPRESSION_INVALID_DATA;
			int rep = bits(state->br, 2);
			if (rep < 0)
				return ERROR_RESULT_COMPRESSION_TRUNCATED;
			rep += 3;
			if (i + rep > total)
				return ERROR_RESULT_COMPRESSION_INVALID_DATA;
			uint8_t prev = lengths[i - 1];
			for (int k = 0; k < rep; k++)
				lengths[i++] = prev;
		} else if (sym == 17) {
			int rep = bits(state->br, 3);
			if (rep < 0)
				return ERROR_RESULT_COMPRESSION_TRUNCATED;
			rep += 3;
			if (i + rep > total)
				return ERROR_RESULT_COMPRESSION_INVALID_DATA;
			for (int k = 0; k < rep; k++)
				lengths[i++] = 0;
		} else if (sym == 18) {
			int rep = bits(state->br, 7);
			if (rep < 0)
				return ERROR_RESULT_COMPRESSION_TRUNCATED;
			rep += 11;
			if (i + rep > total)
				return ERROR_RESULT_COMPRESSION_INVALID_DATA;
			for (int k = 0; k < rep; k++)
				lengths[i++] = 0;
		} else {
			return ERROR_RESULT_COMPRESSION_INVALID_DATA;
		}
	}

	Huffman lit;
	Huffman dist;
	if (!huffman_build(&lit, lengths, hlit))
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;
	if (!huffman_build(&dist, lengths + hlit, hdist))
		return ERROR_RESULT_COMPRESSION_INVALID_DATA;

	return decode_codes(state, &lit, &dist);
}

ErrorResult fun_compression_inflate(const uint8_t *input, size_t input_length,
									size_t *input_consumed, uint8_t *output,
									size_t output_capacity,
									size_t *output_length)
{
	if (input == NULL || output == NULL || input_consumed == NULL ||
		output_length == NULL)
		return ERROR_RESULT_NULL_POINTER;

	BitReader br = { .data = input,
					 .length = input_length,
					 .pos = 0,
					 .buffer = 0,
					 .count = 0,
					 .overflow = 0 };
	InflateState state = {
		.br = &br, .out = output, .out_len = 0, .out_cap = output_capacity
	};

	int final = 0;
	while (!final) {
		final = bits(&br, 1);
		if (final < 0)
			return ERROR_RESULT_COMPRESSION_TRUNCATED;
		int type = bits(&br, 2);
		if (type < 0)
			return ERROR_RESULT_COMPRESSION_TRUNCATED;

		ErrorResult result;
		if (type == 0) {
			result = decode_stored(&state, final);
		} else if (type == 1) {
			Huffman lit;
			Huffman dist;
			build_fixed(&lit, &dist);
			result = decode_codes(&state, &lit, &dist);
		} else if (type == 2) {
			result = decode_dynamic(&state, final);
		} else {
			return ERROR_RESULT_COMPRESSION_INVALID_DATA;
		}

		if (fun_error_is_error(result))
			return result;
	}

	*input_consumed = br.pos;
	*output_length = state.out_len;
	return ERROR_RESULT_NO_ERROR;
}