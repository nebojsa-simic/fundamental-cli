/*
 * INI file parser for the config module.
 *
 * Parses flat key=value INI files in-place (modifies buffer by inserting
 * null terminators). Keys and values stored in the hashmap point directly
 * into the modified buffer.
 *
 * Supported format:
 *   key = value          (whitespace around '=' is trimmed)
 *   key=value            (no spaces)
 *   key = "quoted value" (quotes are stripped)
 *   ; comment            (lines starting with ; are ignored)
 *   # comment            (lines starting with # are ignored)
 *   (blank lines ignored)
 */

#include "iniParser.h"
#include "fundamental/config/config.h"
#include "fundamental/error/error.h"
#include "fundamental/hashmap/hashmap.h"
#include "fundamental/string/string.h"

/* Trim leading and trailing whitespace from a mutable string in-place */
static void ini_trim(char *s)
{
	if (!s || !*s)
		return;

	/* Trim trailing whitespace */
	size_t len = fun_string_length(s);
	while (len > 0 &&
		   (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r')) {
		s[--len] = '\0';
	}

	/* Trim leading whitespace by shifting left */
	size_t start = 0;
	while (s[start] == ' ' || s[start] == '\t')
		start++;
	if (start > 0) {
		size_t i = 0;
		while (s[start + i]) {
			s[i] = s[start + i];
			i++;
		}
		s[i] = '\0';
	}
}

/* Strip surrounding double quotes from a value string */
static void ini_strip_quotes(char *s)
{
	if (!s || !*s)
		return;
	size_t len = fun_string_length(s);
	if (len >= 2 && s[0] == '"' && s[len - 1] == '"') {
		/* Shift content left by 1, remove trailing quote */
		for (size_t i = 0; i < len - 2; i++) {
			s[i] = s[i + 1];
		}
		s[len - 2] = '\0';
	}
}

/*
 * Parse one NUL-terminated line in place. Returns true when it yields a
 * non-empty, within-bounds key/value pair; comments, blank lines, malformed
 * lines, empty keys and overlong keys/values are ignored as a whole line.
 */
static bool ini_parse_line(char *line, const char **out_key,
						   const char **out_value)
{
	char *p = line;
	while (*p == ' ' || *p == '\t')
		p++;

	if (*p == '\0' || *p == ';' || *p == '#')
		return false;

	char *eq = p;
	while (*eq && *eq != '=')
		eq++;
	if (*eq != '=')
		return false;

	*eq = '\0';
	char *key = p;
	char *value = eq + 1;

	ini_trim(key);
	ini_trim(value);
	ini_strip_quotes(value);

	if (!*key)
		return false;
	if (fun_string_length(key) > (size_t)CONFIG_INI_KEY_MAX ||
		fun_string_length(value) > (size_t)CONFIG_INI_VALUE_MAX)
		return false;

	*out_key = key;
	*out_value = value;
	return true;
}

/*
 * Parse INI content in-place, storing key→value pairs in out_pairs.
 *
 * Modifies 'content' by inserting null terminators.
 * out_pairs must be a valid HashMap (string keys, string values).
 * Malformed lines are silently skipped; only out-of-memory is a hard error.
 */
ErrorResult fun_ini_parse(char *content, size_t content_len, HashMap *out_pairs)
{
	if (!content || !out_pairs)
		return ERROR_RESULT_NULL_POINTER;

	/* Null-terminate the buffer */
	if (content_len > 0)
		content[content_len] = '\0';

	char *pos = content;
	char *end = content + content_len;

	while (pos < end && *pos) {
		/* Find end of line */
		char *line_start = pos;
		char *newline = pos;
		while (newline < end && *newline && *newline != '\n')
			newline++;

		/* Null-terminate the line at newline (or end of buffer) */
		char *line_end = newline;
		bool has_newline = (newline < end && *newline == '\n');
		/* Remove trailing \r for Windows line endings */
		if (line_end > line_start && *(line_end - 1) == '\r')
			line_end--;
		*line_end = '\0';

		/*
		 * Advance past the newline for next iteration. The newline may
		 * already have been overwritten above (LF-only files), so use the
		 * flag captured before null-termination.
		 */
		pos = has_newline ? newline + 1 : newline;

		const char *key = NULL;
		const char *value = NULL;
		if (!ini_parse_line(line_start, &key, &value))
			continue;

		/* Store key→value in the map (pointers into modified buffer) */
		char *k = (char *)key;
		char *v = (char *)value;
		ErrorResult put_err = fun_hashmap_put(out_pairs, &k, &v);
		if (fun_error_is_error(put_err)) {
			/* Only critical failure: out of memory */
			return put_err;
		}
	}

	return ERROR_RESULT_NO_ERROR;
}

/* ------------------------------------------------------------------
 * Incremental lexer (read path)
 *
 * Leading spaces/tabs are skipped before the carry buffer, matching the
 * line trimming that ini_parse_line() performs later. Remaining bytes are
 * accumulated in a CONFIG_INI_LINE_MAX carry buffer until a line ends, so a
 * '\r\n' sequence split across chunks is still one line ending. A line longer
 * than the carry buffer is discarded and the lexer resynchronises at the next
 * '\n'. A NUL byte ends parsing just like end of input.
 * ------------------------------------------------------------------ */

void fun_ini_lexer_init(IniLexer *lexer)
{
	if (!lexer)
		return;
	lexer->line[0] = '\0';
	lexer->len = 0;
	lexer->discarding = false;
	lexer->stopped = false;
	lexer->finished = false;
	lexer->final_done = false;
	lexer->chunk = NULL;
	lexer->chunk_len = 0;
	lexer->chunk_pos = 0;
}

void fun_ini_lexer_begin_chunk(IniLexer *lexer, const void *data, size_t len)
{
	if (!lexer)
		return;
	if (lexer->stopped || lexer->finished || lexer->final_done) {
		lexer->chunk = NULL;
		lexer->chunk_len = 0;
		lexer->chunk_pos = 0;
		return;
	}
	lexer->chunk = (const unsigned char *)data;
	lexer->chunk_len = data ? len : 0;
	lexer->chunk_pos = 0;
}

void fun_ini_lexer_finish(IniLexer *lexer)
{
	if (!lexer)
		return;
	if (!lexer->stopped)
		lexer->finished = true;
	lexer->chunk = NULL;
	lexer->chunk_len = 0;
	lexer->chunk_pos = 0;
}

bool ini_lexer_next(IniLexer *lexer, const char **key, const char **value)
{
	if (!lexer || !key || !value)
		return false;

	for (;;) {
		while (lexer->chunk_pos < lexer->chunk_len && !lexer->stopped) {
			unsigned char c = lexer->chunk[lexer->chunk_pos++];

			if (c == '\0') {
				lexer->stopped = true;
				lexer->chunk_pos = lexer->chunk_len;
				break;
			}

			if (c == '\n') {
				if (lexer->discarding) {
					lexer->discarding = false;
					lexer->len = 0;
					continue;
				}
				lexer->line[lexer->len] = '\0';
				lexer->len = 0;
				if (ini_parse_line(lexer->line, key, value))
					return true;
				continue;
			}

			if (lexer->discarding)
				continue;
			/* Leading blanks never count against the carry buffer. */
			if (lexer->len == 0 && (c == ' ' || c == '\t'))
				continue;
			if (lexer->len < CONFIG_INI_LINE_MAX) {
				lexer->line[lexer->len++] = (char)c;
			} else {
				lexer->discarding = true;
				lexer->len = 0;
			}
		}

		if (!lexer->stopped && !lexer->finished)
			return false;

		if (lexer->final_done)
			return false;
		lexer->final_done = true;

		if (lexer->discarding) {
			lexer->discarding = false;
			lexer->len = 0;
			return false;
		}
		if (lexer->len == 0)
			return false;

		lexer->line[lexer->len] = '\0';
		lexer->len = 0;
		return ini_parse_line(lexer->line, key, value);
	}
}

/* ------------------------------------------------------------------
 * Single-key persistence (write path)
 *
 * Scans pristine file text with the same line rules as fun_ini_parse(),
 * replaces the value token of the last matching line in place, or appends a
 * new line. No libc: overlapping copies go through fun_memory_copy().
 * ------------------------------------------------------------------ */

static bool set_is_blank(char c)
{
	/* Keep in sync with ini_trim() above and cfg_is_blank() in config.c */
	return c == ' ' || c == '\t';
}

/* Does the raw value token read back as the requested value? Mirrors
 * ini_trim() + ini_strip_quotes(): surrounding spaces/tabs are already
 * excluded from the token, one surrounding quote pair is stripped. */
static bool set_value_reads_as(const char *raw, size_t raw_len,
							   const char *value, size_t value_len)
{
	if (raw_len >= 2 && raw[0] == '"' && raw[raw_len - 1] == '"') {
		raw++;
		raw_len -= 2;
	}
	if (raw_len != value_len)
		return false;
	for (size_t i = 0; i < raw_len; i++) {
		if (raw[i] != value[i])
			return false;
	}
	return true;
}

/* A value that is fully wrapped in quotes needs one extra pair to survive
 * the parser's quote stripping. */
static bool set_needs_quote_wrap(const char *value, size_t value_len)
{
	return value_len >= 2 && value[0] == '"' && value[value_len - 1] == '"';
}

static size_t set_encoded_len(const char *value, size_t value_len)
{
	return set_needs_quote_wrap(value, value_len) ? value_len + 2 : value_len;
}

static void set_write_encoded(char *dst, const char *value, size_t value_len)
{
	if (set_needs_quote_wrap(value, value_len))
		*dst++ = '"';
	for (size_t i = 0; i < value_len; i++)
		dst[i] = value[i];
	if (set_needs_quote_wrap(value, value_len))
		dst[value_len] = '"';
}

ErrorResult fun_ini_set_line(char *content, size_t content_len, size_t capacity,
							 const char *key, const char *value,
							 size_t *out_len, bool *out_changed,
							 bool *out_updated)
{
	if (!content || !key || !value || !out_len || !out_changed || !out_updated)
		return ERROR_RESULT_NULL_POINTER;

	/* Internal contract: content_len must fit the caller's capacity */
	if (content_len > capacity)
		return ERROR_RESULT_BUFFER_TOO_SMALL;

	/* The reader ignores empty keys, so a write must never target them */
	if (*key == '\0')
		return ERROR_RESULT_CONFIG_PARSE_ERROR;

	size_t key_len = fun_string_length(key);
	size_t value_len = fun_string_length(value);
	size_t encoded_len = set_encoded_len(value, value_len);

	/* The reader stops at the first NUL byte (fun_ini_parse), so everything
	 * after it is dead text. Work on the visible prefix and carry the dead
	 * bytes along untouched, so no byte outside the value token is lost. */
	size_t eff_len = content_len;
	for (size_t i = 0; i < content_len; i++) {
		if (content[i] == '\0') {
			eff_len = i;
			break;
		}
	}
	size_t dead_len = content_len - eff_len;

	/* Locate the last matching line's value span (reader semantics) */
	bool matched = false;
	size_t match_start = 0;
	size_t match_len = 0;

	size_t pos = 0;
	while (pos < eff_len) {
		size_t line_start = pos;
		size_t line_end = pos;
		while (line_end < eff_len && content[line_end] != '\n')
			line_end++;

		size_t content_end = line_end;
		/* ini_trim() strips trailing '\r' as well, so match that */
		while (content_end > line_start && content[content_end - 1] == '\r')
			content_end--;

		size_t p = line_start;
		while (p < content_end && set_is_blank(content[p]))
			p++;

		/* Blank lines, comment lines and lines without '=' are ignored */
		if (p < content_end && content[p] != ';' && content[p] != '#') {
			size_t eq = p;
			while (eq < content_end && content[eq] != '=')
				eq++;

			if (eq < content_end) {
				size_t key_end = eq;
				while (key_end > p && (set_is_blank(content[key_end - 1]) ||
									   content[key_end - 1] == '\r'))
					key_end--;
				size_t line_key_len = key_end - p;

				if (line_key_len == key_len) {
					bool same = true;
					for (size_t i = 0; i < key_len; i++) {
						if (content[p + i] != key[i]) {
							same = false;
							break;
						}
					}
					if (same) {
						size_t v_start = eq + 1;
						while (v_start < content_end &&
							   set_is_blank(content[v_start]))
							v_start++;
						size_t v_end = content_end;
						while (v_end > v_start &&
							   (set_is_blank(content[v_end - 1]) ||
								content[v_end - 1] == '\r'))
							v_end--;
						matched = true;
						match_start = v_start;
						match_len = v_end - v_start;
					}
				}
			}
		}

		pos = (line_end < eff_len) ? line_end + 1 : line_end;
	}

	if (matched) {
		*out_updated = true;

		if (set_value_reads_as(content + match_start, match_len, value,
							   value_len)) {
			*out_changed = false;
			*out_len = content_len;
			return ERROR_RESULT_NO_ERROR;
		}

		size_t new_len = eff_len - match_len + encoded_len + dead_len;
		if (new_len > capacity)
			return ERROR_RESULT_BUFFER_TOO_SMALL;

		size_t tail = eff_len - (match_start + match_len);
		fun_memory_copy(content + match_start + match_len,
						content + match_start + encoded_len, tail + dead_len);
		set_write_encoded(content + match_start, value, value_len);
		content[new_len] = '\0';

		*out_changed = true;
		*out_len = new_len;
		return ERROR_RESULT_NO_ERROR;
	}

	/* Append a new line using the file's dominant line ending */
	const char *eol = "\n";
	size_t eol_len = 1;
	{
		size_t crlf = 0;
		size_t lf = 0;
		for (size_t i = 0; i < eff_len; i++) {
			if (content[i] != '\n')
				continue;
			if (i > 0 && content[i - 1] == '\r')
				crlf++;
			else
				lf++;
		}
		if (crlf > 0 && crlf >= lf) {
			eol = "\r\n";
			eol_len = 2;
		}
	}

	size_t prefix_len = 0;
	if (eff_len > 0 && content[eff_len - 1] != '\n')
		prefix_len = eol_len;

	/* key + " = " + encoded value + eol (+ optional terminating eol) */
	size_t add_len = prefix_len + key_len + 3 + encoded_len + eol_len;
	size_t new_len = eff_len + add_len + dead_len;
	if (new_len > capacity)
		return ERROR_RESULT_BUFFER_TOO_SMALL;

	/* Shift the dead suffix right before writing the new line */
	if (dead_len > 0)
		fun_memory_copy(content + eff_len, content + eff_len + add_len,
						dead_len);

	char *dst = content + eff_len;
	if (prefix_len > 0) {
		for (size_t i = 0; i < eol_len; i++)
			*dst++ = eol[i];
	}
	for (size_t i = 0; i < key_len; i++)
		*dst++ = key[i];
	*dst++ = ' ';
	*dst++ = '=';
	*dst++ = ' ';
	set_write_encoded(dst, value, value_len);
	dst += encoded_len;
	for (size_t i = 0; i < eol_len; i++)
		*dst++ = eol[i];
	content[new_len] = '\0';

	*out_changed = true;
	*out_updated = false;
	*out_len = new_len;
	return ERROR_RESULT_NO_ERROR;
}
