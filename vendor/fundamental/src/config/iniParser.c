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
