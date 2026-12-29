#include "fundamental/filesystem/filesystem.h"
#include "fundamental/filesystem/path.h"
#include "pathInternal.h"
#include <stdbool.h>
#include <stddef.h>

// Task: Implement fun_path_separator
char fun_path_separator(void)
{
	return fun_platform_path_separator();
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

ErrorResult fun_path_validate_input(Path path, bool require_components_array)
{
	if (require_components_array) {
		if (path.components == NULL) {
			return fun_error_result(ERROR_CODE_NULL_POINTER,
									"Path components is NULL");
		}
	} else if (path.count > 0 && path.components == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path components is NULL");
	}
	if (path.count > path.capacity) {
		return fun_error_result(ERROR_CODE_PATH_INVALID,
								"Path count exceeds capacity");
	}
	if (!fun_platform_path_root_valid(path.root, path.is_absolute)) {
		return fun_error_result(ERROR_CODE_PATH_INVALID,
								"Path root is invalid");
	}
	if (require_components_array && path.count > 0) {
		bool has_component = false;
		for (size_t i = 0; i < path.count; i++) {
			if (path.components[i] != NULL) {
				has_component = true;
				break;
			}
		}
		if (!has_component) {
			return fun_error_result(ERROR_CODE_PATH_INVALID,
									"Path has no non-NULL components");
		}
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

ErrorResult fun_path_render_shared(Path path, char *buffer, size_t buffer_size,
								   bool require_components_array,
								   FunPathRenderInfo *info)
{
	ErrorResult validation =
		fun_path_validate_input(path, require_components_array);
	if (fun_error_is_error(validation))
		return validation;

	char sep = fun_platform_path_separator();
	char resolved_root[512];
	const char *root_text = path.root;
	size_t root_len = 0;
	size_t root_prefix_len = 0;

	if (path.root != NULL) {
		root_len = string_length(path.root);
		root_prefix_len = root_len + 1;
	} else if (path.is_absolute) {
		if (fun_platform_path_windows_grammar()) {
			if (fun_platform_path_current_root(resolved_root,
											   sizeof(resolved_root)) != 0) {
				return fun_error_result(ERROR_CODE_PATH_INVALID,
										"Current root unavailable");
			}
			root_text = resolved_root;
			root_len = string_length(resolved_root);
			root_prefix_len = root_len + 1;
		} else {
			root_prefix_len = 1;
		}
	}

	if (buffer == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Output buffer is NULL");
	}

	size_t effective = 0;
	size_t total_chars = 0;
	for (size_t i = 0; i < path.count; i++) {
		const char *component = path.components[i];
		if (component == NULL)
			continue;
		effective++;
		total_chars += string_length(component);
	}

	size_t required = 0;
	if (!path.is_absolute && path.root == NULL && path.count == 0) {
		required = 1; /* "." */
	} else {
		required = root_prefix_len + total_chars;
		if (effective > 1)
			required += effective - 1;
	}

	if (required >= buffer_size) {
		return fun_error_result(ERROR_CODE_BUFFER_TOO_SMALL,
								"Buffer too small");
	}

	size_t pos = 0;
	if (root_text != NULL) {
		for (size_t i = 0; i < root_len; i++)
			buffer[pos++] = root_text[i];
		buffer[pos++] = sep;
	} else if (path.is_absolute) {
		buffer[pos++] = sep;
	}

	if (!path.is_absolute && path.root == NULL && path.count == 0) {
		buffer[pos++] = '.';
	} else {
		bool first = true;
		for (size_t i = 0; i < path.count; i++) {
			const char *component = path.components[i];
			if (component == NULL)
				continue;
			if (!first)
				buffer[pos++] = sep;
			size_t comp_len = string_length(component);
			for (size_t j = 0; j < comp_len; j++)
				buffer[pos++] = component[j];
			first = false;
		}
	}
	buffer[pos] = '\0';

	if (info != NULL) {
		info->root_prefix_len = root_prefix_len;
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

	FunPlatformPathPrefix prefix;
	FunPlatformPathPrefixKind kind =
		fun_platform_path_classify_prefix(path, path_len, &prefix);
	if (kind == FUN_PLATFORM_PATH_PREFIX_INVALID) {
		return fun_error_result(ERROR_CODE_PATH_INVALID,
								"Malformed path prefix");
	}

	bool explicit_root = kind == FUN_PLATFORM_PATH_PREFIX_DRIVE ||
						 kind == FUN_PLATFORM_PATH_PREFIX_EXTENDED_DRIVE ||
						 kind == FUN_PLATFORM_PATH_PREFIX_DEVICE_DRIVE ||
						 kind == FUN_PLATFORM_PATH_PREFIX_UNC ||
						 kind == FUN_PLATFORM_PATH_PREFIX_EXTENDED_UNC;
	bool absolute = explicit_root || kind == FUN_PLATFORM_PATH_PREFIX_ROOTED;
	size_t start = prefix.next_index;

	/* Measure first so an over-capacity result writes nothing. */
	size_t result_count = 0;
	size_t component_start = start;
	for (size_t i = start; i <= path_len; i++) {
		if (i == path_len || fun_platform_path_is_separator(path[i])) {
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

	if (explicit_root) {
		fun_platform_path_canonicalize_root(path, prefix.root_length);
		if (prefix.root_length < path_len)
			path[prefix.root_length] = '\0';
	}

	output->count = 0;
	output->is_absolute = absolute;
	output->root = explicit_root ? path : NULL;

	component_start = start;
	for (size_t i = start; i <= path_len; i++) {
		if (i == path_len || fun_platform_path_is_separator(path[i])) {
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
	return fun_path_render_shared(path, output, buffer_size, false, NULL);
}

ErrorResult fun_path_join(Path base, Path relative, OutputPath output)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Output Path is NULL");
	}

	ErrorResult validation = fun_path_validate_input(base, false);
	if (fun_error_is_error(validation)) {
		return validation;
	}
	validation = fun_path_validate_input(relative, false);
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
			} else if (!base.is_absolute) {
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

	output->count = 0;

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
			} else if (!base.is_absolute) {
				output->components[output->count++] = component;
			}
		} else {
			output->components[output->count++] = component;
		}
	}

	output->is_absolute = base.is_absolute;
	output->root = base.root;

	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_path_normalize(Path path, OutputPath output)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Output Path is NULL");
	}

	ErrorResult validation = fun_path_validate_input(path, false);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	/* Copy the input fields first so output may alias path (struct or array). */
	const char **in_components = path.components;
	size_t in_count = path.count;
	bool in_absolute = path.is_absolute;
	const char *in_root = path.root;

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
	output->root = in_root;

	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_path_get_parent(Path path, OutputPath output)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Output Path is NULL");
	}

	ErrorResult validation = fun_path_validate_input(path, false);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	const char **in_components = path.components;
	size_t in_count = path.count;
	bool in_absolute = path.is_absolute;
	const char *in_root = path.root;

	size_t parent_count = (in_count > 1) ? in_count - 1 : 0;
	size_t result_count = 0;
	for (size_t i = 0; i < parent_count; i++) {
		if (in_components[i] != NULL) {
			result_count++;
		}
	}

	validation = validate_output_path(output, result_count);
	if (fun_error_is_error(validation)) {
		return validation;
	}

	size_t out_count = 0;
	for (size_t i = 0; i < parent_count; i++) {
		if (in_components[i] != NULL) {
			output->components[out_count++] = in_components[i];
		}
	}

	output->count = out_count;
	output->is_absolute = in_absolute;
	output->root = in_root;

	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_path_get_filename(Path path, OutputPath output)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Output Path is NULL");
	}

	ErrorResult validation = fun_path_validate_input(path, false);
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
		output->root = path.root;
		return ERROR_RESULT_NO_ERROR;
	}

	if (path.components[path.count - 1] == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path component is NULL");
	}

	output->components[0] = path.components[path.count - 1];
	output->count = 1;
	output->is_absolute = path.is_absolute;
	output->root = path.root;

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

	if (!fun_platform_path_root_valid(path.root, path.is_absolute)) {
		return NULL;
	}

	if (index >= path.count) {
		return NULL;
	}

	return path.components[index];
}

size_t fun_path_component_count(Path path)
{
	if (path.components == NULL) {
		return 0;
	}
	if (path.count > path.capacity) {
		return 0;
	}
	if (!fun_platform_path_root_valid(path.root, path.is_absolute)) {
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

	if (!fun_platform_path_root_valid(path.root, path.is_absolute)) {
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
