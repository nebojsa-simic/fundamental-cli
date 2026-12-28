/*
 * Streaming, atomic INI writer.
 *
 * Single owner of request validation, value quoting/encoding, raw line
 * matching, the two-pass scan/transform, temp/replace orchestration and
 * platform-error mapping. No whole-file buffer is ever created: the reader
 * fetches fixed 4 KiB chunks through ops->read_source and matched lines are
 * inspected with bounded-state forward/backward reads.
 */

#include "iniWriter.h"

#include "fundamental/string/string.h"

#define INI_WRITER_CHUNK_SIZE 4096u

typedef struct {
	const FunIniWriterOps *ops;
	FileHandle *source;
	void *context;
	unsigned char *buffer;
	uint64_t base;
	size_t len;
	bool valid;
	ErrorResult error; /* raw platform/file error from read_source */
} IniReader;

typedef enum {
	INI_READ_BYTE = 0,
	INI_READ_EOF,
	INI_READ_ERROR,
} IniReadStatus;

typedef struct {
	bool matched;
	bool equal;
	uint64_t value_start;
	uint64_t value_end;
} IniLineInfo;

typedef struct {
	bool matched_any;
	bool all_equal;
	uint64_t crlf_count;
	uint64_t lf_count;
	uint64_t visible_end;
	bool ends_with_newline;
} IniScanResult;

typedef struct {
	const FunIniWriterOps *ops;
	FunIniTemp *temp;
	void *context;
	IniReader *reader;
	unsigned char output[INI_WRITER_CHUNK_SIZE];
	size_t output_len;
	ErrorResult error; /* raw platform/file error */
} IniEmitter;

/* ------------------------------------------------------------------
 * Request validation and error mapping
 * ------------------------------------------------------------------ */

static bool ini_is_blank(char c)
{
	return c == ' ' || c == '\t';
}

ErrorResult fun_ini_writer_validate_key(const char *key)
{
	if (!key)
		return ERROR_RESULT_NULL_POINTER;

	size_t key_len = fun_string_length(key);
	if (key_len == 0 || ini_is_blank(key[0]) || ini_is_blank(key[key_len - 1]))
		return ERROR_RESULT_CONFIG_PARSE_ERROR;
	if (key[0] == ';' || key[0] == '#')
		return ERROR_RESULT_CONFIG_PARSE_ERROR;
	for (size_t i = 0; i < key_len; i++) {
		char c = key[i];
		if (c == '=' || c == '\r' || c == '\n')
			return ERROR_RESULT_CONFIG_PARSE_ERROR;
	}
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_ini_writer_validate_request(const char *key, const char *value)
{
	if (!key || !value)
		return ERROR_RESULT_NULL_POINTER;

	ErrorResult key_error = fun_ini_writer_validate_key(key);
	if (fun_error_is_error(key_error))
		return key_error;

	size_t value_len = fun_string_length(value);
	if (value_len > 0 &&
		(ini_is_blank(value[0]) || ini_is_blank(value[value_len - 1])))
		return ERROR_RESULT_CONFIG_PARSE_ERROR;
	for (size_t i = 0; i < value_len; i++) {
		if (value[i] == '\r' || value[i] == '\n')
			return ERROR_RESULT_CONFIG_PARSE_ERROR;
	}

	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_ini_writer_map_error(ErrorResult error)
{
	if (fun_error_is_ok(error))
		return error;

	switch (error.code) {
	case ERROR_CODE_CONFIG_INI_NOT_FOUND:
	case ERROR_CODE_CONFIG_PARSE_ERROR:
	case ERROR_CODE_NULL_POINTER:
	case ERROR_CODE_MEMORY_ALLOCATION_FAILED:
	case ERROR_CODE_MEMORY_OPERATION_FAILED:
		return error;
	case ERROR_CODE_FILE_NOT_FOUND:
	case ERROR_CODE_PATH_INVALID:
		return ERROR_RESULT_CONFIG_INI_NOT_FOUND;
	default:
		return ERROR_RESULT_CONFIG_INI_WRITE_FAILED;
	}
}

/* ------------------------------------------------------------------
 * Chunked positioned reader
 * ------------------------------------------------------------------ */

static void ini_reader_reset(IniReader *reader)
{
	reader->base = 0;
	reader->len = 0;
	reader->valid = false;
	reader->error = ERROR_RESULT_NO_ERROR;
}

static bool ini_reader_load(IniReader *reader, uint64_t offset)
{
	size_t got = 0;
	ErrorResult err =
		reader->ops->read_source(reader->source, offset, reader->buffer,
								 INI_WRITER_CHUNK_SIZE, &got, reader->context);
	if (fun_error_is_error(err)) {
		reader->error = err;
		return false;
	}
	if (got > INI_WRITER_CHUNK_SIZE)
		got = INI_WRITER_CHUNK_SIZE;
	reader->base = offset;
	reader->len = got;
	reader->valid = true;
	return true;
}

/* Returns 1 when byte at offset is available in the cache, 0 at EOF, -1 on
 * read failure. */
static int ini_reader_ensure(IniReader *reader, uint64_t offset)
{
	if (reader->valid && offset >= reader->base &&
		offset - reader->base < reader->len)
		return 1;
	if (!ini_reader_load(reader, offset))
		return -1;
	if (reader->valid && offset >= reader->base &&
		offset - reader->base < reader->len)
		return 1;
	return 0;
}

static IniReadStatus ini_reader_byte(IniReader *reader, uint64_t offset,
									 unsigned char *out)
{
	int covered = ini_reader_ensure(reader, offset);
	if (covered < 0)
		return INI_READ_ERROR;
	if (covered == 0)
		return INI_READ_EOF;
	*out = reader->buffer[offset - reader->base];
	return INI_READ_BYTE;
}

/* Backward-window read: load a 4 KiB window ending at idx so a trailing
 * whitespace scan does not re-read one byte at a time. */
static bool ini_reader_byte_back(IniReader *reader, uint64_t idx,
								 unsigned char *out)
{
	if (reader->valid && idx >= reader->base &&
		idx - reader->base < reader->len) {
		*out = reader->buffer[idx - reader->base];
		return true;
	}
	uint64_t load_offset = idx >= INI_WRITER_CHUNK_SIZE - 1 ?
							   idx - (INI_WRITER_CHUNK_SIZE - 1) :
							   0;
	if (!ini_reader_load(reader, load_offset))
		return false;
	if (!reader->valid || idx < reader->base ||
		idx - reader->base >= reader->len) {
		if (fun_error_is_ok(reader->error))
			reader->error = ERROR_RESULT_FILE_IO_FAILED;
		return false;
	}
	*out = reader->buffer[idx - reader->base];
	return true;
}

static bool ini_reader_get(IniReader *reader, uint64_t offset,
						   unsigned char *out)
{
	IniReadStatus status = ini_reader_byte(reader, offset, out);
	if (status == INI_READ_BYTE)
		return true;
	if (status == INI_READ_ERROR)
		return false;
	if (fun_error_is_ok(reader->error))
		reader->error = ERROR_RESULT_FILE_IO_FAILED;
	return false;
}

/* ------------------------------------------------------------------
 * Raw line matching and value-token equality
 * ------------------------------------------------------------------ */

static bool ini_token_reads_as(IniReader *reader, uint64_t start, uint64_t end,
							   const char *value, size_t value_len,
							   bool *out_reads)
{
	uint64_t token_len = end - start;
	uint64_t compare_start = start;
	uint64_t compare_len = token_len;

	/* Mirror the reader's ini_trim() + ini_strip_quotes(): one surrounding
	 * quote pair is removed when the raw token has at least two bytes. */
	if (token_len >= 2) {
		unsigned char first = 0;
		unsigned char last = 0;
		if (!ini_reader_get(reader, start, &first) ||
			!ini_reader_get(reader, end - 1, &last))
			return false;
		if (first == '"' && last == '"') {
			compare_start = start + 1;
			compare_len = token_len - 2;
		}
	}

	if (compare_len != (uint64_t)value_len) {
		*out_reads = false;
		return true;
	}

	for (uint64_t i = 0; i < compare_len; i++) {
		unsigned char c = 0;
		if (!ini_reader_get(reader, compare_start + i, &c))
			return false;
		if (c != (unsigned char)value[i]) {
			*out_reads = false;
			return true;
		}
	}
	*out_reads = true;
	return true;
}

/*
 * Analyze one raw line [line_start, line_end), where line_end is the offset of
 * '\n' (not included) or the visible end. Matching uses raw line rules without
 * CONFIG_INI_KEY_MAX / CONFIG_INI_VALUE_MAX / CONFIG_INI_LINE_MAX limits.
 */
static bool ini_analyze_line(IniReader *reader, uint64_t line_start,
							 uint64_t line_end, const char *key, size_t key_len,
							 const char *value, size_t value_len,
							 IniLineInfo *out)
{
	*out = (IniLineInfo){ 0 };

	/* Match ini_trim(): trailing '\r' bytes are not part of the content. */
	uint64_t content_end = line_end;
	while (content_end > line_start) {
		unsigned char c = 0;
		if (!ini_reader_get(reader, content_end - 1, &c))
			return false;
		if (c != '\r')
			break;
		content_end--;
	}

	uint64_t p = line_start;
	while (p < content_end) {
		unsigned char c = 0;
		if (!ini_reader_get(reader, p, &c))
			return false;
		if (!ini_is_blank((char)c))
			break;
		p++;
	}
	if (p >= content_end)
		return true;

	unsigned char first = 0;
	if (!ini_reader_get(reader, p, &first))
		return false;
	if (first == ';' || first == '#')
		return true;

	bool key_possible = true;
	size_t key_matched = 0;
	size_t pending_trim = 0;
	bool pending_ok = true;
	bool found_eq = false;
	uint64_t eq = p;

	for (uint64_t pos = p; pos < content_end; pos++) {
		unsigned char c = 0;
		if (!ini_reader_get(reader, pos, &c))
			return false;
		if (c == '=') {
			found_eq = true;
			eq = pos;
			break;
		}
		if (!key_possible)
			continue;
		if (ini_is_blank((char)c) || c == '\r') {
			if (pending_ok) {
				if (pending_trim > key_len - key_matched) {
					pending_ok = false;
				} else {
					size_t at = key_matched + pending_trim;
					if (at >= key_len || (c != ' ' && c != '\t') ||
						c != (unsigned char)key[at])
						pending_ok = false;
				}
			}
			pending_trim++;
			continue;
		}
		if (pending_trim > 0) {
			if (!pending_ok || pending_trim > key_len - key_matched) {
				key_possible = false;
				pending_trim = 0;
				continue;
			}
			key_matched += pending_trim;
			pending_trim = 0;
			pending_ok = true;
		}
		if (key_matched >= key_len || c != (unsigned char)key[key_matched]) {
			key_possible = false;
			continue;
		}
		key_matched++;
	}
	if (!found_eq)
		return true;

	if (!key_possible || key_matched != key_len)
		return true;

	uint64_t value_start = eq + 1;
	while (value_start < content_end) {
		unsigned char c = 0;
		if (!ini_reader_get(reader, value_start, &c))
			return false;
		if (!ini_is_blank((char)c))
			break;
		value_start++;
	}

	uint64_t value_end = content_end;
	while (value_end > value_start) {
		unsigned char c = 0;
		if (!ini_reader_byte_back(reader, value_end - 1, &c))
			return false;
		if (!ini_is_blank((char)c) && c != '\r')
			break;
		value_end--;
	}

	bool reads_as = false;
	if (value && !ini_token_reads_as(reader, value_start, value_end, value,
									 value_len, &reads_as))
		return false;

	out->matched = true;
	out->equal = reads_as;
	out->value_start = value_start;
	out->value_end = value_end;
	return true;
}

/* ------------------------------------------------------------------
 * Scan pass
 * ------------------------------------------------------------------ */

static bool ini_scan_source(IniReader *reader, const char *key, size_t key_len,
							const char *value, size_t value_len,
							IniScanResult *scan)
{
	*scan = (IniScanResult){ 0 };
	scan->all_equal = true;

	uint64_t pos = 0;
	bool done = false;
	while (!done) {
		unsigned char c = 0;
		IniReadStatus status = ini_reader_byte(reader, pos, &c);
		if (status == INI_READ_ERROR)
			return false;
		if (status == INI_READ_EOF) {
			scan->visible_end = pos;
			break;
		}

		uint64_t line_start = pos;
		uint64_t line_end = pos;
		bool newline = false;
		for (;;) {
			status = ini_reader_byte(reader, line_end, &c);
			if (status == INI_READ_ERROR)
				return false;
			if (status == INI_READ_EOF) {
				scan->visible_end = line_end;
				break;
			}
			if (c == '\0') {
				scan->visible_end = line_end;
				break;
			}
			if (c == '\n') {
				newline = true;
				break;
			}
			line_end++;
		}

		IniLineInfo info;
		if (!ini_analyze_line(reader, line_start, line_end, key, key_len, value,
							  value_len, &info))
			return false;
		if (info.matched) {
			scan->matched_any = true;
			if (!info.equal)
				scan->all_equal = false;
		}

		if (newline) {
			if (line_end > line_start) {
				unsigned char prev = 0;
				if (!ini_reader_get(reader, line_end - 1, &prev))
					return false;
				if (prev == '\r')
					scan->crlf_count++;
				else
					scan->lf_count++;
			} else {
				scan->lf_count++;
			}
			pos = line_end + 1;
		} else {
			done = true;
		}
	}

	if (scan->visible_end > 0) {
		unsigned char last = 0;
		if (!ini_reader_get(reader, scan->visible_end - 1, &last))
			return false;
		scan->ends_with_newline = last == '\n';
	}
	return true;
}

/* ------------------------------------------------------------------
 * Transform emitter
 * ------------------------------------------------------------------ */

static bool ini_emitter_flush(IniEmitter *emitter)
{
	if (emitter->output_len == 0)
		return true;
	ErrorResult err = emitter->ops->write_temp(
		emitter->temp, emitter->output, emitter->output_len, emitter->context);
	if (fun_error_is_error(err)) {
		emitter->error = err;
		return false;
	}
	emitter->output_len = 0;
	return true;
}

static bool ini_emitter_put(IniEmitter *emitter, const void *data, size_t len)
{
	const unsigned char *bytes = (const unsigned char *)data;
	while (len > 0) {
		size_t room = INI_WRITER_CHUNK_SIZE - emitter->output_len;
		size_t take = len < room ? len : room;
		for (size_t i = 0; i < take; i++)
			emitter->output[emitter->output_len + i] = bytes[i];
		emitter->output_len += take;
		bytes += take;
		len -= take;
		if (emitter->output_len == INI_WRITER_CHUNK_SIZE &&
			!ini_emitter_flush(emitter))
			return false;
	}
	return true;
}

static bool ini_emitter_range(IniEmitter *emitter, uint64_t start, uint64_t end)
{
	IniReader *reader = emitter->reader;
	while (start < end) {
		int covered = ini_reader_ensure(reader, start);
		if (covered < 0) {
			emitter->error = reader->error;
			return false;
		}
		if (covered == 0) {
			emitter->error = ERROR_RESULT_FILE_IO_FAILED;
			if (fun_error_is_error(reader->error))
				emitter->error = reader->error;
			return false;
		}
		uint64_t available = (reader->base + reader->len) - start;
		uint64_t remaining = end - start;
		uint64_t take = remaining < available ? remaining : available;
		if (!ini_emitter_put(emitter, reader->buffer + (start - reader->base),
							 (size_t)take))
			return false;
		start += take;
	}
	return true;
}

static bool ini_emitter_to_eof(IniEmitter *emitter, uint64_t start)
{
	IniReader *reader = emitter->reader;
	for (;;) {
		int covered = ini_reader_ensure(reader, start);
		if (covered < 0) {
			emitter->error = reader->error;
			return false;
		}
		if (covered == 0)
			return true;
		uint64_t available = (reader->base + reader->len) - start;
		if (!ini_emitter_put(emitter, reader->buffer + (start - reader->base),
							 (size_t)available))
			return false;
		start += available;
	}
}

static bool ini_emitter_encoded_value(IniEmitter *emitter, const char *value,
									  size_t value_len)
{
	bool quote_wrap = value_len >= 2 && value[0] == '"' &&
					  value[value_len - 1] == '"';
	if (quote_wrap) {
		char quote = '"';
		if (!ini_emitter_put(emitter, &quote, 1))
			return false;
	}
	if (!ini_emitter_put(emitter, value, value_len))
		return false;
	if (quote_wrap) {
		char quote = '"';
		if (!ini_emitter_put(emitter, &quote, 1))
			return false;
	}
	return true;
}

/* ------------------------------------------------------------------
 * Transform pass
 * ------------------------------------------------------------------ */

static bool ini_transform_source(IniReader *reader, const IniScanResult *scan,
								 const char *key, size_t key_len,
								 const char *value, size_t value_len,
								 IniEmitter *emitter)
{
	bool delete_mode = value == NULL;
	uint64_t visible_end = scan->visible_end;
	const char *eol =
		(scan->crlf_count > 0 && scan->crlf_count >= scan->lf_count) ? "\r\n" :
																	   "\n";
	size_t eol_len = eol[1] != '\0' ? 2 : 1;

	if (!scan->matched_any) {
		if (!ini_emitter_range(emitter, 0, visible_end))
			return false;
		if (visible_end > 0 && !scan->ends_with_newline) {
			if (!ini_emitter_put(emitter, eol, eol_len))
				return false;
		}
		if (!ini_emitter_put(emitter, key, key_len))
			return false;
		if (!ini_emitter_put(emitter, " = ", 3))
			return false;
		if (!ini_emitter_encoded_value(emitter, value, value_len))
			return false;
		if (!ini_emitter_put(emitter, eol, eol_len))
			return false;
		if (!ini_emitter_to_eof(emitter, visible_end))
			return false;
		return ini_emitter_flush(emitter);
	}

	uint64_t pos = 0;
	while (pos < visible_end) {
		uint64_t line_end = pos;
		bool newline = false;
		while (line_end < visible_end) {
			unsigned char c = 0;
			IniReadStatus status = ini_reader_byte(reader, line_end, &c);
			if (status == INI_READ_ERROR) {
				emitter->error = reader->error;
				return false;
			}
			if (status == INI_READ_EOF) {
				emitter->error = ERROR_RESULT_FILE_IO_FAILED;
				return false;
			}
			if (c == '\n') {
				newline = true;
				break;
			}
			line_end++;
		}

		uint64_t next = newline ? line_end + 1 : visible_end;
		IniLineInfo info;
		if (!ini_analyze_line(reader, pos, line_end, key, key_len, value,
							  value_len, &info)) {
			emitter->error = reader->error;
			return false;
		}

		if (delete_mode) {
			/* Omit matched line ranges entirely (including their EOL);
			 * unmatched lines are copied byte-identical. */
			if (!info.matched && !ini_emitter_range(emitter, pos, next))
				return false;
		} else if (info.matched && !info.equal) {
			if (!ini_emitter_range(emitter, pos, info.value_start))
				return false;
			if (!ini_emitter_encoded_value(emitter, value, value_len))
				return false;
			if (!ini_emitter_range(emitter, info.value_end, next))
				return false;
		} else {
			if (!ini_emitter_range(emitter, pos, next))
				return false;
		}
		pos = next;
	}

	if (!ini_emitter_to_eof(emitter, visible_end))
		return false;
	return ini_emitter_flush(emitter);
}

/* ------------------------------------------------------------------
 * Ops validation and orchestration
 * ------------------------------------------------------------------ */

static bool ini_ops_complete(const FunIniWriterOps *ops)
{
	return ops && ops->source_info && ops->read_source && ops->create_temp &&
		   ops->write_temp && ops->flush_temp && ops->apply_metadata &&
		   ops->close_temp && ops->validate_target && ops->replace_target &&
		   ops->sync_directory && ops->remove_temp && ops->allocate &&
		   ops->deallocate;
}

static void ini_cleanup_temp(const FunIniWriterOps *ops, FunIniTemp *temp,
							 void *context)
{
	if (temp->open) {
		(void)ops->close_temp(temp, context);
		temp->open = false;
	}
	if (temp->created) {
		ops->remove_temp(temp, context);
		temp->created = false;
	}
}

boolResult fun_config_set_ini_with_ops(Config *config, String key, String value,
									   const FunIniWriterOps *ops)
{
	boolResult result;
	result.value = false;
	result.error = ERROR_RESULT_NO_ERROR;

	if (!config || !key || !value || !ini_ops_complete(ops)) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	ErrorResult request_error = fun_ini_writer_validate_request(key, value);
	if (fun_error_is_error(request_error)) {
		result.error = request_error;
		return result;
	}

	/* Never guess a path: a Config loaded without one has no file to write */
	if (!config->ini_path_valid) {
		result.error = ERROR_RESULT_CONFIG_INI_NOT_FOUND;
		return result;
	}

	void *context = ops->context;
	MemoryResult memory_result = ops->allocate(INI_WRITER_CHUNK_SIZE, context);
	if (fun_error_is_error(memory_result.error)) {
		result.error = memory_result.error;
		return result;
	}
	unsigned char *chunk = (unsigned char *)memory_result.value;
	if (!chunk) {
		result.error = ERROR_RESULT_MEMORY_ALLOCATION_FAILED;
		return result;
	}

	FileHandle source = { 0 };
	ErrorResult open_error =
		fun_async_await_result(fun_file_open(&source, config->ini_path_buf,
											 FUN_FILE_READ, FILE_MODE_AUTO),
							   -1);
	if (fun_error_is_error(open_error)) {
		result.error = fun_ini_writer_map_error(open_error);
		ops->deallocate(chunk, context);
		return result;
	}

	ErrorResult failure = ERROR_RESULT_NO_ERROR;
	FunIniSourceInfo source_info = { 0 };
	ErrorResult info_error = ops->source_info(&source, context, &source_info);
	if (fun_error_is_error(info_error)) {
		failure = fun_ini_writer_map_error(info_error);
		goto done;
	}

	IniReader reader = {
		.ops = ops,
		.source = &source,
		.context = context,
		.buffer = chunk,
		.base = 0,
		.len = 0,
		.valid = false,
		.error = ERROR_RESULT_NO_ERROR,
	};
	ini_reader_reset(&reader);

	size_t key_len = (size_t)fun_string_length(key);
	size_t value_len = (size_t)fun_string_length(value);

	IniScanResult scan;
	if (!ini_scan_source(&reader, key, key_len, value, value_len, &scan)) {
		ErrorResult scan_error = reader.error;
		if (fun_error_is_ok(scan_error))
			scan_error = ERROR_RESULT_FILE_IO_FAILED;
		failure = fun_ini_writer_map_error(scan_error);
		goto done;
	}

	if (scan.matched_any && scan.all_equal) {
		result.value = true;
		goto done;
	}

	FunIniTemp temp = { 0 };
	ErrorResult create_error =
		ops->create_temp(&source, config->ini_path_buf, context, &temp);
	if (fun_error_is_error(create_error)) {
		failure = fun_ini_writer_map_error(create_error);
		goto done;
	}

	ini_reader_reset(&reader);
	IniEmitter emitter = {
		.ops = ops,
		.temp = &temp,
		.context = context,
		.reader = &reader,
		.output_len = 0,
		.error = ERROR_RESULT_NO_ERROR,
	};
	if (!ini_transform_source(&reader, &scan, key, key_len, value, value_len,
							  &emitter)) {
		ErrorResult transform_error = emitter.error;
		if (fun_error_is_ok(transform_error))
			transform_error = reader.error;
		if (fun_error_is_ok(transform_error))
			transform_error = ERROR_RESULT_FILE_IO_FAILED;
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(transform_error);
		goto done;
	}

	ErrorResult metadata_error =
		ops->apply_metadata(&temp, &source_info, context);
	if (fun_error_is_error(metadata_error)) {
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(metadata_error);
		goto done;
	}

	ErrorResult flush_error = ops->flush_temp(&temp, context);
	if (fun_error_is_error(flush_error)) {
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(flush_error);
		goto done;
	}

	ErrorResult close_error = ops->close_temp(&temp, context);
	if (fun_error_is_error(close_error)) {
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(close_error);
		goto done;
	}

	ErrorResult validate_error =
		ops->validate_target(config->ini_path_buf, &source_info, context);
	if (fun_error_is_error(validate_error)) {
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(validate_error);
		goto done;
	}

#ifdef FUN_INI_TEST_SEAMS
	if (ops->on_before_replace)
		ops->on_before_replace(&temp, config->ini_path_buf, context);
#endif

	ErrorResult replace_error =
		ops->replace_target(&temp, config->ini_path_buf, context);
	if (fun_error_is_error(replace_error)) {
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(replace_error);
		goto done;
	}

	FunIniDirSyncStatus sync_status =
		ops->sync_directory(config->ini_path_buf, context);
	if (sync_status == FUN_INI_DIR_SYNC_FAILED) {
		failure = ERROR_RESULT_CONFIG_INI_WRITE_FAILED;
		goto done;
	}

	result.value = scan.matched_any;

done: {
	ErrorResult close_source =
		fun_async_await_result(fun_file_close(&source), -1);
	if (fun_error_is_ok(failure) && fun_error_is_error(close_source)) {
		failure = fun_ini_writer_map_error(close_source);
		result.value = false;
	}
}
	ops->deallocate(chunk, context);
	if (fun_error_is_error(failure))
		result.error = failure;
	return result;
}

boolResult fun_config_remove_ini_with_ops(Config *config, String key,
										  const FunIniWriterOps *ops)
{
	boolResult result;
	result.value = false;
	result.error = ERROR_RESULT_NO_ERROR;

	if (!config || !key || !ini_ops_complete(ops)) {
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}

	ErrorResult key_error = fun_ini_writer_validate_key(key);
	if (fun_error_is_error(key_error)) {
		result.error = key_error;
		return result;
	}

	/* Never guess a path: a Config loaded without one has no file to modify */
	if (!config->ini_path_valid) {
		result.error = ERROR_RESULT_CONFIG_INI_NOT_FOUND;
		return result;
	}

	void *context = ops->context;
	MemoryResult memory_result = ops->allocate(INI_WRITER_CHUNK_SIZE, context);
	if (fun_error_is_error(memory_result.error)) {
		result.error = memory_result.error;
		return result;
	}
	unsigned char *chunk = (unsigned char *)memory_result.value;
	if (!chunk) {
		result.error = ERROR_RESULT_MEMORY_ALLOCATION_FAILED;
		return result;
	}

	FileHandle source = { 0 };
	ErrorResult open_error =
		fun_async_await_result(fun_file_open(&source, config->ini_path_buf,
											 FUN_FILE_READ, FILE_MODE_AUTO),
							   -1);
	if (fun_error_is_error(open_error)) {
		result.error = fun_ini_writer_map_error(open_error);
		ops->deallocate(chunk, context);
		return result;
	}

	ErrorResult failure = ERROR_RESULT_NO_ERROR;
	FunIniSourceInfo source_info = { 0 };
	ErrorResult info_error = ops->source_info(&source, context, &source_info);
	if (fun_error_is_error(info_error)) {
		failure = fun_ini_writer_map_error(info_error);
		goto done;
	}

	IniReader reader = {
		.ops = ops,
		.source = &source,
		.context = context,
		.buffer = chunk,
		.base = 0,
		.len = 0,
		.valid = false,
		.error = ERROR_RESULT_NO_ERROR,
	};
	ini_reader_reset(&reader);

	size_t key_len = (size_t)fun_string_length(key);

	/* value == NULL selects delete mode: match key only, no value compare. */
	IniScanResult scan;
	if (!ini_scan_source(&reader, key, key_len, NULL, 0, &scan)) {
		ErrorResult scan_error = reader.error;
		if (fun_error_is_ok(scan_error))
			scan_error = ERROR_RESULT_FILE_IO_FAILED;
		failure = fun_ini_writer_map_error(scan_error);
		goto done;
	}

	/* No matching line: byte-identical success before any temp creation. */
	if (!scan.matched_any)
		goto done;

	FunIniTemp temp = { 0 };
	ErrorResult create_error =
		ops->create_temp(&source, config->ini_path_buf, context, &temp);
	if (fun_error_is_error(create_error)) {
		failure = fun_ini_writer_map_error(create_error);
		goto done;
	}

	ini_reader_reset(&reader);
	IniEmitter emitter = {
		.ops = ops,
		.temp = &temp,
		.context = context,
		.reader = &reader,
		.output_len = 0,
		.error = ERROR_RESULT_NO_ERROR,
	};
	if (!ini_transform_source(&reader, &scan, key, key_len, NULL, 0,
							  &emitter)) {
		ErrorResult transform_error = emitter.error;
		if (fun_error_is_ok(transform_error))
			transform_error = reader.error;
		if (fun_error_is_ok(transform_error))
			transform_error = ERROR_RESULT_FILE_IO_FAILED;
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(transform_error);
		goto done;
	}

	ErrorResult metadata_error =
		ops->apply_metadata(&temp, &source_info, context);
	if (fun_error_is_error(metadata_error)) {
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(metadata_error);
		goto done;
	}

	ErrorResult flush_error = ops->flush_temp(&temp, context);
	if (fun_error_is_error(flush_error)) {
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(flush_error);
		goto done;
	}

	ErrorResult close_error = ops->close_temp(&temp, context);
	if (fun_error_is_error(close_error)) {
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(close_error);
		goto done;
	}

	ErrorResult validate_error =
		ops->validate_target(config->ini_path_buf, &source_info, context);
	if (fun_error_is_error(validate_error)) {
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(validate_error);
		goto done;
	}

#ifdef FUN_INI_TEST_SEAMS
	if (ops->on_before_replace)
		ops->on_before_replace(&temp, config->ini_path_buf, context);
#endif

	ErrorResult replace_error =
		ops->replace_target(&temp, config->ini_path_buf, context);
	if (fun_error_is_error(replace_error)) {
		ini_cleanup_temp(ops, &temp, context);
		failure = fun_ini_writer_map_error(replace_error);
		goto done;
	}

	FunIniDirSyncStatus sync_status =
		ops->sync_directory(config->ini_path_buf, context);
	if (sync_status == FUN_INI_DIR_SYNC_FAILED) {
		failure = ERROR_RESULT_CONFIG_INI_WRITE_FAILED;
		goto done;
	}

	result.value = true;

done: {
	ErrorResult close_source =
		fun_async_await_result(fun_file_close(&source), -1);
	if (fun_error_is_ok(failure) && fun_error_is_error(close_source)) {
		failure = fun_ini_writer_map_error(close_source);
		result.value = false;
	}
}
	ops->deallocate(chunk, context);
	if (fun_error_is_error(failure))
		result.error = failure;
	return result;
}
