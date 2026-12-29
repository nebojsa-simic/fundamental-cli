#include "fundamental/filesystem/filesystem.h"
#include "fundamental/filesystem/path.h"
#include "pathInternal.h"
#include <stdbool.h>
#include <stddef.h>

// Platform-specific functions (implemented in arch/filesystem/*/directory.c)
int fun_platform_directory_create(const char *path);
int fun_platform_directory_remove(const char *path);
bool fun_platform_directory_exists(const char *path);
bool fun_platform_directory_is_empty(const char *path);
int fun_platform_directory_list(const char *path, char *buffer,
								size_t buffer_size);

// Helper: Get length of string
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

// Helper: Convert Path to native string for platform calls using the shared
// root-aware renderer. Maps an undersized 4096-byte native buffer to
// ERROR_CODE_PATH_TOO_LONG.
static ErrorResult path_to_native_string(Path path, char *buffer,
										 size_t buffer_size,
										 FunPathRenderInfo *info)
{
	ErrorResult result =
		fun_path_render_shared(path, buffer, buffer_size, true, info);
	if (fun_error_is_error(result) &&
		result.code == ERROR_CODE_BUFFER_TOO_SMALL) {
		return fun_error_result(ERROR_CODE_PATH_TOO_LONG,
								"Path exceeds buffer");
	}
	if (fun_error_is_ok(result) && buffer[0] == '\0') {
		return fun_error_result(ERROR_CODE_PATH_INVALID, "Path is empty");
	}
	return result;
}

// Relative rootless empty Paths are rejected by directory operations.
static bool is_relative_empty(Path path)
{
	return path.count == 0 && path.root == NULL && !path.is_absolute;
}

// Task 2.3: Directory existence check helper
static bool directory_exists(const char *path)
{
	if (path == NULL) {
		return false;
	}
	return fun_platform_directory_exists(path);
}

// Task 2.6: Directory emptiness check helper
static bool directory_is_empty(const char *path)
{
	if (path == NULL) {
		return false;
	}
	return fun_platform_directory_is_empty(path);
}

// Task 2.4: Recursive parent directory creation. Parent creation starts at the
// first component byte (root_prefix_len), so nothing before the explicit or
// resolved root (or relative path start) is ever created.
static ErrorResult create_parent_directories(const char *path,
											 size_t root_prefix_len)
{
	if (path == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Path is NULL");
	}

	size_t len = string_length(path);
	if (len == 0) {
		return fun_error_result(ERROR_CODE_PATH_INVALID, "Path is empty");
	}

	char temp[4096];
	if (len >= sizeof(temp)) {
		return fun_error_result(ERROR_CODE_PATH_TOO_LONG,
								"Path exceeds buffer");
	}
	for (size_t i = 0; i <= len; i++)
		temp[i] = path[i];

	size_t start = root_prefix_len;
	if (start > len)
		start = len;

	// Find each separator after the first component and create directories
	// up to that point.
	for (size_t i = start; i < len; i++) {
		if (fun_platform_path_is_separator(temp[i])) {
			char separator = temp[i];
			temp[i] = '\0';

			// Try to create directory
			int result = fun_platform_directory_create(temp);
			if (result < 0) {
				// Check if it already exists (that's ok)
				if (!directory_exists(temp)) {
					return fun_error_result(ERROR_CODE_PERMISSION_DENIED,
											"Cannot create parent directory");
				}
			}

			temp[i] = separator;
		}
	}

	return ERROR_RESULT_NO_ERROR;
}

// Task 2.2: Implement fun_filesystem_create_directory with parent directory creation
ErrorResult fun_filesystem_create_directory(Path path)
{
	char path_string[4096];
	FunPathRenderInfo info;
	ErrorResult conv_result =
		path_to_native_string(path, path_string, sizeof(path_string), &info);
	if (fun_error_is_error(conv_result)) {
		return conv_result;
	}

	if (is_relative_empty(path)) {
		return fun_error_result(ERROR_CODE_PATH_INVALID, "Path is empty");
	}

	// Create parent directories first
	ErrorResult parent_result =
		create_parent_directories(path_string, info.root_prefix_len);
	if (fun_error_is_error(parent_result)) {
		return parent_result;
	}

	// Create the final directory
	int result = fun_platform_directory_create(path_string);
	if (result < 0) {
		// Check if it already exists
		if (directory_exists(path_string)) {
			return ERROR_RESULT_NO_ERROR; // Idempotent success
		}
		return fun_error_result(ERROR_CODE_PERMISSION_DENIED,
								"Cannot create directory");
	}

	return ERROR_RESULT_NO_ERROR;
}

// Task 2.5: Implement fun_filesystem_remove_directory for empty directories only
ErrorResult fun_filesystem_remove_directory(Path path)
{
	char path_string[4096];
	ErrorResult conv_result =
		path_to_native_string(path, path_string, sizeof(path_string), NULL);
	if (fun_error_is_error(conv_result)) {
		return conv_result;
	}

	if (is_relative_empty(path)) {
		return fun_error_result(ERROR_CODE_PATH_INVALID, "Path is empty");
	}

	// Check if directory exists
	if (!directory_exists(path_string)) {
		return fun_error_result(ERROR_CODE_DIRECTORY_NOT_FOUND,
								"Directory not found");
	}

	// Task 2.6: Check if directory is empty
	if (!directory_is_empty(path_string)) {
		return fun_error_result(ERROR_CODE_DIRECTORY_NOT_EMPTY,
								"Directory is not empty");
	}

	// Remove the directory
	int result = fun_platform_directory_remove(path_string);
	if (result == -1) {
		return fun_error_result(ERROR_CODE_DIRECTORY_NOT_EMPTY,
								"Directory is not empty");
	} else if (result == -2) {
		return fun_error_result(ERROR_CODE_DIRECTORY_NOT_FOUND,
								"Directory not found");
	} else if (result == -3) {
		return fun_error_result(ERROR_CODE_NOT_DIRECTORY,
								"Path is not a directory");
	} else if (result < 0) {
		return fun_error_result(ERROR_CODE_PERMISSION_DENIED,
								"Cannot remove directory");
	}

	return ERROR_RESULT_NO_ERROR;
}

// Task 2.7: Implement fun_filesystem_list_directory with buffer filling
ErrorResult fun_filesystem_list_directory(Path path, Memory output)
{
	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Output buffer is NULL");
	}

	char path_string[4096];
	ErrorResult conv_result =
		path_to_native_string(path, path_string, sizeof(path_string), NULL);
	if (fun_error_is_error(conv_result)) {
		return conv_result;
	}

	if (is_relative_empty(path)) {
		return fun_error_result(ERROR_CODE_PATH_INVALID, "Path is empty");
	}

	// Check if path exists
	if (!directory_exists(path_string)) {
		return fun_error_result(ERROR_CODE_DIRECTORY_NOT_FOUND,
								"Directory not found");
	}

	// Get memory size for buffer
	size_t buffer_size = 4096;

	// Call platform-specific listing
	int result =
		fun_platform_directory_list(path_string, (char *)output, buffer_size);
	if (result < 0) {
		if (result == -4) {
			return fun_error_result(ERROR_CODE_BUFFER_TOO_SMALL,
									"Buffer too small for directory listing");
		}
		return fun_error_result(ERROR_CODE_PERMISSION_DENIED,
								"Cannot read directory");
	}

	return ERROR_RESULT_NO_ERROR;
}
