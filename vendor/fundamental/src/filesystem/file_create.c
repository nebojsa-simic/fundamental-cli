#include "fundamental/filesystem/filesystem.h"
#include "pathInternal.h"

#include <stddef.h>

int fun_platform_file_create(const char *path);

ErrorResult fun_filesystem_create_file(Path path)
{
	char path_string[512];
	ErrorResult converted = fun_path_render_shared(
		path, path_string, sizeof(path_string), true, NULL);
	if (fun_error_is_error(converted)) {
		if (converted.code == ERROR_CODE_BUFFER_TOO_SMALL)
			return fun_error_result(ERROR_CODE_PATH_TOO_LONG,
									"Path exceeds buffer");
		return converted;
	}

	if (path_string[0] == '\0' ||
		(path.count == 0 && path.root == NULL && !path.is_absolute))
		return fun_error_result(ERROR_CODE_PATH_INVALID, "Path is empty");

	if (fun_platform_file_create(path_string) < 0)
		return fun_error_result(ERROR_CODE_PERMISSION_DENIED,
								"Cannot create file");

	return ERROR_RESULT_NO_ERROR;
}
