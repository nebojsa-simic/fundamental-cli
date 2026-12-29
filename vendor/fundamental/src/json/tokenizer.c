#include "fundamental/json/json.h"
#include "fundamental/string/string.h"

static inline bool json_bytes_equal(const char *a, uint64_t a_len,
									const char *b, uint64_t b_len)
{
	if (a_len != b_len)
		return false;
	for (uint64_t i = 0; i < a_len; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

#define JSON_HEX_DIGIT(c)                            \
	(((c) >= '0' && (c) <= '9') ? ((c) - '0') :      \
	 ((c) >= 'a' && (c) <= 'f') ? ((c) - 'a' + 10) : \
	 ((c) >= 'A' && (c) <= 'F') ? ((c) - 'A' + 10) : \
								  -1)

static inline bool json_is_digit(char c)
{
	return c >= '0' && c <= '9';
}

static inline bool json_is_whitespace(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static inline bool json_is_token_boundary(char c)
{
	return json_is_whitespace(c) || c == ',' || c == ']' || c == '}' ||
		   c == ':';
}

static void json_skip_whitespace(FunJsonState *state)
{
	while (state->_pos < state->_len &&
		   json_is_whitespace(state->_data[state->_pos]))
		state->_pos++;
}

// Scans one UTF-8 sequence starting at data[pos].
// Returns 1 with *next_pos past the sequence when valid, 0 when the sequence
// is cut off by len, and -1 when the bytes cannot encode a valid code point
// (stray continuation, overlong, surrogate, above U+10FFFF, invalid lead).
static int json_utf8_scan(const char *data, uint64_t len, uint64_t pos,
						  uint64_t *next_pos)
{
	if (pos >= len)
		return 0;
	unsigned char c = (unsigned char)data[pos];
	if (c < 0x80) {
		*next_pos = pos + 1;
		return 1;
	}

	uint32_t need;
	unsigned char lo1 = 0x80;
	unsigned char hi1 = 0xBF;
	if (c >= 0xC2 && c <= 0xDF) {
		need = 1;
	} else if (c == 0xE0) {
		need = 2;
		lo1 = 0xA0;
	} else if (c >= 0xE1 && c <= 0xEC) {
		need = 2;
	} else if (c == 0xED) {
		need = 2;
		hi1 = 0x9F;
	} else if (c >= 0xEE && c <= 0xEF) {
		need = 2;
	} else if (c == 0xF0) {
		need = 3;
		lo1 = 0x90;
	} else if (c >= 0xF1 && c <= 0xF3) {
		need = 3;
	} else if (c == 0xF4) {
		need = 3;
		hi1 = 0x8F;
	} else {
		return -1;
	}

	for (uint32_t i = 1; i <= need; i++) {
		if (pos + i >= len)
			return 0;
		unsigned char b = (unsigned char)data[pos + i];
		unsigned char lo = (i == 1) ? lo1 : 0x80;
		unsigned char hi = (i == 1) ? hi1 : 0xBF;
		if (b < lo || b > hi)
			return -1;
	}
	*next_pos = pos + 1 + need;
	return 1;
}

static uint32_t json_utf8_encode(uint32_t cp, char out[4])
{
	if (cp < 0x80) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		out[0] = (char)(0xC0 | (cp >> 6));
		out[1] = (char)(0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp < 0x10000) {
		out[0] = (char)(0xE0 | (cp >> 12));
		out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[2] = (char)(0x80 | (cp & 0x3F));
		return 3;
	}
	out[0] = (char)(0xF0 | (cp >> 18));
	out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
	out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
	out[3] = (char)(0x80 | (cp & 0x3F));
	return 4;
}

// Decodes one JSON escape at raw[*pos] == '\\', advancing *pos past the
// escape (including a low surrogate of a pair) and storing its code point.
static bool json_decode_escape(const char *raw, uint64_t raw_len, uint64_t *pos,
							   uint32_t *code_point)
{
	uint64_t p = *pos;
	if (p >= raw_len || raw[p] != '\\')
		return false;
	p++;
	if (p >= raw_len)
		return false;

	char e = raw[p++];
	uint32_t cp = 0;
	if (e == '"' || e == '\\' || e == '/')
		cp = (uint32_t)(unsigned char)e;
	else if (e == 'b')
		cp = 0x08;
	else if (e == 'f')
		cp = 0x0C;
	else if (e == 'n')
		cp = 0x0A;
	else if (e == 'r')
		cp = 0x0D;
	else if (e == 't')
		cp = 0x09;
	else if (e == 'u') {
		uint32_t high = 0;
		for (int i = 0; i < 4; i++) {
			if (p >= raw_len)
				return false;
			int h = JSON_HEX_DIGIT(raw[p]);
			if (h < 0)
				return false;
			high = high * 16 + (uint32_t)h;
			p++;
		}
		if (high >= 0xDC00 && high <= 0xDFFF)
			return false;
		if (high >= 0xD800 && high <= 0xDBFF) {
			if (p + 1 >= raw_len || raw[p] != '\\' || raw[p + 1] != 'u')
				return false;
			p += 2;
			uint32_t low = 0;
			for (int i = 0; i < 4; i++) {
				if (p >= raw_len)
					return false;
				int h = JSON_HEX_DIGIT(raw[p]);
				if (h < 0)
					return false;
				low = low * 16 + (uint32_t)h;
				p++;
			}
			if (low < 0xDC00 || low > 0xDFFF)
				return false;
			cp = 0x10000 + ((high - 0xD800) << 10) + (low - 0xDC00);
		} else {
			cp = high;
		}
	} else {
		return false;
	}
	*pos = p;
	*code_point = cp;
	return true;
}

// Single walk used for both decoding passes: out == NULL measures, otherwise
// decoded bytes are written up to out_cap. Output is not NUL-terminated.
static ErrorResult json_decode_walk(const char *raw, uint64_t raw_len,
									char *out, uint64_t out_cap,
									uint64_t *out_len)
{
	if (raw == NULL && raw_len != 0)
		return ERROR_RESULT_NULL_POINTER;

	uint64_t p = 0;
	uint64_t w = 0;
	while (p < raw_len) {
		char tmp[4];
		uint32_t n = 0;
		if (raw[p] == '\\') {
			uint32_t cp = 0;
			if (!json_decode_escape(raw, raw_len, &p, &cp))
				return ERROR_RESULT_JSON_PARSE_ERROR;
			n = json_utf8_encode(cp, tmp);
		} else {
			if ((unsigned char)raw[p] < 0x20)
				return ERROR_RESULT_JSON_PARSE_ERROR;
			uint64_t next = 0;
			if (json_utf8_scan(raw, raw_len, p, &next) != 1)
				return ERROR_RESULT_JSON_PARSE_ERROR;
			n = (uint32_t)(next - p);
			if (n > 4)
				return ERROR_RESULT_JSON_PARSE_ERROR;
			for (uint32_t i = 0; i < n; i++)
				tmp[i] = raw[p + i];
			p = next;
		}
		if (out != NULL) {
			if (w > out_cap || n > out_cap - w)
				return ERROR_RESULT_BUFFER_TOO_SMALL;
			for (uint32_t i = 0; i < n; i++)
				out[w + i] = tmp[i];
		}
		w += n;
	}
	*out_len = w;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult json_decode_string(const char *raw, uint64_t raw_len,
									  char *out, uint64_t out_cap,
									  uint64_t *decoded_len)
{
	uint64_t measured = 0;
	ErrorResult err = json_decode_walk(raw, raw_len, NULL, 0, &measured);
	if (fun_error_is_error(err))
		return err;
	if (out == NULL) {
		if (decoded_len != NULL)
			*decoded_len = measured;
		return ERROR_RESULT_NO_ERROR;
	}
	if (measured > out_cap)
		return ERROR_RESULT_BUFFER_TOO_SMALL;
	uint64_t written = 0;
	err = json_decode_walk(raw, raw_len, out, out_cap, &written);
	if (fun_error_is_error(err))
		return err;
	if (decoded_len != NULL)
		*decoded_len = written;
	return ERROR_RESULT_NO_ERROR;
}

// Compares a decoded raw string span against a NUL-terminated expected value
// without a buffer. A decoded \u0000 can never match because expected has no
// embedded NUL.
static bool json_raw_equals_decoded(const char *raw, uint64_t raw_len,
									const char *expected, uint64_t expected_len)
{
	if (raw == NULL && raw_len != 0)
		return false;

	uint64_t p = 0;
	uint64_t e = 0;
	while (p < raw_len) {
		char tmp[4];
		uint32_t n = 0;
		if (raw[p] == '\\') {
			uint32_t cp = 0;
			if (!json_decode_escape(raw, raw_len, &p, &cp))
				return false;
			n = json_utf8_encode(cp, tmp);
		} else {
			if ((unsigned char)raw[p] < 0x20)
				return false;
			uint64_t next = 0;
			if (json_utf8_scan(raw, raw_len, p, &next) != 1)
				return false;
			n = (uint32_t)(next - p);
			if (n > 4)
				return false;
			for (uint32_t i = 0; i < n; i++)
				tmp[i] = raw[p + i];
			p = next;
		}
		if (n > expected_len - e)
			return false;
		for (uint32_t i = 0; i < n; i++)
			if (tmp[i] != expected[e + i])
				return false;
		e += n;
	}
	return e == expected_len;
}

static void json_set_token_ctx(FunJsonState *state, FunJsonToken *token)
{
	token->depth = state->_depth;
	token->parent_is_array = state->_in_array[state->_depth];
	token->array_index = state->_array_index[state->_depth];
}

#define dc(state) (state->_depth)

// === Internal parsing functions ===

// Shared end-of-token decision for a string cut off inside its content:
// streaming reports FUN_JSON_INCOMPLETE (rollback handled by fun_json_next);
// non-streaming reports an unterminated string.
static ErrorResult json_string_incomplete(FunJsonState *state,
										  FunJsonToken *token)
{
	if (state->_streaming) {
		token->type = FUN_JSON_INCOMPLETE;
		return ERROR_RESULT_NO_ERROR;
	}
	return ERROR_RESULT_JSON_UNTERMINATED_STRING;
}

static ErrorResult json_parse_string(FunJsonState *state, FunJsonToken *token,
									 bool is_key)
{
	token->type = is_key ? FUN_JSON_KEY : FUN_JSON_STRING;
	uint64_t start = state->_pos;
	uint64_t p = start + 1;
	const char *data = state->_data;
	uint64_t len = state->_len;

	while (p < len) {
		unsigned char c = (unsigned char)data[p];
		if (c == '"') {
			state->_pos = p + 1;
			token->value = &data[start + 1];
			token->length = p - (start + 1);
			return ERROR_RESULT_NO_ERROR;
		}
		if (c == '\\') {
			p++;
			if (p >= len)
				return json_string_incomplete(state, token);
			char e = data[p];
			if (e == '"' || e == '\\' || e == '/' || e == 'b' || e == 'f' ||
				e == 'n' || e == 'r' || e == 't') {
				p++;
				continue;
			}
			if (e != 'u')
				return ERROR_RESULT_JSON_PARSE_ERROR;
			p++;
			uint32_t cp = 0;
			for (int i = 0; i < 4; i++) {
				if (p >= len)
					return json_string_incomplete(state, token);
				int h = JSON_HEX_DIGIT(data[p]);
				if (h < 0)
					return ERROR_RESULT_JSON_PARSE_ERROR;
				cp = cp * 16 + (uint32_t)h;
				p++;
			}
			if (cp >= 0xDC00 && cp <= 0xDFFF)
				return ERROR_RESULT_JSON_PARSE_ERROR;
			if (cp >= 0xD800 && cp <= 0xDBFF) {
				if (p >= len)
					return json_string_incomplete(state, token);
				if (data[p] != '\\')
					return ERROR_RESULT_JSON_PARSE_ERROR;
				p++;
				if (p >= len)
					return json_string_incomplete(state, token);
				if (data[p] != 'u')
					return ERROR_RESULT_JSON_PARSE_ERROR;
				p++;
				uint32_t low = 0;
				for (int i = 0; i < 4; i++) {
					if (p >= len)
						return json_string_incomplete(state, token);
					int h = JSON_HEX_DIGIT(data[p]);
					if (h < 0)
						return ERROR_RESULT_JSON_PARSE_ERROR;
					low = low * 16 + (uint32_t)h;
					p++;
				}
				if (low < 0xDC00 || low > 0xDFFF)
					return ERROR_RESULT_JSON_PARSE_ERROR;
			}
			continue;
		}
		if (c < 0x20)
			return ERROR_RESULT_JSON_PARSE_ERROR;
		if (c < 0x80) {
			p++;
			continue;
		}
		uint64_t next = 0;
		int utf8 = json_utf8_scan(data, len, p, &next);
		if (utf8 < 0)
			return ERROR_RESULT_JSON_PARSE_ERROR;
		if (utf8 == 0)
			return json_string_incomplete(state, token);
		p = next;
	}
	return json_string_incomplete(state, token);
}

static ErrorResult json_parse_number(FunJsonState *state, FunJsonToken *token)
{
#define NUM_INCOMPLETE                     \
	do {                                   \
		token->type = FUN_JSON_INCOMPLETE; \
		return ERROR_RESULT_NO_ERROR;      \
	} while (0)

	token->type = FUN_JSON_NUMBER;
	uint64_t start = state->_pos;
	uint64_t p = start;
	const char *data = state->_data;
	uint64_t len = state->_len;

	if (p < len && data[p] == '-')
		p++;
	if (p >= len) {
		if (state->_streaming)
			NUM_INCOMPLETE;
		return ERROR_RESULT_JSON_INVALID_NUMBER;
	}

	if (data[p] == '0') {
		p++;
		if (p < len && json_is_digit(data[p]))
			return ERROR_RESULT_JSON_INVALID_NUMBER;
	} else if (json_is_digit(data[p])) {
		p++;
		while (p < len && json_is_digit(data[p]))
			p++;
	} else {
		return ERROR_RESULT_JSON_INVALID_NUMBER;
	}

	if (p < len && data[p] == '.') {
		p++;
		if (p >= len) {
			if (state->_streaming)
				NUM_INCOMPLETE;
			return ERROR_RESULT_JSON_INVALID_NUMBER;
		}
		if (!json_is_digit(data[p]))
			return ERROR_RESULT_JSON_INVALID_NUMBER;
		while (p < len && json_is_digit(data[p]))
			p++;
	}

	if (p < len && (data[p] == 'e' || data[p] == 'E')) {
		p++;
		if (p < len && (data[p] == '+' || data[p] == '-'))
			p++;
		if (p >= len) {
			if (state->_streaming)
				NUM_INCOMPLETE;
			return ERROR_RESULT_JSON_INVALID_NUMBER;
		}
		if (!json_is_digit(data[p]))
			return ERROR_RESULT_JSON_INVALID_NUMBER;
		while (p < len && json_is_digit(data[p]))
			p++;
	}

	if (p >= len) {
		if (state->_streaming)
			NUM_INCOMPLETE;
	} else if (!json_is_token_boundary(data[p])) {
		return ERROR_RESULT_JSON_INVALID_NUMBER;
	}

	token->value = &state->_data[start];
	token->length = p - start;
	state->_pos = p;
	return ERROR_RESULT_NO_ERROR;
#undef NUM_INCOMPLETE
}

static ErrorResult json_parse_literal(FunJsonState *state, const char *expected,
									  uint64_t elen, FunJsonTokenType type,
									  FunJsonToken *token)
{
	const char *data = state->_data;
	uint64_t len = state->_len;
	for (uint64_t i = 0; i < elen; i++) {
		if (state->_pos + i >= len) {
			if (state->_streaming) {
				token->type = FUN_JSON_INCOMPLETE;
				return ERROR_RESULT_NO_ERROR;
			}
			return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;
		}
		if (data[state->_pos + i] != expected[i])
			return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;
	}
	uint64_t p = state->_pos + elen;
	if (p >= len) {
		if (state->_streaming) {
			token->type = FUN_JSON_INCOMPLETE;
			return ERROR_RESULT_NO_ERROR;
		}
	} else if (!json_is_token_boundary(data[p])) {
		return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;
	}
	state->_pos = p;

	token->type = type;
	token->value = NULL;
	token->length = 0;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult json_value(FunJsonState *state, FunJsonToken *token);

static ErrorResult json_object(FunJsonState *state, FunJsonToken *token)
{
	// Check before growing: an error return must never leave _depth past
	// FUN_JSON_MAX_DEPTH, because the token context reads that depth's slots.
	if (state->_depth >= FUN_JSON_MAX_DEPTH)
		return ERROR_RESULT_JSON_NESTING_TOO_DEEP;

	token->value = &state->_data[state->_pos];
	state->_pos++;
	token->type = FUN_JSON_OBJECT_START;
	state->_depth++;
	state->_in_array[dc(state)] = false;
	state->_array_index[dc(state)] = 0;
	state->_expecting_key[dc(state)] = true;
	state->_expecting_comma[dc(state)] = false;
	state->_expecting_value[dc(state)] = false;
	state->_after_comma[dc(state)] = false;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult json_array(FunJsonState *state, FunJsonToken *token)
{
	// Check before growing, as json_object does.
	if (state->_depth >= FUN_JSON_MAX_DEPTH)
		return ERROR_RESULT_JSON_NESTING_TOO_DEEP;

	token->value = &state->_data[state->_pos];
	state->_pos++;
	token->type = FUN_JSON_ARRAY_START;
	state->_depth++;
	state->_in_array[dc(state)] = true;
	state->_array_index[dc(state)] = 0;
	state->_expecting_value[dc(state)] = true;
	state->_expecting_key[dc(state)] = false;
	state->_expecting_comma[dc(state)] = false;
	state->_after_comma[dc(state)] = false;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult json_value(FunJsonState *state, FunJsonToken *token)
{
	json_skip_whitespace(state);
	if (state->_pos >= state->_len)
		return ERROR_RESULT_NO_ERROR;

	char c = state->_data[state->_pos];

	switch (c) {
	case '{':
		return json_object(state, token);
	case '[':
		return json_array(state, token);
	case '"':
		return json_parse_string(state, token, false);
	case '-':
	case '0':
	case '1':
	case '2':
	case '3':
	case '4':
	case '5':
	case '6':
	case '7':
	case '8':
	case '9':
		return json_parse_number(state, token);
	case 't':
		return json_parse_literal(state, "true", 4, FUN_JSON_BOOL, token);
	case 'f':
		return json_parse_literal(state, "false", 5, FUN_JSON_BOOL, token);
	case 'n':
		return json_parse_literal(state, "null", 4, FUN_JSON_NULL, token);
	default:
		return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;
	}
}

// === Public API ===

ErrorResult fun_json_init(FunJsonState *state, char *data, uint64_t len)
{
	if (state == NULL || data == NULL)
		return ERROR_RESULT_NULL_POINTER;

	state->_data = data;
	state->_pos = 0;
	state->_len = len;
	state->_depth = 0;
	state->_in_array[0] = false;
	state->_array_index[0] = 0;
	state->_expecting_key[0] = false;
	state->_expecting_value[0] = false;
	state->_expecting_comma[0] = false;
	for (uint64_t i = 0; i <= FUN_JSON_MAX_DEPTH; i++)
		state->_after_comma[i] = false;
	state->_save_pos = 0;
	state->_streaming = false;
	state->_pending = false;
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_json_feed(FunJsonState *state, uint64_t new_len)
{
	if (state == NULL)
		return ERROR_RESULT_NULL_POINTER;

	state->_len = new_len;
	state->_streaming = true;
	if (state->_pending) {
		// The rollback already left _pos at the resume offset; this
		// assignment is the documented resume step, kept explicit so the
		// contract survives a change to the rollback point.
		state->_pos = state->_save_pos;
		// Clear the marker before the retry, not when the token is finally
		// delivered: a refeed that still ends inside the token must let
		// fun_json_next re-arm the marker and keep reporting INCOMPLETE
		// instead of END.
		state->_pending = false;
		state->_save_pos = 0;
	}
	return ERROR_RESULT_NO_ERROR;
}

uint64_tResult fun_json_compact(FunJsonState *state)
{
	uint64_tResult r;
	r.value = 0;
	r.error = ERROR_RESULT_NO_ERROR;

	if (state == NULL) {
		r.error = ERROR_RESULT_NULL_POINTER;
		return r;
	}

	uint64_t keep_from = state->_pending ? state->_save_pos : state->_pos;
	if (keep_from > state->_len)
		keep_from = state->_len;
	uint64_t retained = state->_len - keep_from;

	for (uint64_t i = 0; i < retained; i++)
		state->_data[i] = state->_data[keep_from + i];
	state->_len = retained;
	state->_pos = 0;
	if (state->_pending)
		state->_save_pos = 0;

	r.value = retained;
	return r;
}

static ErrorResult json_next_internal(FunJsonState *state, FunJsonToken *token);

ErrorResult fun_json_next(FunJsonState *state, FunJsonToken *token)
{
	if (state == NULL || token == NULL)
		return ERROR_RESULT_NULL_POINTER;

	uint64_t entry_pos = state->_pos;
	uint64_t d = state->_depth;
	bool keep_in_array = false;
	bool keep_key = false;
	bool keep_value = false;
	bool keep_comma = false;
	bool keep_after_comma = false;
	uint64_t keep_index = 0;
	// Only a streaming call can roll back, so a non-streaming call must not
	// read the per-depth slots: an internally fabricated state may not have
	// initialised every depth it traverses (for example after a mismatched
	// closer pops _depth into a slot the fabricator never wrote).
	bool snapshot = state->_streaming && d <= FUN_JSON_MAX_DEPTH;

	if (snapshot) {
		keep_in_array = state->_in_array[d];
		keep_key = state->_expecting_key[d];
		keep_value = state->_expecting_value[d];
		keep_comma = state->_expecting_comma[d];
		keep_after_comma = state->_after_comma[d];
		keep_index = state->_array_index[d];
	}

	ErrorResult err = json_next_internal(state, token);

	if (snapshot && state->_streaming && !fun_error_is_error(err) &&
		token->type == FUN_JSON_INCOMPLETE) {
		state->_pos = entry_pos;
		state->_in_array[d] = keep_in_array;
		state->_expecting_key[d] = keep_key;
		state->_expecting_value[d] = keep_value;
		state->_expecting_comma[d] = keep_comma;
		state->_after_comma[d] = keep_after_comma;
		state->_array_index[d] = keep_index;
		state->_pending = true;
		state->_save_pos = entry_pos;
	}
	return err;
}

static ErrorResult json_next_internal(FunJsonState *state, FunJsonToken *token)
{
	while (1) {
		json_skip_whitespace(state);
		token->value = NULL;
		token->length = 0;
		token->depth = 0;
		token->parent_is_array = false;
		token->array_index = 0;

		if (state->_pos >= state->_len) {
			if (state->_streaming && state->_pending) {
				token->type = FUN_JSON_INCOMPLETE;
				return ERROR_RESULT_NO_ERROR;
			}
			token->type = FUN_JSON_TOKEN_END;
			return ERROR_RESULT_NO_ERROR;
		}

		char c = state->_data[state->_pos];
		ErrorResult err;

		if (state->_depth == 0) {
			err = json_value(state, token);
			if (fun_error_is_error(err))
				return err;
			if (token->type == FUN_JSON_INCOMPLETE)
				return ERROR_RESULT_NO_ERROR;
			json_set_token_ctx(state, token);
			return ERROR_RESULT_NO_ERROR;
		}

		uint64_t d = dc(state);
		bool in_array = state->_in_array[d];
		bool expecting_key = state->_expecting_key[d];
		bool expecting_value = state->_expecting_value[d];
		bool expecting_comma = state->_expecting_comma[d];

		// 1. A closer that does not match the current container is always
		// an unexpected token, before missing-comma or missing-colon rules.
		if ((c == ']' && !in_array) || (c == '}' && in_array))
			return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;

		// 2. In an object after a key, any present non-colon byte (including
		// ',', '}', another string/number/brace) is a missing colon. EOF
		// after a key is handled above as TOKEN_END. This runs before
		// comma/closer classification so {"a",1} and {"a"} report 275.
		if (!in_array && !expecting_key && !expecting_value &&
			!expecting_comma) {
			if (c != ':')
				return ERROR_RESULT_JSON_MISSING_COLON;
			state->_pos++;
			state->_expecting_value[d] = true;
			continue;
		}

		// 3. Elsewhere a colon is illegal; classified before missing-comma
		// so {"a":1:2}, {"a"::1} and [1::2] return 276, not 277.
		if (c == ':')
			return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;

		// 4. A comma is legal only after a completed value. Leading,
		// duplicate and misplaced commas are unexpected tokens.
		if (c == ',') {
			if (!expecting_comma)
				return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;
			state->_pos++;
			state->_expecting_comma[d] = false;
			state->_after_comma[d] = true;
			if (in_array) {
				state->_array_index[d]++;
				state->_expecting_value[d] = true;
			} else {
				state->_expecting_key[d] = true;
			}
			continue;
		}

		// 5. Matching closers: legal only for an empty container or after
		// a completed value, never after a comma or where a value is due.
		if (c == ']' || c == '}') {
			bool array_close = (c == ']');
			if (array_close) {
				if (state->_after_comma[d] ||
					!(expecting_value || expecting_comma))
					return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;
			} else {
				if (state->_after_comma[d] ||
					!(expecting_key || expecting_comma))
					return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;
			}
			state->_pos++;
			token->type = array_close ? FUN_JSON_ARRAY_END :
										FUN_JSON_OBJECT_END;
			json_set_token_ctx(state, token);
			if (state->_depth > 0)
				state->_depth--;
			if (state->_depth > 0) {
				state->_expecting_comma[dc(state)] = true;
				state->_after_comma[dc(state)] = false;
			}
			return ERROR_RESULT_NO_ERROR;
		}

		// 6. After a completed value the next byte must be a comma, the
		// matching closer or a colon (already classified above).
		if (expecting_comma)
			return ERROR_RESULT_JSON_MISSING_COMMA;

		// 7. Value and key branches.
		if (in_array && expecting_value) {
			err = json_value(state, token);
			if (fun_error_is_error(err))
				return err;
			if (token->type == FUN_JSON_INCOMPLETE)
				return ERROR_RESULT_NO_ERROR;
			json_set_token_ctx(state, token);
			state->_expecting_comma[d] = true;
			state->_expecting_value[d] = false;
			state->_after_comma[d] = false;
			return ERROR_RESULT_NO_ERROR;
		}

		if (!in_array && expecting_key) {
			if (c != '"')
				return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;
			err = json_parse_string(state, token, true);
			if (fun_error_is_error(err))
				return err;
			if (token->type == FUN_JSON_INCOMPLETE)
				return ERROR_RESULT_NO_ERROR;
			state->_expecting_key[d] = false;
			json_set_token_ctx(state, token);
			return ERROR_RESULT_NO_ERROR;
		}

		if (!in_array && expecting_value) {
			err = json_value(state, token);
			if (fun_error_is_error(err))
				return err;
			if (token->type == FUN_JSON_INCOMPLETE)
				return ERROR_RESULT_NO_ERROR;
			json_set_token_ctx(state, token);
			state->_expecting_comma[d] = true;
			state->_expecting_value[d] = false;
			state->_after_comma[d] = false;
			return ERROR_RESULT_NO_ERROR;
		}

		return ERROR_RESULT_JSON_UNEXPECTED_TOKEN;
	}
}

ErrorResult fun_json_next_at(FunJsonState *state, uint64_t depth,
							 FunJsonToken *token)
{
	FunJsonToken t;
	ErrorResult err;

	while (1) {
		err = fun_json_next(state, &t);
		if (fun_error_is_error(err))
			return err;
		if (t.type == FUN_JSON_TOKEN_END || t.type == FUN_JSON_INCOMPLETE ||
			t.depth <= depth) {
			*token = t;
			return ERROR_RESULT_NO_ERROR;
		}
	}
}

ErrorResult fun_json_skip_value(FunJsonState *state)
{
	int depth = 0;
	FunJsonToken token;
	ErrorResult err;

	while (1) {
		err = fun_json_next(state, &token);
		if (fun_error_is_error(err))
			return err;
		if (token.type == FUN_JSON_TOKEN_END ||
			token.type == FUN_JSON_INCOMPLETE)
			return ERROR_RESULT_NO_ERROR;
		if (token.type == FUN_JSON_OBJECT_START ||
			token.type == FUN_JSON_ARRAY_START)
			depth++;
		if (token.type == FUN_JSON_OBJECT_END ||
			token.type == FUN_JSON_ARRAY_END) {
			depth--;
			if (depth == 0)
				return ERROR_RESULT_NO_ERROR;
		}
	}
}

ErrorResult fun_json_for_each(String data, uint64_t len, String path,
							  FunJsonEachFn fn, void *context)
{
	if (data == NULL || path == NULL || fn == NULL)
		return ERROR_RESULT_NULL_POINTER;

	FunJsonToken arr;
	ErrorResult err = fun_json_query(data, len, path, &arr);
	if (fun_error_is_error(err))
		return err;
	if (arr.type != FUN_JSON_ARRAY_START)
		return ERROR_RESULT_JSON_TYPE_MISMATCH;

	FunJsonState s;
	char *mdata = (char *)data;
	s._data = mdata;
	s._pos = arr.value ? (uint64_t)(arr.value - data) + 1 : 1;
	s._len = len;
	s._depth = arr.depth;
	s._in_array[arr.depth] = true;
	s._array_index[arr.depth] = 0;
	s._expecting_value[arr.depth] = true;
	s._expecting_key[arr.depth] = false;
	s._expecting_comma[arr.depth] = false;
	s._after_comma[arr.depth] = false;
	s._save_pos = 0;
	s._streaming = false;
	s._pending = false;

	uint64_t idx = 0;
	FunJsonToken t;
	int nest = 0;
	while (1) {
		err = fun_json_next_at(&s, arr.depth + 1, &t);
		if (fun_error_is_error(err))
			return err;
		if (t.type == FUN_JSON_TOKEN_END || t.type == FUN_JSON_INCOMPLETE)
			return ERROR_RESULT_NO_ERROR;
		if (nest == 0 && t.type == FUN_JSON_ARRAY_END && t.depth <= arr.depth)
			return ERROR_RESULT_NO_ERROR;
		if (t.type == FUN_JSON_OBJECT_END || t.type == FUN_JSON_ARRAY_END) {
			if (nest > 0)
				nest--;
			continue;
		}
		if (nest == 0 && (t.depth == arr.depth || t.depth == arr.depth + 1) &&
			(t.type == FUN_JSON_OBJECT_START ||
			 t.type == FUN_JSON_ARRAY_START || t.type == FUN_JSON_STRING ||
			 t.type == FUN_JSON_NUMBER || t.type == FUN_JSON_BOOL ||
			 t.type == FUN_JSON_NULL)) {
			err = fn(&t, idx, context, &s);
			if (fun_error_is_error(err))
				return err;
			idx++;
			if (t.type == FUN_JSON_OBJECT_START ||
				t.type == FUN_JSON_ARRAY_START)
				nest++;
		}
	}
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_json_find_key(FunJsonState *state, uint64_t depth, String key,
							  FunJsonToken *token)
{
	FunJsonToken t;
	ErrorResult err;

	while (1) {
		err = fun_json_next(state, &t);
		if (fun_error_is_error(err))
			return err;
		if (t.type == FUN_JSON_TOKEN_END || t.type == FUN_JSON_INCOMPLETE ||
			(t.type == FUN_JSON_OBJECT_END && t.depth <= depth))
			return ERROR_RESULT_JSON_PATH_NOT_FOUND;

		if (t.type == FUN_JSON_KEY && t.depth == depth &&
			json_raw_equals_decoded(t.value, t.length, key,
									fun_string_length(key))) {
			return fun_json_next(state, token);
		}
	}
}

// === Query scan (internal, non-mutating) ===

static ErrorResult json_query_scan(String data, uint64_t len, String path,
								   FunJsonToken *token, bool check_end)
{
	FunJsonState state;
	char *mutable_data = (char *)data;

	state._data = mutable_data;
	state._pos = 0;
	state._len = len;
	state._depth = 0;
	state._in_array[0] = false;
	state._array_index[0] = 0;
	state._expecting_key[0] = false;
	state._expecting_value[0] = false;
	state._expecting_comma[0] = false;
	state._after_comma[0] = false;
	state._save_pos = 0;
	state._streaming = false;
	state._pending = false;

	const char *p = path;
	while (*p) {
		const char *seg_end = p;
		while (*seg_end && *seg_end != '.')
			seg_end++;
		uint64_t seg_len = (uint64_t)(seg_end - p);
		bool is_index = true;
		for (uint64_t i = 0; i < seg_len; i++) {
			if (p[i] < '0' || p[i] > '9') {
				is_index = false;
				break;
			}
		}

		if (state._depth == 0) {
			json_skip_whitespace(&state);
			if (state._pos >= state._len)
				return ERROR_RESULT_JSON_PARSE_ERROR;
			char first = state._data[state._pos];
			FunJsonToken first_token;
			if (first == '{') {
				json_object(&state, &first_token);
			} else if (first == '[') {
				json_array(&state, &first_token);
			} else {
				return ERROR_RESULT_JSON_PARSE_ERROR;
			}
		}

		FunJsonToken t;
		ErrorResult err;

		if (is_index) {
			uint64_t target_idx = 0;
			for (uint64_t i = 0; i < seg_len; i++)
				target_idx = target_idx * 10 + (uint64_t)(p[i] - '0');

			uint64_t idx = 0;
			while (1) {
				err = fun_json_next(&state, &t);
				if (fun_error_is_error(err))
					return err;
				if (t.type == FUN_JSON_TOKEN_END)
					return ERROR_RESULT_JSON_PATH_NOT_FOUND;
				if (t.type == FUN_JSON_INCOMPLETE)
					return ERROR_RESULT_JSON_INCOMPLETE;
				if ((t.type == FUN_JSON_ARRAY_END && t.depth <= state._depth))
					return ERROR_RESULT_JSON_PATH_NOT_FOUND;
				if (t.depth == state._depth &&
					(t.type == FUN_JSON_OBJECT_START ||
					 t.type == FUN_JSON_ARRAY_START ||
					 t.type == FUN_JSON_STRING || t.type == FUN_JSON_NUMBER ||
					 t.type == FUN_JSON_BOOL || t.type == FUN_JSON_NULL)) {
					if (idx == target_idx)
						goto found_element;
					idx++;
				}
			}
		} else {
			while (1) {
				err = fun_json_next(&state, &t);
				if (fun_error_is_error(err))
					return err;
				if (t.type == FUN_JSON_TOKEN_END ||
					(t.type == FUN_JSON_OBJECT_END && t.depth <= state._depth))
					return ERROR_RESULT_JSON_PATH_NOT_FOUND;
				if (t.type == FUN_JSON_INCOMPLETE)
					return ERROR_RESULT_JSON_INCOMPLETE;
				if (t.type == FUN_JSON_KEY && t.depth == state._depth) {
					if (json_raw_equals_decoded(t.value, t.length, p,
												seg_len)) {
						goto found_element;
					}
				}
			}
		}

found_element:
		p = *seg_end ? seg_end + 1 : seg_end;
		if (!*p && check_end)
			break;
	}

	return fun_json_next(&state, token);
}

ErrorResult fun_json_validate(String data, uint64_t len)
{
	if (data == NULL)
		return ERROR_RESULT_NULL_POINTER;

	FunJsonState state;
	ErrorResult err = fun_json_init(&state, (char *)data, len);
	if (fun_error_is_error(err))
		return err;

	FunJsonToken token;
	err = fun_json_next(&state, &token);
	if (fun_error_is_error(err))
		return err;
	if (token.type == FUN_JSON_TOKEN_END || token.type == FUN_JSON_INCOMPLETE)
		return ERROR_RESULT_JSON_PARSE_ERROR;

	bool is_container = token.type == FUN_JSON_OBJECT_START ||
						token.type == FUN_JSON_ARRAY_START;
	if (is_container) {
		while (state._depth > 0) {
			err = fun_json_next(&state, &token);
			if (fun_error_is_error(err))
				return err;
			if (token.type == FUN_JSON_TOKEN_END ||
				token.type == FUN_JSON_INCOMPLETE)
				return ERROR_RESULT_JSON_PARSE_ERROR;
		}
	}

	// Only JSON whitespace may follow the complete root value. Any other
	// present byte is trailing content, taking precedence over tokenizer
	// contextual colon/structural rules.
	while (state._pos < state._len && json_is_whitespace(data[state._pos]))
		state._pos++;
	if (state._pos < state._len)
		return ERROR_RESULT_JSON_PARSE_ERROR;
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_json_query(String data, uint64_t len, String path,
						   FunJsonToken *token)
{
	if (data == NULL || path == NULL || token == NULL)
		return ERROR_RESULT_NULL_POINTER;
	ErrorResult err = fun_json_validate(data, len);
	if (fun_error_is_error(err))
		return err;
	return json_query_scan(data, len, path, token, true);
}

// === Extractors ===

ErrorResult fun_json_token_copy_string(FunJsonToken *token, OutputString out,
									   uint64_t out_size)
{
	if (token == NULL || out == NULL)
		return ERROR_RESULT_NULL_POINTER;
	if (token->type != FUN_JSON_STRING && token->type != FUN_JSON_KEY)
		return ERROR_RESULT_JSON_TYPE_MISMATCH;

	uint64_t decoded = 0;
	ErrorResult err =
		json_decode_string(token->value, token->length, NULL, 0, &decoded);
	if (fun_error_is_error(err))
		return err;
	if (decoded >= out_size)
		return ERROR_RESULT_BUFFER_TOO_SMALL;

	err = json_decode_string(token->value, token->length, out, out_size - 1,
							 &decoded);
	if (fun_error_is_error(err))
		return err;
	out[decoded] = '\0';
	return ERROR_RESULT_NO_ERROR;
}

static int64_tResult json_str_to_int(String s, uint64_t len)
{
	int64_tResult result;
	result.error = ERROR_RESULT_NO_ERROR;
	result.value = 0;

	if (len == 0) {
		result.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
		return result;
	}

	uint64_t i = 0;
	bool neg = false;

	if (s[0] == '-') {
		neg = true;
		i++;
	}

	while (i < len) {
		if (s[i] < '0' || s[i] > '9') {
			result.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
			return result;
		}
		int64_t prev = result.value;
		result.value = result.value * 10 + (int64_t)(s[i] - '0');
		if (result.value < prev) {
			result.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
			return result;
		}
		i++;
	}

	if (neg)
		result.value = -result.value;
	return result;
}

int64_tResult fun_json_token_as_int(FunJsonToken *token)
{
	int64_tResult r;
	r.value = 0;
	r.error = ERROR_RESULT_NO_ERROR;

	if (token == NULL) {
		r.error = ERROR_RESULT_NULL_POINTER;
		return r;
	}
	if (token->type != FUN_JSON_NUMBER) {
		r.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
		return r;
	}
	return json_str_to_int(token->value, token->length);
}

// Nearest binary64 values of 10^0 .. 10^308 for O(1) decimal scaling.
static const double JSON_POW10[309] = {
	1e0,   1e1,	  1e2,	 1e3,	1e4,   1e5,	  1e6,	 1e7,	1e8,   1e9,	  1e10,
	1e11,  1e12,  1e13,	 1e14,	1e15,  1e16,  1e17,	 1e18,	1e19,  1e20,  1e21,
	1e22,  1e23,  1e24,	 1e25,	1e26,  1e27,  1e28,	 1e29,	1e30,  1e31,  1e32,
	1e33,  1e34,  1e35,	 1e36,	1e37,  1e38,  1e39,	 1e40,	1e41,  1e42,  1e43,
	1e44,  1e45,  1e46,	 1e47,	1e48,  1e49,  1e50,	 1e51,	1e52,  1e53,  1e54,
	1e55,  1e56,  1e57,	 1e58,	1e59,  1e60,  1e61,	 1e62,	1e63,  1e64,  1e65,
	1e66,  1e67,  1e68,	 1e69,	1e70,  1e71,  1e72,	 1e73,	1e74,  1e75,  1e76,
	1e77,  1e78,  1e79,	 1e80,	1e81,  1e82,  1e83,	 1e84,	1e85,  1e86,  1e87,
	1e88,  1e89,  1e90,	 1e91,	1e92,  1e93,  1e94,	 1e95,	1e96,  1e97,  1e98,
	1e99,  1e100, 1e101, 1e102, 1e103, 1e104, 1e105, 1e106, 1e107, 1e108, 1e109,
	1e110, 1e111, 1e112, 1e113, 1e114, 1e115, 1e116, 1e117, 1e118, 1e119, 1e120,
	1e121, 1e122, 1e123, 1e124, 1e125, 1e126, 1e127, 1e128, 1e129, 1e130, 1e131,
	1e132, 1e133, 1e134, 1e135, 1e136, 1e137, 1e138, 1e139, 1e140, 1e141, 1e142,
	1e143, 1e144, 1e145, 1e146, 1e147, 1e148, 1e149, 1e150, 1e151, 1e152, 1e153,
	1e154, 1e155, 1e156, 1e157, 1e158, 1e159, 1e160, 1e161, 1e162, 1e163, 1e164,
	1e165, 1e166, 1e167, 1e168, 1e169, 1e170, 1e171, 1e172, 1e173, 1e174, 1e175,
	1e176, 1e177, 1e178, 1e179, 1e180, 1e181, 1e182, 1e183, 1e184, 1e185, 1e186,
	1e187, 1e188, 1e189, 1e190, 1e191, 1e192, 1e193, 1e194, 1e195, 1e196, 1e197,
	1e198, 1e199, 1e200, 1e201, 1e202, 1e203, 1e204, 1e205, 1e206, 1e207, 1e208,
	1e209, 1e210, 1e211, 1e212, 1e213, 1e214, 1e215, 1e216, 1e217, 1e218, 1e219,
	1e220, 1e221, 1e222, 1e223, 1e224, 1e225, 1e226, 1e227, 1e228, 1e229, 1e230,
	1e231, 1e232, 1e233, 1e234, 1e235, 1e236, 1e237, 1e238, 1e239, 1e240, 1e241,
	1e242, 1e243, 1e244, 1e245, 1e246, 1e247, 1e248, 1e249, 1e250, 1e251, 1e252,
	1e253, 1e254, 1e255, 1e256, 1e257, 1e258, 1e259, 1e260, 1e261, 1e262, 1e263,
	1e264, 1e265, 1e266, 1e267, 1e268, 1e269, 1e270, 1e271, 1e272, 1e273, 1e274,
	1e275, 1e276, 1e277, 1e278, 1e279, 1e280, 1e281, 1e282, 1e283, 1e284, 1e285,
	1e286, 1e287, 1e288, 1e289, 1e290, 1e291, 1e292, 1e293, 1e294, 1e295, 1e296,
	1e297, 1e298, 1e299, 1e300, 1e301, 1e302, 1e303, 1e304, 1e305, 1e306, 1e307,
	1e308,
};

static double json_scale_pow10(double mantissa, int64_t scale)
{
	// Above binary64's decimal range (mantissa >= 1): the deliberate
	// * 10.0 overflow produces infinity without <math.h>.
	if (scale > 308)
		return mantissa * JSON_POW10[308] * 10.0;
	if (scale >= 0)
		return mantissa * JSON_POW10[(int)scale];
	int64_t n = -scale;
	if (n <= 308)
		return mantissa / JSON_POW10[(int)n];
	// Scales 309..340 split into two divisions so subnormals are produced
	// without underflowing to zero early.
	if (n <= 340)
		return (mantissa / JSON_POW10[308]) *
			   (1.0 / JSON_POW10[(int)(n - 308)]);
	// -scale > 340: even the largest 17-digit mantissa underflows to zero.
	return 0.0;
}

doubleResult fun_json_token_as_double(FunJsonToken *token)
{
	doubleResult r;
	r.value = 0.0;
	r.error = ERROR_RESULT_NO_ERROR;

	if (token == NULL) {
		r.error = ERROR_RESULT_NULL_POINTER;
		return r;
	}
	if (token->type != FUN_JSON_NUMBER) {
		r.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
		return r;
	}

	uint64_t i = 0;
	uint64_t len = token->length;
	String s = token->value;
	double sign = 1.0;

	if (i < len && s[i] == '-') {
		sign = -1.0;
		i++;
	}

	double mantissa = 0.0;
	int64_t scale = 0;
	int significant = 0;

	while (i < len && json_is_digit(s[i])) {
		int digit = s[i] - '0';
		if (significant != 0 || digit != 0) {
			if (significant < 17) {
				mantissa = mantissa * 10.0 + (double)digit;
				significant++;
			} else {
				scale++;
			}
		}
		i++;
	}

	if (i < len && s[i] == '.') {
		i++;
		while (i < len && json_is_digit(s[i])) {
			int digit = s[i] - '0';
			if (significant == 0 && digit == 0) {
				scale--;
			} else if (significant < 17) {
				mantissa = mantissa * 10.0 + (double)digit;
				significant++;
				scale--;
			}
			// Fraction digits after the 17-digit cap are truncated.
			i++;
		}
	}

	if (i < len && (s[i] == 'e' || s[i] == 'E')) {
		i++;
		bool exp_neg = false;
		if (i < len && (s[i] == '+' || s[i] == '-')) {
			exp_neg = (s[i] == '-');
			i++;
		}
		int64_t abs_scale = scale < 0 ? -scale : scale;
		int64_t cap = abs_scale + 400;
		int64_t exp_magnitude = 0;
		bool saturated = false;
		while (i < len && json_is_digit(s[i])) {
			if (!saturated) {
				exp_magnitude = exp_magnitude * 10 + (int64_t)(s[i] - '0');
				if (exp_magnitude > cap)
					saturated = true;
			}
			i++;
		}
		if (exp_neg)
			scale -= exp_magnitude;
		else
			scale += exp_magnitude;
	}

	if (mantissa == 0.0) {
		r.value = sign * 0.0;
		return r;
	}
	r.value = sign * json_scale_pow10(mantissa, scale);
	return r;
}

boolResult fun_json_token_as_bool(FunJsonToken *token)
{
	boolResult r;
	r.value = false;
	r.error = ERROR_RESULT_NO_ERROR;

	if (token == NULL) {
		r.error = ERROR_RESULT_NULL_POINTER;
		return r;
	}
	if (token->type != FUN_JSON_BOOL) {
		r.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
		return r;
	}
	r.value = true;
	return r;
}

boolResult fun_json_token_is_null(FunJsonToken *token)
{
	boolResult r;
	r.value = false;
	r.error = ERROR_RESULT_NO_ERROR;

	if (token == NULL) {
		r.error = ERROR_RESULT_NULL_POINTER;
		return r;
	}
	r.value = (token->type == FUN_JSON_NULL);
	return r;
}

bool fun_json_token_value_equals(FunJsonToken *token, String expected)
{
	if (token == NULL || expected == NULL)
		return false;
	if (token->value == NULL)
		return false;

	uint64_t elen = fun_string_length(expected);
	if (token->type == FUN_JSON_STRING || token->type == FUN_JSON_KEY)
		return json_raw_equals_decoded(token->value, token->length, expected,
									   elen);
	if (token->length != elen)
		return false;
	return json_bytes_equal(token->value, token->length, expected, elen);
}

// === Convenience combinators ===

ErrorResult fun_json_query_string(String data, uint64_t len, String path,
								  OutputString out, uint64_t out_size)
{
	FunJsonToken token;
	ErrorResult err = fun_json_query(data, len, path, &token);
	if (fun_error_is_error(err))
		return err;
	return fun_json_token_copy_string(&token, out, out_size);
}

int64_tResult fun_json_query_int(String data, uint64_t len, String path)
{
	FunJsonToken token;
	int64_tResult r;
	r.value = 0;
	r.error = ERROR_RESULT_NO_ERROR;

	ErrorResult err = fun_json_query(data, len, path, &token);
	if (fun_error_is_error(err)) {
		r.error = err;
		return r;
	}
	return fun_json_token_as_int(&token);
}

doubleResult fun_json_query_double(String data, uint64_t len, String path)
{
	FunJsonToken token;
	doubleResult r;
	r.value = 0.0;
	r.error = ERROR_RESULT_NO_ERROR;

	ErrorResult err = fun_json_query(data, len, path, &token);
	if (fun_error_is_error(err)) {
		r.error = err;
		return r;
	}
	return fun_json_token_as_double(&token);
}

boolResult fun_json_query_bool(String data, uint64_t len, String path)
{
	FunJsonToken token;
	boolResult r;
	r.value = false;
	r.error = ERROR_RESULT_NO_ERROR;

	ErrorResult err = fun_json_query(data, len, path, &token);
	if (fun_error_is_error(err)) {
		r.error = err;
		return r;
	}
	if (token.type != FUN_JSON_BOOL) {
		r.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
		return r;
	}
	r.value = true;
	return r;
}

// === Array extractors ===

static uint64_tResult json_walk_number_array(String data, uint64_t len,
											 String path, void *out,
											 uint64_t max_count, bool is_int)
{
	uint64_tResult r;
	r.value = 0;
	r.error = ERROR_RESULT_NO_ERROR;

	FunJsonToken token;
	ErrorResult err = fun_json_query(data, len, path, &token);
	if (fun_error_is_error(err)) {
		r.error = err;
		return r;
	}
	if (token.type != FUN_JSON_ARRAY_START) {
		r.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
		return r;
	}

	FunJsonState state;
	char *mutable_data = (char *)data;

	state._data = mutable_data;
	state._pos = 0;
	state._len = len;
	state._depth = token.depth;
	state._in_array[state._depth] = true;
	state._array_index[state._depth] = 0;
	state._expecting_value[state._depth] = true;
	state._expecting_comma[state._depth] = false;
	state._expecting_key[state._depth] = false;
	state._after_comma[state._depth] = false;
	state._save_pos = 0;
	state._streaming = false;
	state._pending = false;

	r.value = token.value ? (uint64_t)(token.value - data) + 1 : 1;
	state._pos = r.value;
	r.value = 0;

	while (r.value < max_count) {
		FunJsonToken t;
		err = fun_json_next(&state, &t);
		if (fun_error_is_error(err)) {
			r.error = err;
			return r;
		}
		if (t.type == FUN_JSON_TOKEN_END)
			break;
		if (t.type == FUN_JSON_INCOMPLETE) {
			r.error = ERROR_RESULT_JSON_INCOMPLETE;
			return r;
		}
		if (t.type == FUN_JSON_ARRAY_END && t.depth <= token.depth)
			break;
		if (t.type != FUN_JSON_NUMBER) {
			r.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
			return r;
		}
		if (is_int) {
			int64_tResult ir = fun_json_token_as_int(&t);
			if (fun_error_is_error(ir.error)) {
				r.error = ir.error;
				return r;
			}
			((int64_t *)out)[r.value] = ir.value;
		} else {
			doubleResult dr = fun_json_token_as_double(&t);
			if (fun_error_is_error(dr.error)) {
				r.error = dr.error;
				return r;
			}
			((double *)out)[r.value] = dr.value;
		}
		r.value++;
	}
	return r;
}

uint64_tResult fun_json_query_int_array(String data, uint64_t len, String path,
										int64_t *out, uint64_t max_count)
{
	return json_walk_number_array(data, len, path, (void *)out, max_count,
								  true);
}

uint64_tResult fun_json_query_double_array(String data, uint64_t len,
										   String path, double *out,
										   uint64_t max_count)
{
	return json_walk_number_array(data, len, path, (void *)out, max_count,
								  false);
}

uint64_tResult fun_json_query_string_array(String data, uint64_t len,
										   String path, OutputString buffer,
										   uint64_t buffer_size)
{
	uint64_tResult r;
	r.value = 0;
	r.error = ERROR_RESULT_NO_ERROR;

	FunJsonToken token;
	ErrorResult err = fun_json_query(data, len, path, &token);
	if (fun_error_is_error(err)) {
		r.error = err;
		return r;
	}
	if (token.type != FUN_JSON_ARRAY_START) {
		r.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
		return r;
	}

	FunJsonState state;
	char *mutable_data = (char *)data;

	state._data = mutable_data;
	state._pos = 0;
	state._len = len;
	state._depth = token.depth;
	state._in_array[state._depth] = true;
	state._array_index[state._depth] = 0;
	state._expecting_value[state._depth] = true;
	state._expecting_comma[state._depth] = false;
	state._expecting_key[state._depth] = false;
	state._after_comma[state._depth] = false;
	state._save_pos = 0;
	state._streaming = false;
	state._pending = false;

	uint64_t vp = token.value ? (uint64_t)(token.value - data) + 1 : 1;
	state._pos = vp;

	uint64_t buf_pos = 0;
	while (1) {
		FunJsonToken t;
		err = fun_json_next(&state, &t);
		if (fun_error_is_error(err)) {
			r.error = err;
			return r;
		}
		if (t.type == FUN_JSON_ARRAY_END || t.type == FUN_JSON_TOKEN_END)
			break;
		if (t.type == FUN_JSON_INCOMPLETE) {
			r.error = ERROR_RESULT_JSON_INCOMPLETE;
			return r;
		}
		if (t.type != FUN_JSON_STRING) {
			r.error = ERROR_RESULT_JSON_TYPE_MISMATCH;
			return r;
		}
		uint64_t decoded = 0;
		err = json_decode_string(t.value, t.length, NULL, 0, &decoded);
		if (fun_error_is_error(err)) {
			r.error = err;
			return r;
		}
		if (buf_pos > buffer_size || decoded >= buffer_size - buf_pos)
			break;
		err = json_decode_string(t.value, t.length, buffer + buf_pos,
								 buffer_size - buf_pos - 1, &decoded);
		if (fun_error_is_error(err)) {
			r.error = err;
			return r;
		}
		buffer[buf_pos + decoded] = '\0';
		buf_pos += decoded + 1;
		r.value++;
	}
	return r;
}

// === init_at_path ===

ErrorResult fun_json_init_at_path(FunJsonState *state, char *data, uint64_t len,
								  String path, uint64_t *base_depth)
{
	if (state == NULL || data == NULL || path == NULL || base_depth == NULL)
		return ERROR_RESULT_NULL_POINTER;

	FunJsonToken token;
	ErrorResult err = json_query_scan(data, len, path, &token, false);
	if (fun_error_is_error(err))
		return err;
	if (token.depth == 0)
		return ERROR_RESULT_JSON_PATH_NOT_FOUND;

	*base_depth = token.depth;

	state->_data = data;
	state->_pos = token.value ? (uint64_t)(token.value - data) : 0;
	state->_len = len;
	state->_depth = token.depth - 1;
	state->_in_array[dc(state)] = false;
	state->_array_index[dc(state)] = 0;
	state->_expecting_key[dc(state)] = false;
	state->_expecting_value[dc(state)] = true;
	state->_expecting_comma[dc(state)] = false;
	state->_after_comma[dc(state)] = false;
	state->_save_pos = 0;
	state->_streaming = false;
	state->_pending = false;

	return ERROR_RESULT_NO_ERROR;
}
