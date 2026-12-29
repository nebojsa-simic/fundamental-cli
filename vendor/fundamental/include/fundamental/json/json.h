#ifndef LIBRARY_JSON_H
#define LIBRARY_JSON_H

#include "../error/error.h"
#include "../string/string.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FUN_JSON_MAX_DEPTH 32

typedef enum {
	FUN_JSON_OBJECT_START,
	FUN_JSON_OBJECT_END,
	FUN_JSON_ARRAY_START,
	FUN_JSON_ARRAY_END,
	FUN_JSON_STRING,
	FUN_JSON_NUMBER,
	FUN_JSON_BOOL,
	FUN_JSON_NULL,
	FUN_JSON_KEY,
	FUN_JSON_TOKEN_END,
	FUN_JSON_INCOMPLETE
} FunJsonTokenType;

typedef struct {
	FunJsonTokenType type;
	String value;
	uint64_t length;
	uint64_t depth;
	bool parent_is_array;
	uint64_t array_index;
} FunJsonToken;

typedef struct {
	char *_data;
	uint64_t _pos;
	uint64_t _len;
	uint64_t _depth;
	uint64_t _array_index[FUN_JSON_MAX_DEPTH + 1];
	bool _in_array[FUN_JSON_MAX_DEPTH + 1];
	bool _expecting_key[FUN_JSON_MAX_DEPTH + 1];
	bool _expecting_value[FUN_JSON_MAX_DEPTH + 1];
	bool _expecting_comma[FUN_JSON_MAX_DEPTH + 1];
	// Per-depth flag set when a comma was consumed and cleared when a value
	// is accepted or a container is entered; distinguishes an empty
	// container from one whose closer follows a trailing comma.
	bool _after_comma[FUN_JSON_MAX_DEPTH + 1];
	uint64_t _save_pos;
	bool _streaming;
	bool _pending;
} FunJsonState;

// Token value contract:
//   STRING and KEY tokens expose value/length as the raw byte span between
//   the quotes: value points at the first byte after the opening quote and
//   length is the raw byte count with escapes intact. The span is NOT
//   NUL-terminated. Callers use token.length or decoded extraction
//   (fun_json_token_copy_string / fun_json_query_string). NUMBER tokens point
//   at the raw number text with its byte length and are not NUL-terminated;
//   OBJECT_START/ARRAY_START point at the opening delimiter with length 0.
//   BOOL/NULL tokens and OBJECT_END/ARRAY_END tokens have value == NULL and
//   length == 0.
//
// Buffer mutability:
//   char *data is kept for API compatibility and so fun_json_compact can move
//   bytes in a streaming window. fun_json_init, tokenization, query,
//   fun_json_validate and all extractors never modify input bytes; only an
//   explicit fun_json_compact call moves bytes.
//
// Strict tokenization:
//   STRING/KEY content is strictly validated (escapes other than
//   \" \\ \/ \b \f \n \r \t \uXXXX, non-hex or truncated \uXXXX, lone or
//   unpaired surrogates, raw control bytes below 0x20 and invalid UTF-8 are
//   rejected). In streaming mode a token merely truncated at a window end
//   yields FUN_JSON_INCOMPLETE with rollback intact; wholly present invalid
//   content returns an error immediately. Numbers and literals end only at
//   JSON whitespace, ',', ']', '}' or ':' (or non-streaming end of input); a
//   grammar-complete number or literal at a streaming window end yields
//   FUN_JSON_INCOMPLETE until a following byte proves the token ended
//   (non-streaming EOF proves the end and completes the token).
//   Window-drained input still yields FUN_JSON_TOKEN_END.
//
// Structural strictness:
//   Mismatched/illegal closing delimiters and misplaced/illegal/duplicate
//   colons are ERROR_CODE_JSON_UNEXPECTED_TOKEN (276) before missing-comma or
//   missing-colon rules. A non-colon byte after an object key is
//   ERROR_CODE_JSON_MISSING_COLON (275); EOF immediately after a key yields
//   FUN_JSON_TOKEN_END. Leading/duplicate/trailing commas and invalid
//   literals/value starts are 276; missing commas are ERROR_CODE_JSON_MISSING_COMMA
//   (277); malformed numbers are ERROR_CODE_JSON_INVALID_NUMBER (272);
//   attached non-boundary bytes on literals are 276 and on numbers are 272.

// === Initialization (Layer 1 — mutable buffer) ===

// Initialisation never modifies the input bytes.
ErrorResult fun_json_init(FunJsonState *state, char *data, uint64_t len);
// Finds the value at path and positions state inside it. Key segments match
// by decoded UTF-8 value; path segments are plain NUL-terminated UTF-8, not
// JSON-escaped, so a key containing \u0000 cannot match a path segment. This
// is a Layer 1 helper: it validates only tokens it consumes and does not
// validate the remainder of the document after the path.
ErrorResult fun_json_init_at_path(FunJsonState *state, char *data, uint64_t len,
								  String path, uint64_t *base_depth);

// === Streaming support ===

// Extends the available length of a streaming window and resumes a pending
// token from the offset recorded when it was rolled back.
//
// Caller obligation: after fun_json_compact() returns `retained`, append the
// next `n` bytes at offset `retained` and pass `retained + n` as `new_len`.
// FunJsonState carries no capacity, so `new_len` is a caller assertion the
// module cannot verify: it must fit the caller's allocation.
ErrorResult fun_json_feed(FunJsonState *state, uint64_t new_len);

// Shifts the still-needed bytes of a streaming window to offset 0 and returns
// the retained byte count. The shift starts at the pending token's resume
// offset when a token is pending, and at the cursor otherwise, so a document
// larger than the buffer can be parsed.
//
// A state left by a failed parse, or one never put into streaming mode, may
// hold a cursor past the available length (an unterminated `\u` escape does
// this); the cursor is clamped to the window end, so compaction then discards
// the window and returns 0. Callers must not rely on retained bytes after a
// parse error.
//
// Caller obligation: compaction moves bytes, so it invalidates every
// FunJsonToken value pointer previously yielded from the window. Consume or
// copy a token's value before the next compaction, then append new bytes at
// the returned offset.
uint64_tResult fun_json_compact(FunJsonState *state);

// === Token iteration (Layer 1) ===

ErrorResult fun_json_next(FunJsonState *state, FunJsonToken *token);
ErrorResult fun_json_next_at(FunJsonState *state, uint64_t depth,
							 FunJsonToken *token);

// === Iteration helpers (Layer 1) ===

ErrorResult fun_json_skip_value(FunJsonState *state);
// Matches KEY tokens by decoded UTF-8 value; validates only the tokens it
// consumes. A key containing \u0000 cannot match a NUL-terminated key
// argument.
ErrorResult fun_json_find_key(FunJsonState *state, uint64_t depth, String key,
							  FunJsonToken *token);

// === Validation (Layer 2 - non-mutating, no heap) ===

// Validates a complete JSON document: exactly one root value followed only by
// optional JSON whitespace. Bounded strictly by len (never reads past
// data + len), non-mutating and no heap allocation. data == NULL returns
// ERROR_CODE_NULL_POINTER (checked before length). Empty or whitespace-only
// input -> ERROR_CODE_JSON_PARSE_ERROR (270). Unclosed containers -> 270.
// After a complete root value (scalar or container) ANY remaining
// non-whitespace byte is trailing content -> 270 regardless of the byte
// (including ']' and ':'), taking precedence over tokenizer contextual 276
// rules. Malformed string content -> 270; a valid-prefix string cut off by
// non-streaming end of input -> ERROR_CODE_JSON_UNTERMINATED_STRING (271).
// Other tokenizer errors propagate: invalid number 272, nesting deeper than
// FUN_JSON_MAX_DEPTH 273, missing colon 275, unexpected token 276, missing
// comma 277. Exactly FUN_JSON_MAX_DEPTH nested containers are accepted.
ErrorResult fun_json_validate(String data, uint64_t len);

// === Query (Layer 2 — non-mutating, idempotent) ===

// Validates the whole document with fun_json_validate before scanning the
// path; malformed content anywhere (including after the matched path or when
// the path does not exist) returns the validation error, taking precedence
// over ERROR_CODE_JSON_PATH_NOT_FOUND. Once validation passes, the path scan
// stops at the match. Keys are matched by decoded UTF-8 value; path segments
// are plain NUL-terminated UTF-8 (not JSON-escaped), so a key containing
// \u0000 cannot match a path segment. The input buffer is never modified.
ErrorResult fun_json_query(String data, uint64_t len, String path,
						   FunJsonToken *token);

// === Extractors (work on any token) ===

// For STRING and KEY tokens, decodes JSON escapes (including surrogate pairs
// to one code point / UTF-8 sequence) from the raw token span into out;
// \u0000 decodes to an embedded NUL byte. out_size includes the terminating
// NUL: decoded_len + 1 <= out_size is required, otherwise
// ERROR_CODE_BUFFER_TOO_SMALL is returned and out is not modified. The
// terminator is written at out[decoded_len].
ErrorResult fun_json_token_copy_string(FunJsonToken *token, OutputString out,
									   uint64_t out_size);
int64_tResult fun_json_token_as_int(FunJsonToken *token);
// Number-to-double extraction contract (shared by fun_json_token_as_double,
// fun_json_query_double and fun_json_query_double_array):
//   - Conversion is O(token length), with no loop proportional to the
//     exponent value; arbitrarily long exponent digit strings are scanned
//     once.
//   - At most the first 17 significant decimal digits are kept, accumulated
//     left to right in binary64 (Horner form); further digits are truncated,
//     not rounded. The decimal scale is tracked separately and applied with
//     nearest-binary64 power-of-ten scaling, so results are deterministic but
//     not always correctly rounded for arbitrary inputs (for example, 1e-307
//     is one ulp above the nearest binary64 literal).
//   - Explicit exponent digits saturate relative to the tracked scale
//     (|scale| + 400): cancellation stays exact, while huge exponents yield a
//     defined saturation.
//   - Out-of-range values are not errors: positive overflow (scale > 308 or
//     multiplication overflow) yields signed infinity, underflow yields signed
//     zero; a zero mantissa yields signed zero for any exponent and never NaN.
//   - Null token -> ERROR_CODE_NULL_POINTER; non-number token ->
//     ERROR_CODE_JSON_TYPE_MISMATCH (279); no new error code is introduced.
doubleResult fun_json_token_as_double(FunJsonToken *token);
boolResult fun_json_token_as_bool(FunJsonToken *token);
boolResult fun_json_token_is_null(FunJsonToken *token);
// For STRING and KEY tokens, compares the decoded UTF-8 value against the
// NUL-terminated expected string; for other tokens compares raw token bytes.
// A decoded value containing \u0000 never compares equal.
bool fun_json_token_value_equals(FunJsonToken *token, String expected);

// === Convenience combinators (Layer 2 — non-mutating) ===

// All combinators inherit fun_json_query's whole-document validation and
// decoded key matching. fun_json_query_string decodes escapes like
// fun_json_token_copy_string (out_size includes the terminating NUL; too-small
// buffers return ERROR_CODE_BUFFER_TOO_SMALL without modifying out).
ErrorResult fun_json_query_string(String data, uint64_t len, String path,
								  OutputString out, uint64_t out_size);
int64_tResult fun_json_query_int(String data, uint64_t len, String path);
// Inherits the bounded double extraction contract of
// fun_json_token_as_double.
doubleResult fun_json_query_double(String data, uint64_t len, String path);
boolResult fun_json_query_bool(String data, uint64_t len, String path);

// === Array extractors (Layer 2 — non-mutating) ===

// All array extractors inherit fun_json_query's whole-document validation.
// fun_json_query_string_array decodes each element into buffer sequentially;
// each output is NUL-terminated and sized by decoded length plus one. It stops
// before the first element that does not fit without writing partial bytes and
// returns the count copied so far with no error (never
// ERROR_CODE_BUFFER_TOO_SMALL). Embedded \u0000 bytes are preserved and are
// indistinguishable from element boundaries when walking with NUL-terminated
// strings.
uint64_tResult fun_json_query_int_array(String data, uint64_t len, String path,
										int64_t *out, uint64_t max_count);
// Each element inherits the bounded double extraction contract of
// fun_json_token_as_double.
uint64_tResult fun_json_query_double_array(String data, uint64_t len,
										   String path, double *out,
										   uint64_t max_count);
uint64_tResult fun_json_query_string_array(String data, uint64_t len,
										   String path, OutputString buffer,
										   uint64_t buffer_size);

// === Iteration callback (Layer 2 — non-mutating) ===

typedef ErrorResult (*FunJsonEachFn)(FunJsonToken *element, uint64_t index,
									 void *context, FunJsonState *state);

// Validates the whole document via fun_json_query before invoking fn.
ErrorResult fun_json_for_each(String data, uint64_t len, String path,
							  FunJsonEachFn fn, void *context);

#endif // LIBRARY_JSON_H
