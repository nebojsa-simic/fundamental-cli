#ifndef LIBRARY_CONFIG_INI_PARSER_H
#define LIBRARY_CONFIG_INI_PARSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fundamental/config/config.h"

/*
 * Incremental INI lexer state: a CONFIG_INI_LINE_MAX carry buffer plus the
 * current input chunk. Bytes are fed in arbitrary pieces; a split '\r\n' stays
 * in the carry buffer until the line completes, so the produced pairs are
 * identical at every byte split.
 */
typedef struct {
	char line[CONFIG_INI_LINE_MAX + 1];
	size_t len;
	size_t line_number; /* 1-based line number of the line being built */
	bool line_started;
	bool discarding;
	bool stopped;
	bool finished;
	bool final_done;
	const unsigned char *chunk;
	size_t chunk_len;
	size_t chunk_pos;
} IniLexer;

typedef enum {
	INI_LEX_NEED_INPUT = 0,
	INI_LEX_RECORD,
	INI_LEX_END,
} IniLexStatus;

/* Reset the lexer for a new input stream. */
void fun_ini_lexer_init(IniLexer *lexer);

/* Make data/len the current input chunk (previous chunk must be drained). */
void fun_ini_lexer_begin_chunk(IniLexer *lexer, const void *data, size_t len);

/* Signal end of input; flushes a final unterminated line on the next call. */
void fun_ini_lexer_finish(IniLexer *lexer);

/*
 * Produce the next line-numbered record (ENTRY or IGNORED) from the fed input.
 * Returns INI_LEX_RECORD with record filled, INI_LEX_NEED_INPUT when the chunk
 * is exhausted before a line completes, or INI_LEX_END when input is finished.
 * Record key/value pointers point into the lexer's line buffer and stay valid
 * until the next call. line is 1-based and covers discarded and final lines.
 */
IniLexStatus ini_lexer_next_record(IniLexer *lexer, FunConfigIniLine *record);

/*
 * Produce the next key/value pair from the fed input. Returns false when the
 * current chunk is exhausted (more input expected) or when the final line has
 * been flushed. Returned pointers point into the lexer's line buffer and stay
 * valid until the next call.
 */
bool ini_lexer_next(IniLexer *lexer, const char **key, const char **value);

/* Whole-buffer parser retained for direct unit tests (last-wins). */
ErrorResult fun_ini_parse(char *content, size_t content_len,
						  HashMap *out_pairs);

/* Hash/equals for char** string keys (defined in config.c). */
uint64_t config_map_hash_string(const void *key);
bool config_map_equals_string(const void *k1, const void *k2);

#endif /* LIBRARY_CONFIG_INI_PARSER_H */
