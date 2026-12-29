// Windows path utilities implementation

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../../../src/filesystem/pathInternal.h"

#ifdef FUNDAMENTAL_TEST_PATH_HOOKS
static char g_test_current_root[128];
static int g_test_current_root_set;
static int g_test_current_root_failure;

void fun_test_path_set_current_root(const char *root)
{
	if (root == NULL) {
		g_test_current_root[0] = '\0';
		g_test_current_root_set = 0;
		return;
	}
	size_t i = 0;
	while (root[i] != '\0' && i + 1 < sizeof(g_test_current_root)) {
		g_test_current_root[i] = root[i];
		i++;
	}
	g_test_current_root[i] = '\0';
	g_test_current_root_set = 1;
	g_test_current_root_failure = 0;
}

void fun_test_path_set_current_root_failure(int enabled)
{
	g_test_current_root_failure = enabled ? 1 : 0;
	if (g_test_current_root_failure)
		g_test_current_root_set = 0;
}

void fun_test_path_reset_hooks(void)
{
	g_test_current_root[0] = '\0';
	g_test_current_root_set = 0;
	g_test_current_root_failure = 0;
}
#endif

static bool is_windows_separator(char c)
{
	return c == '/' || c == '\\';
}

static bool is_ascii_letter(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static size_t text_length(const char *text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

// Platform-specific path separator for Windows
char fun_platform_path_separator(void)
{
	return '\\';
}

bool fun_platform_path_windows_grammar(void)
{
	return true;
}

bool fun_platform_path_is_separator(char c)
{
	return is_windows_separator(c);
}

bool fun_platform_path_root_valid(const char *root, bool is_absolute)
{
	if (root == NULL)
		return true;
	if (!is_absolute)
		return false;
	if (root[0] == '\0')
		return false;
	size_t length = text_length(root);
	char last = root[length - 1];
	return last != '/' && last != '\\';
}

static bool wide_to_utf8(const wchar_t *wide, char *output, size_t output_size)
{
	if (wide == NULL || output == NULL || output_size == 0)
		return false;
	if (output_size > (size_t)2147483647)
		return false;
	int converted = WideCharToMultiByte(CP_UTF8, 0, wide, -1, output,
										(int)output_size, NULL, NULL);
	if (converted == 0) {
		output[0] = '\0';
		return false;
	}
	return true;
}

// Get current working directory as UTF-8
int fun_platform_get_working_directory(char *output, size_t output_size)
{
	if (output == NULL || output_size == 0)
		return -1;

	wchar_t wide[1024];
	DWORD result =
		GetCurrentDirectoryW((DWORD)(sizeof(wide) / sizeof(wide[0])), wide);
	if (result == 0 || result >= (DWORD)(sizeof(wide) / sizeof(wide[0])) ||
		!wide_to_utf8(wide, output, output_size)) {
		output[0] = '\0';
		return -1;
	}

	return 0;
}

static size_t skip_separators(const char *path, size_t length, size_t index)
{
	while (index < length && is_windows_separator(path[index]))
		index++;
	return index;
}

/*
 * Parse the \\?\ or \\.\ tail starting after the four prefix bytes.
 * Returns INVALID on malformed tails, otherwise fills prefix.
 */
static FunPlatformPathPrefixKind
classify_extended_tail(const char *path, size_t length, size_t tail,
					   bool allow_unc, FunPlatformPathPrefix *prefix)
{
	/* Extended UNC: \\?\UNC\server\share */
	if (allow_unc && length >= tail + 3 && path[tail] == 'U' &&
		path[tail + 1] == 'N' && path[tail + 2] == 'C') {
		size_t index = tail + 3;
		if (index >= length || !is_windows_separator(path[index]))
			return FUN_PLATFORM_PATH_PREFIX_INVALID;
		index++; /* skip separator after UNC */
		if (index >= length || is_windows_separator(path[index]))
			return FUN_PLATFORM_PATH_PREFIX_INVALID;
		size_t server_start = index;
		while (index < length && !is_windows_separator(path[index]))
			index++;
		if (index == server_start || index >= length)
			return FUN_PLATFORM_PATH_PREFIX_INVALID;
		index++; /* skip separator after server */
		if (index >= length || is_windows_separator(path[index]))
			return FUN_PLATFORM_PATH_PREFIX_INVALID;
		size_t share_start = index;
		while (index < length && !is_windows_separator(path[index]))
			index++;
		if (index == share_start)
			return FUN_PLATFORM_PATH_PREFIX_INVALID;
		prefix->kind = FUN_PLATFORM_PATH_PREFIX_EXTENDED_UNC;
		prefix->root_length = index;
		prefix->next_index = skip_separators(path, length, index);
		return prefix->kind;
	}

	/* Extended/device drive: \\?\X:\... or \\.\X:\... */
	if (length < tail + 3)
		return FUN_PLATFORM_PATH_PREFIX_INVALID;
	if (!is_ascii_letter(path[tail]) || path[tail + 1] != ':' ||
		!is_windows_separator(path[tail + 2]))
		return FUN_PLATFORM_PATH_PREFIX_INVALID;
	prefix->kind = allow_unc ? FUN_PLATFORM_PATH_PREFIX_EXTENDED_DRIVE :
							   FUN_PLATFORM_PATH_PREFIX_DEVICE_DRIVE;
	prefix->root_length = tail + 2;
	prefix->next_index = skip_separators(path, length, tail + 2);
	return prefix->kind;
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

	if (!is_windows_separator(path[0])) {
		/* Drive path: X:\... or X:/... */
		if (length >= 3 && is_ascii_letter(path[0]) && path[1] == ':' &&
			is_windows_separator(path[2])) {
			prefix->kind = FUN_PLATFORM_PATH_PREFIX_DRIVE;
			prefix->root_length = 2;
			prefix->next_index = skip_separators(path, length, 2);
		}
		/* Drive-relative (C:, C:foo, C:dir\file) and non-letter
		 * drive-like text stay relative components. */
		return prefix->kind;
	}

	if (length == 1 || !is_windows_separator(path[1])) {
		/* Rooted path: single leading separator, root NULL. */
		prefix->kind = FUN_PLATFORM_PATH_PREFIX_ROOTED;
		prefix->root_length = 0;
		prefix->next_index = 1;
		return prefix->kind;
	}

	/* Two leading separators: UNC / extended / device candidate. */
	if (length >= 3 && is_windows_separator(path[2]))
		return FUN_PLATFORM_PATH_PREFIX_INVALID;

	if (length >= 4 && (path[2] == '?' || path[2] == '.') &&
		is_windows_separator(path[3])) {
		return classify_extended_tail(path, length, 4, path[2] == '?', prefix);
	}

	/* UNC: \\server\share */
	if (length <= 2 || is_windows_separator(path[2]))
		return FUN_PLATFORM_PATH_PREFIX_INVALID;
	size_t index = 2;
	while (index < length && !is_windows_separator(path[index]))
		index++;
	if (index >= length || index == 2)
		return FUN_PLATFORM_PATH_PREFIX_INVALID;
	index++; /* skip separator after server */
	if (index >= length || is_windows_separator(path[index]))
		return FUN_PLATFORM_PATH_PREFIX_INVALID;
	size_t share_start = index;
	while (index < length && !is_windows_separator(path[index]))
		index++;
	if (index == share_start)
		return FUN_PLATFORM_PATH_PREFIX_INVALID;

	prefix->kind = FUN_PLATFORM_PATH_PREFIX_UNC;
	prefix->root_length = index;
	prefix->next_index = skip_separators(path, length, index);
	return prefix->kind;
}

void fun_platform_path_canonicalize_root(char *path, size_t root_length)
{
	if (path == NULL)
		return;
	for (size_t i = 0; i < root_length; i++) {
		if (path[i] == '/')
			path[i] = '\\';
	}
}

int fun_platform_path_current_root(char *output, size_t output_size)
{
	if (output == NULL || output_size == 0)
		return -1;
	output[0] = '\0';

#ifdef FUNDAMENTAL_TEST_PATH_HOOKS
	if (g_test_current_root_failure)
		return -1;
	if (g_test_current_root_set) {
		size_t i = 0;
		while (g_test_current_root[i] != '\0' && i + 1 < output_size) {
			output[i] = g_test_current_root[i];
			i++;
		}
		if (g_test_current_root[i] != '\0') {
			output[0] = '\0';
			return -1;
		}
		output[i] = '\0';
		return 0;
	}
#endif

	wchar_t wide_cwd[1024];
	DWORD result = GetCurrentDirectoryW(
		(DWORD)(sizeof(wide_cwd) / sizeof(wide_cwd[0])), wide_cwd);
	if (result == 0 ||
		result >= (DWORD)(sizeof(wide_cwd) / sizeof(wide_cwd[0])))
		return -1;
	char cwd[4096];
	if (!wide_to_utf8(wide_cwd, cwd, sizeof(cwd)))
		return -1;

	FunPlatformPathPrefix prefix;
	FunPlatformPathPrefixKind kind =
		fun_platform_path_classify_prefix(cwd, text_length(cwd), &prefix);
	if (kind == FUN_PLATFORM_PATH_PREFIX_DRIVE ||
		kind == FUN_PLATFORM_PATH_PREFIX_EXTENDED_DRIVE ||
		kind == FUN_PLATFORM_PATH_PREFIX_DEVICE_DRIVE ||
		kind == FUN_PLATFORM_PATH_PREFIX_UNC ||
		kind == FUN_PLATFORM_PATH_PREFIX_EXTENDED_UNC) {
		if (prefix.root_length == 0 || prefix.root_length >= output_size)
			return -1;
		/* Canonicalize forward slashes in the resolved root if any. */
		for (size_t i = 0; i < prefix.root_length; i++)
			output[i] = cwd[i] == '/' ? '\\' : cwd[i];
		output[prefix.root_length] = '\0';
		return 0;
	}

	return -1;
}
