#include "fundamental/filesystem/filesystem.h"
#include "fundamental/filesystem/path.h"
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

// Helper: Copy string
static void string_copy(const char *src, char *dest, size_t dest_size)
{
	if (src == NULL || dest == NULL || dest_size == 0) {
		return;
	}

	size_t i = 0;
	while (i < dest_size - 1 && src[i] != '\0') {
		dest[i] = src[i];
		i++;
	}
	dest[i] = '\0';
}

// Helper: Check if character is path separator
static bool is_separator(char c)
{
	return c == '/' || c == '\\';
}

// Helper: Convert Path to string for platform calls
static ErrorResult path_to_string_internal(Path path, char *buffer,
										   size_t buffer_size)
{
	if (buffer == NULL || buffer_size == 0) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Buffer is NULL or size is 0");
	}

	buffer[0] = '\0';

	// Validate Path - components must be non-NULL
	if (path.components == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path components is NULL");
	}

	if (path.count > path.capacity) {
		return fun_error_result(ERROR_CODE_PATH_INVALID,
								"Path count exceeds capacity");
	}

	if (path.count == 0) {
		if (buffer_size < 2) {
			return fun_error_result(ERROR_CODE_PATH_TOO_LONG,
									"Path exceeds buffer");
		}
		buffer[0] = '.';
		buffer[1] = '\0';
		return ERROR_RESULT_NO_ERROR;
	}

	char sep = fun_path_separator();
	size_t out_pos = 0;
	size_t max_len = buffer_size - 1;

	if (path.is_absolute) {
		if (max_len > 0) {
			buffer[out_pos++] = sep;
		}
	}

	for (size_t i = 0; i < path.count; i++) {
		const char *component = path.components[i];
		if (component == NULL) {
			continue;
		}

		size_t comp_len = string_length(component);
		size_t need = comp_len + (i < path.count - 1 ? 1 : 0);
		if (out_pos + need > max_len) {
			buffer[out_pos] = '\0';
			return fun_error_result(ERROR_CODE_PATH_TOO_LONG,
									"Path exceeds buffer");
		}

		for (size_t j = 0; j < comp_len; j++) {
			buffer[out_pos++] = component[j];
		}

		if (i < path.count - 1) {
			buffer[out_pos++] = sep;
		}
	}

	buffer[out_pos] = '\0';
	return ERROR_RESULT_NO_ERROR;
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

// Task 2.4: Recursive parent directory creation
static ErrorResult create_parent_directories(const char *path)
{
	if (path == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Path is NULL");
	}

	size_t len = string_length(path);
	if (len == 0) {
		return fun_error_result(ERROR_CODE_PATH_INVALID, "Path is empty");
	}

	// Find all separators and create directories incrementally
	char temp[4096];
	string_copy(path, temp, 4096);

	// Skip leading separator for absolute paths
	size_t start = 0;
	if (len > 0 && is_separator(temp[0])) {
		start = 1;
	}

	// Skip Windows drive letter
	if (len > 2 && temp[1] == ':' && is_separator(temp[2])) {
		start = 3;
	}

	// Find each separator and create directory up to that point
	for (size_t i = start; i < len; i++) {
		if (is_separator(temp[i])) {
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

			temp[i] = fun_path_separator(); // Restore separator
		}
	}

	return ERROR_RESULT_NO_ERROR;
}

// Task 2.2: Implement fun_filesystem_create_directory with parent directory creation
ErrorResult fun_filesystem_create_directory(Path path)
{
	if (path.components == NULL && path.count > 0) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path components is NULL");
	}

	// Convert Path to string for platform call
	char path_string[4096];
	ErrorResult conv_result =
		path_to_string_internal(path, path_string, sizeof(path_string));
	if (fun_error_is_error(conv_result)) {
		return conv_result;
	}

	// Create parent directories first
	ErrorResult parent_result = create_parent_directories(path_string);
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
	if (path.components == NULL && path.count > 0) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path components is NULL");
	}

	// Convert Path to string for platform call
	char path_string[4096];
	ErrorResult conv_result =
		path_to_string_internal(path, path_string, sizeof(path_string));
	if (fun_error_is_error(conv_result)) {
		return conv_result;
	}

	size_t len = string_length(path_string);
	if (len == 0) {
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

// Task 2.8: Directory entry enumeration helper
typedef struct {
	char *buffer;
	size_t buffer_size;
	size_t bytes_written;
	size_t entry_count;
} DirectoryListContext;

// Task 2.7: Implement fun_filesystem_list_directory with buffer filling
ErrorResult fun_filesystem_list_directory(Path path, Memory output)
{
	if (path.components == NULL && path.count > 0) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path components is NULL");
	}

	if (output == NULL) {
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Output buffer is NULL");
	}

	// Convert Path to string for platform call
	char path_string[4096];
	ErrorResult conv_result =
		path_to_string_internal(path, path_string, sizeof(path_string));
	if (fun_error_is_error(conv_result)) {
		return conv_result;
	}

	size_t len = string_length(path_string);
	if (len == 0) {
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
