#include "fundamental/filesystem/filesystem.h"
#include "fundamental/filesystem/path.h"
#include <stdbool.h>
#include <stddef.h>

// Platform-specific functions provided by arch layer
char fun_platform_path_separator(void);
int fun_platform_get_working_directory(char *output, size_t output_size);

// Task: Implement fun_path_separator
char fun_path_separator(void)
{
	return fun_platform_path_separator();
}

// Helper: Check if character is a path separator
static bool is_separator(char c)
{
	return c == '/' || c == '\\';
}

// Helper: Check if path is absolute
static bool is_absolute_path(const char *path)
{
	if (path == NULL || path[0] == '\0') {
		return false;
	}

	// Unix absolute path
	if (path[0] == '/') {
		return true;
	}

	// Windows absolute path (e.g., C:\)
	if (path[1] == ':' && (path[2] == '/' || path[2] == '\\')) {
		return true;
	}

	return false;
}

// Helper: Get length of path string
static size_t string_length(const char *s)
{
	if (s == NULL) {
		return 0;
	}
	size_t len = 0;
	while (s[len] != '\0') {
		len++;
	}
	return len;
}

// Helper: Validate a Path used as input (components are read up to count).
static ErrorResult validate_input_path(Path path)
{
	if (path.count > 0 && path.components == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path components is NULL");
	}
	if (path.count > path.capacity) {
		return fun_error_result(ERROR_CODE_PATH_INVALID,
								"Path count exceeds capacity");
	}
	return ERROR_RESULT_NO_ERROR;
}

// Helper: Validate a Path used as output for a measured result size.
// A destination's count is ignored and capacity is checked before the
// pointer: a zero-capacity destination can never receive components.
static ErrorResult validate_output_path(const Path *output, size_t result_count)
{
	if (output->capacity == 0) {
		if (result_count == 0) {
			return ERROR_RESULT_NO_ERROR;
		}
		return fun_error_result(ERROR_CODE_BUFFER_TOO_SMALL,
								"Destination capacity is 0");
	}
	if (output->components == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Output Path components array is NULL");
	}
	if (result_count > output->capacity) {
		return fun_error_result(ERROR_CODE_BUFFER_TOO_SMALL,
								"Too many path components");
	}
	return ERROR_RESULT_NO_ERROR;
}

// ==================================================================
// Path Type Implementation
// ==================================================================

ErrorResult fun_path_from_string(char *path, OutputPath output)
{
	if (path == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Path string is NULL");
	}

	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Output Path is NULL");
	}

	size_t path_len = string_length(path);
	bool absolute = is_absolute_path(path);
	size_t start = 0;

	if (absolute) {
		if (path[0] == '/') {
			start = 1;
		} else if (path[1] == ':') {
			start = 3;
		}
	}

	/* Measure first so an over-capacity result writes nothing. */
	size_t result_count = 0;
	size_t component_start = start;
	for (size_t i = start; i <= path_len; i++) {
		if (i == path_len || is_separator(path[i])) {
			if (i > component_start) {
				result_count++;
			}
			component_start = i + 1;
		}
	}

	ErrorResult validation = validate_output_path(output, result_count);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	output->count = 0;
	output->is_absolute = absolute;

	component_start = start;
	for (size_t i = start; i <= path_len; i++) {
		if (i == path_len || is_separator(path[i])) {
			if (i > component_start) {
				// Null-terminate this component in the mutable buffer
				if (i < path_len) {
					path[i] = '\0';
				}

				// Preserve . and .. components (normalization is separate)
				output->components[output->count++] = &path[component_start];
			}

			component_start = i + 1;
		}
	}

	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_path_to_string(Path path, OutputString output,
							   size_t buffer_size)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Output buffer is NULL");
	}

	if (buffer_size == 0) {
		return fun_error_result(ERROR_CODE_BUFFER_TOO_SMALL,
								"Buffer size is 0");
	}

	if (path.count > 0 && path.components == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path components is NULL");
	}

	if (path.count > path.capacity) {
		return fun_error_result(ERROR_CODE_PATH_INVALID,
								"Path count exceeds capacity");
	}

	if (path.count == 0) {
		if (buffer_size < 2) {
			return fun_error_result(ERROR_CODE_BUFFER_TOO_SMALL,
									"Buffer too small");
		}
		output[0] = '.';
		output[1] = '\0';
		return ERROR_RESULT_NO_ERROR;
	}

	output[0] = '\0';

	// Calculate required size first
	size_t required_size = 0;
	if (path.is_absolute) {
		required_size++; // Leading separator
	}

	for (size_t i = 0; i < path.count; i++) {
		const char *component = path.components[i];
		if (component == NULL) {
			continue;
		}
		required_size += string_length(component);
		if (i < path.count - 1) {
			required_size++; // Separator between components
		}
	}

	// Check if buffer is large enough (need +1 for null terminator)
	if (required_size >= buffer_size) {
		return fun_error_result(ERROR_CODE_BUFFER_TOO_SMALL,
								"Buffer too small");
	}

	char sep = fun_path_separator();
	size_t out_pos = 0;

	if (path.is_absolute) {
		output[out_pos++] = sep;
	}

	for (size_t i = 0; i < path.count; i++) {
		const char *component = path.components[i];
		if (component == NULL) {
			continue;
		}

		size_t comp_len = string_length(component);
		for (size_t j = 0; j < comp_len; j++) {
			output[out_pos++] = component[j];
		}

		if (i < path.count - 1) {
			output[out_pos++] = sep;
		}
	}

	output[out_pos] = '\0';
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_path_join(Path base, Path relative, OutputPath output)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Output Path is NULL");
	}

	ErrorResult validation = validate_input_path(base);
	if (fun_error_is_error(validation)) {
		return validation;
	}
	validation = validate_input_path(relative);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	/* Measure the result without writing. */
	size_t result_count = 0;
	for (size_t i = 0; i < base.count; i++) {
		if (base.components[i] != NULL) {
			result_count++;
		}
	}
	for (size_t i = 0; i < relative.count; i++) {
		const char *component = relative.components[i];
		if (component == NULL) {
			continue;
		}
		if (component[0] == '.' && component[1] == '\0') {
			continue;
		}
		if (component[0] == '.' && component[1] == '.' &&
			component[2] == '\0') {
			if (result_count > 0) {
				result_count--;
			}
		} else {
			result_count++;
		}
	}

	validation = validate_output_path(output, result_count);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	output->count = 0;
	output->is_absolute = base.is_absolute;

	for (size_t i = 0; i < base.count; i++) {
		if (base.components[i] != NULL) {
			output->components[output->count++] = base.components[i];
		}
	}

	for (size_t i = 0; i < relative.count; i++) {
		const char *component = relative.components[i];
		if (component == NULL) {
			continue;
		}

		if (component[0] == '.' && component[1] == '\0') {
			continue;
		}

		if (component[0] == '.' && component[1] == '.' &&
			component[2] == '\0') {
			if (output->count > 0) {
				output->count--;
			}
		} else {
			output->components[output->count++] = component;
		}
	}

	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_path_normalize(Path path, OutputPath output)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Output Path is NULL");
	}

	ErrorResult validation = validate_input_path(path);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	/* Copy the input fields first so output may alias path (struct or array). */
	const char **in_components = path.components;
	size_t in_count = path.count;
	bool in_absolute = path.is_absolute;

	/* Measure the result without writing. */
	size_t result_count = 0;
	for (size_t i = 0; i < in_count; i++) {
		const char *component = in_components[i];
		if (component == NULL) {
			continue;
		}
		if (component[0] == '.' && component[1] == '\0') {
			continue;
		}
		if (component[0] == '.' && component[1] == '.' &&
			component[2] == '\0') {
			if (result_count > 0) {
				result_count--;
			} else if (!in_absolute) {
				result_count++;
			}
		} else {
			result_count++;
		}
	}

	validation = validate_output_path(output, result_count);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	size_t out_count = 0;
	for (size_t i = 0; i < in_count; i++) {
		const char *component = in_components[i];
		if (component == NULL) {
			continue;
		}

		if (component[0] == '.' && component[1] == '\0') {
			continue;
		}

		if (component[0] == '.' && component[1] == '.' &&
			component[2] == '\0') {
			if (out_count > 0) {
				out_count--;
			} else if (!in_absolute) {
				output->components[out_count++] = component;
			}
		} else {
			output->components[out_count++] = component;
		}
	}

	output->count = out_count;
	output->is_absolute = in_absolute;

	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_path_get_parent(Path path, OutputPath output)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Output Path is NULL");
	}

	ErrorResult validation = validate_input_path(path);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	size_t parent_count = (path.count > 1) ? path.count - 1 : 0;
	size_t result_count = 0;
	for (size_t i = 0; i < parent_count; i++) {
		if (path.components[i] != NULL) {
			result_count++;
		}
	}

	validation = validate_output_path(output, result_count);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	size_t out_count = 0;
	for (size_t i = 0; i < parent_count; i++) {
		if (path.components[i] != NULL) {
			output->components[out_count++] = path.components[i];
		}
	}

	output->count = out_count;
	output->is_absolute = path.is_absolute;

	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_path_get_filename(Path path, OutputPath output)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Output Path is NULL");
	}

	ErrorResult validation = validate_input_path(path);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	size_t result_count = path.count > 0 ? 1 : 0;
	validation = validate_output_path(output, result_count);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	if (result_count == 0) {
		output->count = 0;
		output->is_absolute = path.is_absolute;
		return ERROR_RESULT_NO_ERROR;
	}

	if (path.components[path.count - 1] == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path component is NULL");
	}

	output->components[0] = path.components[path.count - 1];
	output->count = 1;
	output->is_absolute = path.is_absolute;

	return ERROR_RESULT_NO_ERROR;
}

PathComponent fun_path_get_component(Path path, size_t index)
{
	if (path.components == NULL) {
		return NULL;
	}

	if (path.count > path.capacity) {
		return NULL;
	}

	if (index >= path.count) {
		return NULL;
	}

	return path.components[index];
}

size_t fun_path_component_count(Path path)
{
	if (path.count > path.capacity) {
		return 0;
	}
	return path.count;
}

bool fun_path_is_valid(Path path)
{
	if (path.components == NULL) {
		return false;
	}

	if (path.count > path.capacity) {
		return false;
	}

	for (size_t i = 0; i < path.count; i++) {
		if (path.components[i] == NULL) {
			return false;
		}

		if (path.components[i][0] == '\0') {
			return false;
		}
	}

	return true;
}

// Task 3.7: Implement fun_filesystem_get_working_directory
ErrorResult fun_filesystem_get_working_directory(OutputString output)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Output buffer is NULL");
	}

	int result = fun_platform_get_working_directory(output, 512);
	if (result < 0) {
		output[0] = '\0';
		return fun_error_result(ERROR_CODE_PATH_INVALID,
								"Failed to get working directory");
	}

	return ERROR_RESULT_NO_ERROR;
}

/*
 * Filesystem initialization (Phase 3)
 * No-op for now - path functions are always available.
 */
int fun_filesystem_init(void)
{
	return 0;
}

/* Register filesystem shutdown handler */
