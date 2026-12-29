#include "package/spec.h"
#include "package/spec_internal.h"

/* ─── Byte helpers (no C stdlib) ─────────────────────────────────── */
/* Local loops operate on length-bounded slices and keep the module self-contained. */

static size_t spec_string_length(String text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

static int spec_bytes_equal(const char *left, const char *right, size_t length)
{
	for (size_t i = 0; i < length; i++) {
		if (left[i] != right[i])
			return 0;
	}
	return 1;
}

static int spec_is_ascii_alpha(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static int spec_is_scheme_char(char c)
{
	return spec_is_ascii_alpha(c) || (c >= '0' && c <= '9') || c == '+' ||
		   c == '.' || c == '-';
}

static int spec_is_hex_digit(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
		   (c >= 'A' && c <= 'F');
}

static char spec_lower_hex(char c)
{
	if (c >= 'A' && c <= 'F')
		return (char)(c - 'A' + 'a');
	return c;
}

/* ─── Scheme classification ──────────────────────────────────────── */

static int spec_match_scheme(const char *text, size_t length,
							 FunDepSpecScheme *scheme)
{
	if (length == 6 && spec_bytes_equal(text, "github", 6)) {
		*scheme = FUN_DEP_SPEC_SCHEME_GITHUB;
		return 1;
	}
	if (length == 5 && spec_bytes_equal(text, "https", 5)) {
		*scheme = FUN_DEP_SPEC_SCHEME_HTTPS;
		return 1;
	}
	if (length == 4 && spec_bytes_equal(text, "http", 4)) {
		*scheme = FUN_DEP_SPEC_SCHEME_HTTP;
		return 1;
	}
	if (length == 3 && spec_bytes_equal(text, "ssh", 3)) {
		*scheme = FUN_DEP_SPEC_SCHEME_SSH;
		return 1;
	}
	if (length == 3 && spec_bytes_equal(text, "git", 3)) {
		*scheme = FUN_DEP_SPEC_SCHEME_GIT;
		return 1;
	}
	if (length == 8 && spec_bytes_equal(text, "git+file", 8)) {
		*scheme = FUN_DEP_SPEC_SCHEME_GIT_FILE;
		return 1;
	}
	if (length == 4 && spec_bytes_equal(text, "file", 4)) {
		*scheme = FUN_DEP_SPEC_SCHEME_FILE;
		return 1;
	}
	return 0;
}

static size_t spec_scheme_prefix_length(FunDepSpecScheme scheme)
{
	switch (scheme) {
	case FUN_DEP_SPEC_SCHEME_GITHUB:
		return 9; /* "github://" */
	case FUN_DEP_SPEC_SCHEME_HTTPS:
		return 8; /* "https://" */
	case FUN_DEP_SPEC_SCHEME_HTTP:
		return 7; /* "http://" */
	case FUN_DEP_SPEC_SCHEME_SSH:
		return 6; /* "ssh://" */
	case FUN_DEP_SPEC_SCHEME_GIT:
		return 6; /* "git://" */
	case FUN_DEP_SPEC_SCHEME_GIT_FILE:
		return 11; /* "git+file://" */
	case FUN_DEP_SPEC_SCHEME_FILE:
		return 7; /* "file://" */
	}
	return 0;
}

static FunDepSpecTransport spec_transport_for(FunDepSpecScheme scheme)
{
	switch (scheme) {
	case FUN_DEP_SPEC_SCHEME_GITHUB:
		return FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE;
	case FUN_DEP_SPEC_SCHEME_FILE:
		return FUN_DEP_SPEC_TRANSPORT_FILE;
	case FUN_DEP_SPEC_SCHEME_HTTPS:
	case FUN_DEP_SPEC_SCHEME_HTTP:
	case FUN_DEP_SPEC_SCHEME_SSH:
	case FUN_DEP_SPEC_SCHEME_GIT:
	case FUN_DEP_SPEC_SCHEME_GIT_FILE:
		return FUN_DEP_SPEC_TRANSPORT_GIT;
	}
	return FUN_DEP_SPEC_TRANSPORT_GIT;
}

static int spec_is_url_transport_scheme(FunDepSpecScheme scheme)
{
	return scheme == FUN_DEP_SPEC_SCHEME_HTTPS ||
		   scheme == FUN_DEP_SPEC_SCHEME_HTTP ||
		   scheme == FUN_DEP_SPEC_SCHEME_SSH ||
		   scheme == FUN_DEP_SPEC_SCHEME_GIT;
}

/* ─── Reference validation (git check-ref-format style) ──────────── */

static int spec_ref_is_latest(const char *ref, size_t length)
{
	return length == 6 && spec_bytes_equal(ref, "latest", 6);
}

int fun_dep_spec_reference_format_valid(const char *ref, size_t length)
{
	if (ref == NULL || length == 0)
		return 0;
	if (ref[0] == '/' || ref[length - 1] == '/' || ref[length - 1] == '.')
		return 0;

	for (size_t i = 0; i < length; i++) {
		unsigned char c = (unsigned char)ref[i];
		if (c <= 0x1F || c == 0x7F || c == ' ' || c == '~' || c == '^' ||
			c == ':' || c == '?' || c == '*' || c == '[' || c == '\\')
			return 0;
		if (c == '.' && i + 1 < length && ref[i + 1] == '.')
			return 0;
		if (c == '/' && i + 1 < length && ref[i + 1] == '/')
			return 0;
	}

	size_t component_start = 0;
	for (size_t i = 0; i <= length; i++) {
		if (i != length && ref[i] != '/')
			continue;
		size_t component_len = i - component_start;
		if (component_len == 0)
			return 0;
		if (ref[component_start] == '.')
			return 0;
		if (component_len >= 5 && spec_bytes_equal(ref + i - 5, ".lock", 5))
			return 0;
		component_start = i + 1;
	}
	return 1;
}

/* ─── Parse ──────────────────────────────────────────────────────── */

FunDepSpecError fun_dep_spec_parse(String input, FunDepSpec *out)
{
	if (input == NULL || out == NULL)
		return FUN_DEP_SPEC_ERR_NULL_ARGUMENT;

	size_t input_length = spec_string_length(input);
	size_t text_length = input_length;
	char digest[64];
	int has_digest = 0;

	/* Step 1: digest fragment at the first '#'. */
	size_t hash_pos = input_length;
	for (size_t i = 0; i < input_length; i++) {
		if (input[i] == '#') {
			hash_pos = i;
			break;
		}
	}
	if (hash_pos < input_length) {
		size_t fragment_start = hash_pos + 1;
		size_t fragment_length = input_length - fragment_start;
		if (fragment_length < 7 ||
			!spec_bytes_equal(input + fragment_start, "sha256=", 7))
			return FUN_DEP_SPEC_ERR_DIGEST_FORMAT;
		size_t hex_length = fragment_length - 7;
		if (hex_length != 64)
			return FUN_DEP_SPEC_ERR_DIGEST_LENGTH;
		const char *hex = input + fragment_start + 7;
		for (size_t i = 0; i < 64; i++) {
			if (!spec_is_hex_digit(hex[i]))
				return FUN_DEP_SPEC_ERR_DIGEST_CHARACTERS;
			digest[i] = spec_lower_hex(hex[i]);
		}
		has_digest = 1;
		text_length = hash_pos;
	}

	/* Step 2: strict scheme classification. */
	if (text_length == 0)
		return FUN_DEP_SPEC_ERR_MISSING_SCHEME;

	/* Windows drive rule applies before :// detection. */
	if (text_length >= 2 && spec_is_ascii_alpha(input[0]) && input[1] == ':')
		return FUN_DEP_SPEC_ERR_MISSING_SCHEME;

	size_t separator_pos = text_length;
	for (size_t i = 0; i + 2 < text_length; i++) {
		if (input[i] == ':' && input[i + 1] == '/' && input[i + 2] == '/') {
			separator_pos = i;
			break;
		}
	}

	FunDepSpecScheme scheme;
	size_t payload_start;

	if (separator_pos < text_length) {
		if (separator_pos == 0)
			return FUN_DEP_SPEC_ERR_MISSING_SCHEME;
		if (!spec_match_scheme(input, separator_pos, &scheme))
			return FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME;
		payload_start = separator_pos + 3;
	} else {
		if (!spec_is_ascii_alpha(input[0]))
			return FUN_DEP_SPEC_ERR_MISSING_SCHEME;
		size_t token_length = 1;
		while (token_length < text_length &&
			   spec_is_scheme_char(input[token_length]))
			token_length++;
		if (token_length > 1 && token_length < text_length &&
			input[token_length] == ':') {
			FunDepSpecScheme recognized;
			if (spec_match_scheme(input, token_length, &recognized))
				return FUN_DEP_SPEC_ERR_MALFORMED_SCHEME;
			return FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME;
		}
		return FUN_DEP_SPEC_ERR_MISSING_SCHEME;
	}

	/* Step 3: reference split; step 4: source structure validation. */
	const char *ref_start = NULL;
	size_t ref_length = 0;
	int has_ref = 0;
	size_t source_end = text_length;

	if (scheme == FUN_DEP_SPEC_SCHEME_GITHUB ||
		scheme == FUN_DEP_SPEC_SCHEME_GIT_FILE) {
		size_t at_pos = text_length;
		for (size_t i = text_length; i > payload_start; i--) {
			if (input[i - 1] == '@') {
				at_pos = i - 1;
				break;
			}
		}
		if (at_pos < text_length) {
			source_end = at_pos;
			ref_start = input + at_pos + 1;
			ref_length = text_length - (at_pos + 1);
			has_ref = 1;
		}
	} else if (spec_is_url_transport_scheme(scheme)) {
		size_t slash_pos = text_length;
		for (size_t i = payload_start; i < text_length; i++) {
			if (input[i] == '/') {
				slash_pos = i;
				break;
			}
		}
		if (slash_pos == payload_start)
			return FUN_DEP_SPEC_ERR_MALFORMED_SOURCE;
		size_t authority_at = slash_pos;
		for (size_t i = slash_pos; i > payload_start; i--) {
			if (input[i - 1] == '@') {
				authority_at = i - 1;
				break;
			}
		}
		if (authority_at < slash_pos) {
			size_t userinfo_length = authority_at - payload_start;
			size_t host_length = slash_pos - (authority_at + 1);
			if (userinfo_length == 0 || host_length == 0)
				return FUN_DEP_SPEC_ERR_MALFORMED_SOURCE;
		}
		if (slash_pos < text_length) {
			size_t path_at = text_length;
			for (size_t i = text_length; i > slash_pos; i--) {
				if (input[i - 1] == '@') {
					path_at = i - 1;
					break;
				}
			}
			if (path_at < text_length) {
				source_end = path_at;
				ref_start = input + path_at + 1;
				ref_length = text_length - (path_at + 1);
				has_ref = 1;
			}
		}
	}

	if (scheme == FUN_DEP_SPEC_SCHEME_GITHUB) {
		size_t slash_pos = source_end;
		for (size_t i = payload_start; i < source_end; i++) {
			if (input[i] == '/') {
				slash_pos = i;
				break;
			}
		}
		if (slash_pos == source_end)
			return FUN_DEP_SPEC_ERR_MALFORMED_SOURCE;
		size_t owner_length = slash_pos - payload_start;
		size_t repo_length = source_end - (slash_pos + 1);
		if (owner_length == 0 || repo_length == 0)
			return FUN_DEP_SPEC_ERR_MALFORMED_SOURCE;
		for (size_t i = payload_start; i < slash_pos; i++) {
			if (input[i] == '@')
				return FUN_DEP_SPEC_ERR_MALFORMED_SOURCE;
		}
		for (size_t i = slash_pos + 1; i < source_end; i++) {
			if (input[i] == '@' || input[i] == '/')
				return FUN_DEP_SPEC_ERR_MALFORMED_SOURCE;
		}
	} else if (scheme == FUN_DEP_SPEC_SCHEME_GIT_FILE ||
			   scheme == FUN_DEP_SPEC_SCHEME_FILE) {
		if (source_end <= payload_start)
			return FUN_DEP_SPEC_ERR_MALFORMED_SOURCE;
	}

	/* Step 5: reference validation. */
	if (has_ref) {
		if (ref_length == 0)
			return FUN_DEP_SPEC_ERR_EMPTY_REFERENCE;
		if (ref_length > 255)
			return FUN_DEP_SPEC_ERR_OVERLONG_REFERENCE;
		if (!fun_dep_spec_reference_format_valid(ref_start, ref_length))
			return FUN_DEP_SPEC_ERR_INVALID_REFERENCE;
		if (scheme != FUN_DEP_SPEC_SCHEME_GITHUB &&
			spec_ref_is_latest(ref_start, ref_length))
			return FUN_DEP_SPEC_ERR_LATEST_NOT_SUPPORTED;
	}

	/* Step 6: success. */
	FunDepSpec result;
	result.scheme = scheme;
	result.transport = spec_transport_for(scheme);
	result.source = input;
	result.source_length = source_end;
	result.ref = has_ref ? ref_start : NULL;
	result.ref_length = has_ref ? ref_length : 0;
	result.has_ref = has_ref;
	for (size_t i = 0; i < 64; i++)
		result.digest[i] = has_digest ? digest[i] : '\0';
	result.has_digest = has_digest;
	*out = result;
	return FUN_DEP_SPEC_OK;
}

/* ─── Render ─────────────────────────────────────────────────────── */

FunDepSpecError fun_dep_spec_render(const FunDepSpec *spec, char *output,
									size_t output_size, size_t *output_length)
{
	if (spec == NULL || output_length == NULL)
		return FUN_DEP_SPEC_ERR_NULL_ARGUMENT;
	if (output == NULL && output_size > 0)
		return FUN_DEP_SPEC_ERR_NULL_ARGUMENT;

	size_t required = spec->source_length;
	if (spec->has_ref)
		required += 1 + spec->ref_length;
	if (spec->has_digest)
		required += 8 + 64;

	if (output_size < required + 1) {
		*output_length = required;
		return FUN_DEP_SPEC_ERR_BUFFER_TOO_SMALL;
	}

	size_t position = 0;
	for (size_t i = 0; i < spec->source_length; i++)
		output[position++] = spec->source[i];
	if (spec->has_ref) {
		output[position++] = '@';
		for (size_t i = 0; i < spec->ref_length; i++)
			output[position++] = spec->ref[i];
	}
	if (spec->has_digest) {
		output[position++] = '#';
		output[position++] = 's';
		output[position++] = 'h';
		output[position++] = 'a';
		output[position++] = '2';
		output[position++] = '5';
		output[position++] = '6';
		output[position++] = '=';
		for (size_t i = 0; i < 64; i++)
			output[position++] = spec->digest[i];
	}
	output[position] = '\0';
	*output_length = position;
	return FUN_DEP_SPEC_OK;
}

/* ─── Default name ───────────────────────────────────────────────── */

static void spec_default_name_path(const FunDepSpec *spec, size_t *path_start,
								   size_t *path_length)
{
	size_t prefix_length = spec_scheme_prefix_length(spec->scheme);
	const char *source = spec->source;
	size_t length = spec->source_length;

	if (spec->scheme == FUN_DEP_SPEC_SCHEME_GITHUB) {
		size_t start = prefix_length;
		while (start < length && source[start] != '/')
			start++;
		if (start < length)
			start++;
		*path_start = start;
		*path_length = length - start;
	} else if (spec_is_url_transport_scheme(spec->scheme)) {
		size_t start = prefix_length;
		while (start < length && source[start] != '/')
			start++;
		*path_start = start;
		*path_length = length - start;
	} else {
		*path_start = prefix_length;
		*path_length = length - prefix_length;
	}
}

FunDepSpecNameResult fun_dep_spec_default_name(const FunDepSpec *spec,
											   char *output, size_t output_size,
											   size_t *output_length)
{
	if (spec == NULL || output_length == NULL)
		return FUN_DEP_SPEC_NAME_NULL_ARGUMENT;
	if (output == NULL && output_size > 0)
		return FUN_DEP_SPEC_NAME_NULL_ARGUMENT;

	size_t path_start = 0;
	size_t path_length = 0;
	spec_default_name_path(spec, &path_start, &path_length);
	const char *path = spec->source + path_start;

	while (path_length > 0 &&
		   (path[path_length - 1] == '/' || path[path_length - 1] == '\\'))
		path_length--;

	if (path_length == 0) {
		*output_length = 0;
		return FUN_DEP_SPEC_NAME_NONE;
	}

	size_t component_start = path_length;
	while (component_start > 0) {
		char c = path[component_start - 1];
		if (c == '/' || c == '\\')
			break;
		component_start--;
	}
	size_t component_length = path_length - component_start;
	const char *component = path + component_start;

	if ((component_length == 1 && component[0] == '.') ||
		(component_length == 2 && component[0] == '.' && component[1] == '.') ||
		(component_length == 2 && spec_is_ascii_alpha(component[0]) &&
		 component[1] == ':')) {
		*output_length = 0;
		return FUN_DEP_SPEC_NAME_NONE;
	}

	if (component_length >= 4 && component[component_length - 4] == '.' &&
		component[component_length - 3] == 'g' &&
		component[component_length - 2] == 'i' &&
		component[component_length - 1] == 't')
		component_length -= 4;

	if (component_length == 0) {
		*output_length = 0;
		return FUN_DEP_SPEC_NAME_NONE;
	}

	if (output_size < component_length + 1) {
		*output_length = component_length;
		return FUN_DEP_SPEC_NAME_BUFFER_TOO_SMALL;
	}

	for (size_t i = 0; i < component_length; i++)
		output[i] = component[i];
	output[component_length] = '\0';
	*output_length = component_length;
	return FUN_DEP_SPEC_NAME_OK;
}

/* ─── Error messages ─────────────────────────────────────────────── */

const char *fun_dep_spec_error_message(FunDepSpecError error)
{
	switch (error) {
	case FUN_DEP_SPEC_OK:
		return "Dependency specification is valid";
	case FUN_DEP_SPEC_ERR_NULL_ARGUMENT:
		return "Dependency specification argument is null";
	case FUN_DEP_SPEC_ERR_MISSING_SCHEME:
		return "Dependency specification is missing a URL scheme";
	case FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME:
		return "Dependency specification uses an unknown URL scheme";
	case FUN_DEP_SPEC_ERR_MALFORMED_SCHEME:
		return "Dependency specification scheme must be followed by ://";
	case FUN_DEP_SPEC_ERR_MALFORMED_SOURCE:
		return "Dependency specification source payload is malformed";
	case FUN_DEP_SPEC_ERR_EMPTY_REFERENCE:
		return "Dependency specification reference is empty";
	case FUN_DEP_SPEC_ERR_INVALID_REFERENCE:
		return "Dependency specification reference format is invalid";
	case FUN_DEP_SPEC_ERR_OVERLONG_REFERENCE:
		return "Dependency specification reference exceeds 255 bytes";
	case FUN_DEP_SPEC_ERR_LATEST_NOT_SUPPORTED:
		return "Dependency specification latest reference is only supported for github://";
	case FUN_DEP_SPEC_ERR_DIGEST_FORMAT:
		return "Dependency specification digest fragment must begin with sha256=";
	case FUN_DEP_SPEC_ERR_DIGEST_LENGTH:
		return "Dependency specification sha256 digest must be 64 hex characters";
	case FUN_DEP_SPEC_ERR_DIGEST_CHARACTERS:
		return "Dependency specification sha256 digest contains non-hex characters";
	case FUN_DEP_SPEC_ERR_BUFFER_TOO_SMALL:
		return "Dependency specification output buffer is too small";
	}
	return "Unknown dependency specification error";
}
