#include "fundamental/filesystem/filesystem.h"

#include <stddef.h>

int fun_platform_file_create(const char *path);

static size_t text_length(const char *text)
{
	if (text == NULL)
		return 0;
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

static bool is_separator(char character)
{
	return character == '/' || character == '\\';
}

static ErrorResult path_to_string(Path path, char *buffer, size_t buffer_size)
{
	if (buffer == NULL || buffer_size == 0)
		return fun_error_result(ERROR_CODE_NULL_POINTER, "Buffer is NULL");
	if (path.components == NULL)
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path components is NULL");
	if (path.count > path.capacity)
		return fun_error_result(ERROR_CODE_PATH_INVALID,
								"Path count exceeds capacity");

	buffer[0] = '\0';

	if (path.count == 0) {
		if (buffer_size < 2)
			return fun_error_result(ERROR_CODE_PATH_TOO_LONG,
									"Path exceeds buffer");
		buffer[0] = '.';
		buffer[1] = '\0';
		return ERROR_RESULT_NO_ERROR;
	}

	char separator = fun_path_separator();
	size_t position = 0;
	size_t limit = buffer_size - 1;

	if (path.is_absolute) {
		if (limit > 0)
			buffer[position++] = separator;
	}

	for (size_t i = 0; i < path.count; i++) {
		const char *component = path.components[i];
		if (component == NULL)
			continue;

		size_t component_length = text_length(component);
		size_t needed = component_length + (i < path.count - 1 ? 1 : 0);
		if (position + needed > limit) {
			buffer[position] = '\0';
			return fun_error_result(ERROR_CODE_PATH_TOO_LONG,
									"Path exceeds buffer");
		}

		for (size_t j = 0; j < component_length; j++)
			buffer[position++] = component[j];

		if (i < path.count - 1)
			buffer[position++] = separator;
	}

	buffer[position] = '\0';
	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_filesystem_create_file(Path path)
{
	if (path.components == NULL && path.count > 0)
		return fun_error_result(ERROR_CODE_NULL_POINTER,
								"Path components is NULL");

	char path_string[512];
	ErrorResult converted =
		path_to_string(path, path_string, sizeof(path_string));
	if (fun_error_is_error(converted))
		return converted;

	if (path_string[0] == '\0')
		return fun_error_result(ERROR_CODE_PATH_INVALID, "Path is empty");

	if (fun_platform_file_create(path_string) < 0)
		return fun_error_result(ERROR_CODE_PERMISSION_DENIED,
								"Cannot create file");

	return ERROR_RESULT_NO_ERROR;
}