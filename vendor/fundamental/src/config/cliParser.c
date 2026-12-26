/*
 * CLI argument parser for the config module.
 *
 * Scans argv for arguments matching --config:key=value format.
 * Keys and values are stored as owned exact-size heap copies in the output
 * HashMap (released by fun_config_destroy()).
 *
 * Format:
 *   --config:key=value           (simple value)
 *   --config:key="value here"    (quoted value, quotes stripped)
 *   --config:key=                (empty value allowed)
 *
 * Rules:
 *   - Only arguments starting with "--config:" are processed.
 *   - Non-config arguments are silently skipped.
 *   - Malformed --config arguments (no '=') are silently skipped.
 *   - Later arguments override earlier arguments for the same key, freeing
 *     the replaced value.
 */

#include "fundamental/error/error.h"
#include "fundamental/hashmap/hashmap.h"
#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"

#include "cliParser.h"

#define CLI_PREFIX "--config:"
#define CLI_PREFIX_LEN 9

/* Copy len bytes of src into an exact-size owned allocation. */
static ErrorResult cli_copy_span(const char *src, size_t len, char **out_copy)
{
	MemoryResult alloc = fun_memory_allocate(len + 1);
	if (fun_error_is_error(alloc.error))
		return alloc.error;

	char *dst = (char *)alloc.value;
	for (size_t i = 0; i < len; i++)
		dst[i] = src[i];
	dst[len] = '\0';
	*out_copy = dst;
	return ERROR_RESULT_NO_ERROR;
}

static void cli_free_copy(char *copy)
{
	if (!copy)
		return;
	Memory mem = copy;
	(void)fun_memory_free(&mem);
}

/*
 * Parse CLI arguments for --config:key=value patterns.
 *
 * @param argc        Argument count.
 * @param argv        Argument vector.
 * @param out_pairs   Initialized HashMap to receive key→value pairs.
 */
ErrorResult fun_cli_parse_args(int argc, const char **argv, HashMap *out_pairs)
{
	if (!out_pairs)
		return ERROR_RESULT_NULL_POINTER;
	if (argc <= 0 || !argv)
		return ERROR_RESULT_NO_ERROR;

	for (int i = 0; i < argc; i++) {
		if (!argv[i])
			continue;

		/* Check if argument starts with "--config:" */
		const char *arg = argv[i];
		bool matches = true;
		for (size_t j = 0; j < CLI_PREFIX_LEN; j++) {
			if (arg[j] != CLI_PREFIX[j]) {
				matches = false;
				break;
			}
		}
		if (!matches)
			continue;

		/* arg points to "key=value" after the prefix */
		const char *key_start = arg + CLI_PREFIX_LEN;

		/* Find '=' separator */
		const char *eq = key_start;
		while (*eq && *eq != '=')
			eq++;

		if (*eq != '=') {
			/* Malformed: no '=' - skip gracefully */
			continue;
		}

		size_t key_len = (size_t)(eq - key_start);
		if (key_len == 0)
			continue;

		const char *val_start = eq + 1;
		size_t val_len = fun_string_length(val_start);
		size_t effective_len = val_len;
		const char *value_src = val_start;
		if (val_len >= 2 && val_start[0] == '"' &&
			val_start[val_len - 1] == '"') {
			value_src = val_start + 1;
			effective_len = val_len - 2;
		}

		char *key_copy = NULL;
		ErrorResult error = cli_copy_span(key_start, key_len, &key_copy);
		if (fun_error_is_error(error))
			return error;

		char *val_copy = NULL;
		error = cli_copy_span(value_src, effective_len, &val_copy);
		if (fun_error_is_error(error)) {
			cli_free_copy(key_copy);
			return error;
		}

		char *old_val = NULL;
		error = fun_hashmap_get(out_pairs, &key_copy, &old_val);
		if (fun_error_is_ok(error)) {
			/* Duplicate key: replace the stored value pointer. */
			error = fun_hashmap_put(out_pairs, &key_copy, &val_copy);
			if (fun_error_is_error(error)) {
				cli_free_copy(key_copy);
				cli_free_copy(val_copy);
				return error;
			}
			cli_free_copy(old_val);
			cli_free_copy(key_copy);
		} else if (error.code == ERROR_CODE_KEY_NOT_FOUND) {
			error = fun_hashmap_put(out_pairs, &key_copy, &val_copy);
			if (fun_error_is_error(error)) {
				cli_free_copy(key_copy);
				cli_free_copy(val_copy);
				return error;
			}
		} else {
			cli_free_copy(key_copy);
			cli_free_copy(val_copy);
			return error;
		}
	}

	return ERROR_RESULT_NO_ERROR;
}
