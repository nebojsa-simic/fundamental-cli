#include <stddef.h>

#include "../../../src/filesystem/pathInternal.h"

char fun_platform_path_separator(void)
{
	return '/';
}

bool fun_platform_path_windows_grammar(void)
{
	return false;
}

bool fun_platform_path_is_separator(char c)
{
	return c == '/';
}

bool fun_platform_path_root_valid(const char *root, bool is_absolute)
{
	if (root == NULL)
		return true;
	if (!is_absolute)
		return false;
	if (root[0] == '\0')
		return false;
	size_t length = 0;
	while (root[length] != '\0')
		length++;
	char last = root[length - 1];
	return last != '/' && last != '\\';
}

int fun_platform_get_working_directory(char *output, size_t output_size)
{
	if (output == NULL || output_size == 0)
		return -1;

	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "0"(79L), "D"(output), "S"(output_size)
						 : "rcx", "r11", "memory");

	if (ret < 0) {
		output[0] = '\0';
		return -1;
	}
	return 0;
}

FunPlatformPathPrefixKind
fun_platform_path_classify_prefix(const char *path, size_t length,
								  FunPlatformPathPrefix *prefix)
{
	if (prefix == NULL)
		return FUN_PLATFORM_PATH_PREFIX_INVALID;
	prefix->kind = FUN_PLATFORM_PATH_PREFIX_RELATIVE;
	prefix->root_length = 0;
	prefix->next_index = 0;

	if (path == NULL || length == 0)
		return FUN_PLATFORM_PATH_PREFIX_RELATIVE;

	if (path[0] == '/') {
		size_t index = 0;
		while (index < length && path[index] == '/')
			index++;
		prefix->kind = FUN_PLATFORM_PATH_PREFIX_ROOTED;
		prefix->next_index = index;
	}
	return prefix->kind;
}

void fun_platform_path_canonicalize_root(char *path, size_t root_length)
{
	(void)path;
	(void)root_length;
}

int fun_platform_path_current_root(char *output, size_t output_size)
{
	if (output != NULL && output_size > 0)
		output[0] = '\0';
	return -1;
}
