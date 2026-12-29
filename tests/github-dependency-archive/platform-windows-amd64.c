#include "platform.h"

#include <windows.h>

extern int test_main(void);
extern void fun_arch_set_envp(const char **envp);

#ifndef SYMBOLIC_LINK_FLAG_DIRECTORY
#define SYMBOLIC_LINK_FLAG_DIRECTORY 0x1
#endif
#ifndef SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
#define SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE 0x2
#endif
#ifndef FSCTL_SET_REPARSE_POINT
#define FSCTL_SET_REPARSE_POINT 0x000900A4u
#endif

#define WIN_TEST_REPARSE_TAG_MOUNT_POINT 0xA0000003u

static const char *g_config_env[3];
static const char *g_config_empty_env[1] = { NULL };

static void *win_halloc(size_t bytes)
{
	return HeapAlloc(GetProcessHeap(), 0, bytes);
}

static void win_hfree(void *pointer)
{
	if (pointer != NULL)
		HeapFree(GetProcessHeap(), 0, pointer);
}

static size_t win_wlen(const wchar_t *text)
{
	size_t length = 0;
	while (text[length] != L'\0')
		length++;
	return length;
}

static wchar_t *win_wide_from_utf8(const char *text)
{
	int needed = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
	if (needed <= 0)
		return NULL;
	wchar_t *out = (wchar_t *)win_halloc((size_t)needed * sizeof(wchar_t));
	if (out == NULL)
		return NULL;
	if (MultiByteToWideChar(CP_UTF8, 0, text, -1, out, needed) != needed) {
		win_hfree(out);
		return NULL;
	}
	return out;
}

static wchar_t *win_full_from_utf8(const char *text)
{
	wchar_t *input = win_wide_from_utf8(text);
	if (input == NULL)
		return NULL;
	DWORD capacity = 32768;
	wchar_t *full = (wchar_t *)win_halloc((size_t)capacity * sizeof(wchar_t));
	if (full == NULL) {
		win_hfree(input);
		return NULL;
	}
	DWORD length = GetFullPathNameW(input, capacity, full, NULL);
	win_hfree(input);
	if (length == 0 || length >= capacity) {
		win_hfree(full);
		return NULL;
	}
	full[length] = L'\0';
	return full;
}

static wchar_t *win_ext_from_full(const wchar_t *full, size_t length)
{
	int is_unc = length >= 2 && full[0] == L'\\' && full[1] == L'\\';
	size_t prefix_length = is_unc ? 8 : 4;
	size_t ext_length = prefix_length + (is_unc ? length - 2 : length);
	wchar_t *ext = (wchar_t *)win_halloc((ext_length + 1) * sizeof(wchar_t));
	if (ext == NULL)
		return NULL;
	size_t position = 0;
	if (is_unc) {
		static const wchar_t prefix[8] = { L'\\', L'\\', L'?', L'\\',
										   L'U',  L'N',	 L'C', L'\\' };
		for (size_t i = 0; i < 8; i++)
			ext[position++] = prefix[i];
		for (size_t i = 2; i < length; i++)
			ext[position++] = full[i];
	} else {
		static const wchar_t prefix[4] = { L'\\', L'\\', L'?', L'\\' };
		for (size_t i = 0; i < 4; i++)
			ext[position++] = prefix[i];
		for (size_t i = 0; i < length; i++)
			ext[position++] = full[i];
	}
	ext[position] = L'\0';
	return ext;
}

static wchar_t *win_ext_from_utf8(const char *text)
{
	wchar_t *full = win_full_from_utf8(text);
	if (full == NULL)
		return NULL;
	wchar_t *ext = win_ext_from_full(full, win_wlen(full));
	win_hfree(full);
	return ext;
}

static int win_utf8_from_wide(const wchar_t *wide, char *out, size_t cap)
{
	int written =
		WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)cap, NULL, NULL);
	if (written <= 0)
		return 0;
	return 1;
}

TestCapability test_platform_capability(TestCapabilityId capability)
{
	TestCapability result;
	result.applicable = 0;
	result.available = 0;
	switch (capability) {
	case TEST_CAP_SYMLINK_CREATE:
	case TEST_CAP_JUNCTION_CREATE:
		result.applicable = 1;
		result.available = 1;
		break;
	default:
		break;
	}
	return result;
}

TestStatus test_platform_set_config_env(const char *name, const char *cpu)
{
	static char name_env[256];
	static char cpu_env[128];
	if (name == NULL || cpu == NULL)
		return TEST_STATUS_FAIL;
	size_t name_length = 0;
	while (name[name_length] != '\0')
		name_length++;
	size_t cpu_length = 0;
	while (cpu[cpu_length] != '\0')
		cpu_length++;
	if (name_length + 10 > sizeof(name_env) || cpu_length + 9 > sizeof(cpu_env))
		return TEST_STATUS_FAIL;
	static const char name_prefix[] = "FUN_NAME=";
	static const char cpu_prefix[] = "FUN_CPU=";
	for (size_t i = 0; i < 9; i++)
		name_env[i] = name_prefix[i];
	for (size_t i = 0; i <= name_length; i++)
		name_env[9 + i] = name[i];
	for (size_t i = 0; i < 8; i++)
		cpu_env[i] = cpu_prefix[i];
	for (size_t i = 0; i <= cpu_length; i++)
		cpu_env[8 + i] = cpu[i];
	g_config_env[0] = name_env;
	g_config_env[1] = cpu_env;
	g_config_env[2] = NULL;
	fun_arch_set_envp(g_config_env);
	return TEST_STATUS_OK;
}

void test_platform_clear_config_env(void)
{
	fun_arch_set_envp(g_config_empty_env);
}

static int win_helper_remove_wide(const wchar_t *ext)
{
	DWORD attrs = GetFileAttributesW(ext);
	if (attrs == INVALID_FILE_ATTRIBUTES) {
		DWORD last = GetLastError();
		if (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND ||
			last == ERROR_INVALID_DRIVE || last == ERROR_BAD_NETPATH ||
			last == ERROR_BAD_NET_NAME)
			return 1;
		return 0;
	}
	if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
		BOOL ok;
		if (attrs & FILE_ATTRIBUTE_DIRECTORY)
			ok = RemoveDirectoryW(ext);
		else
			ok = DeleteFileW(ext);
		if (ok)
			return 1;
		DWORD last = GetLastError();
		return (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND) ?
				   1 :
				   0;
	}
	size_t length = win_wlen(ext);
	if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
		wchar_t *search = (wchar_t *)win_halloc((length + 4) * sizeof(wchar_t));
		if (search == NULL)
			return 0;
		size_t position = 0;
		for (size_t i = 0; i < length; i++)
			search[position++] = ext[i];
		if (length > 0 && ext[length - 1] != L'\\')
			search[position++] = L'\\';
		search[position++] = L'*';
		search[position] = L'\0';
		WIN32_FIND_DATAW data;
		HANDLE find = FindFirstFileW(search, &data);
		win_hfree(search);
		if (find != INVALID_HANDLE_VALUE) {
			int ok = 1;
			for (;;) {
				int is_dot =
					data.cFileName[0] == L'.' &&
					(data.cFileName[1] == L'\0' ||
					 (data.cFileName[1] == L'.' && data.cFileName[2] == L'\0'));
				if (!is_dot) {
					size_t name_length = win_wlen(data.cFileName);
					wchar_t *child = (wchar_t *)win_halloc(
						(length + 2 + name_length) * sizeof(wchar_t));
					if (child == NULL) {
						ok = 0;
						break;
					}
					size_t child_position = 0;
					for (size_t i = 0; i < length; i++)
						child[child_position++] = ext[i];
					if (length == 0 || ext[length - 1] != L'\\')
						child[child_position++] = L'\\';
					for (size_t i = 0; i < name_length; i++)
						child[child_position++] = data.cFileName[i];
					child[child_position] = L'\0';
					if (!win_helper_remove_wide(child)) {
						win_hfree(child);
						ok = 0;
						break;
					}
					win_hfree(child);
				}
				if (!FindNextFileW(find, &data))
					break;
			}
			FindClose(find);
			if (!ok)
				return 0;
		} else {
			DWORD last = GetLastError();
			if (last != ERROR_FILE_NOT_FOUND && last != ERROR_PATH_NOT_FOUND)
				return 0;
		}
		if (RemoveDirectoryW(ext))
			return 1;
		DWORD last = GetLastError();
		return (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND) ?
				   1 :
				   0;
	}
	if (DeleteFileW(ext))
		return 1;
	DWORD last = GetLastError();
	return (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND) ? 1 :
																			0;
}

TestStatus test_platform_remove_tree(const char *path)
{
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	int ok = win_helper_remove_wide(ext);
	win_hfree(ext);
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_prepare_work(void)
{
	if (test_platform_remove_tree("work") != TEST_STATUS_OK)
		return TEST_STATUS_FAIL;
	return test_platform_make_dirs("work");
}

TestStatus test_platform_cleanup_work(void)
{
	return test_platform_remove_tree("work");
}

TestStatus test_platform_get_cwd(char *out, size_t cap)
{
	wchar_t buffer[4096];
	DWORD length = GetCurrentDirectoryW(4096, buffer);
	if (length == 0 || length >= 4096)
		return TEST_STATUS_FAIL;
	WideCharToMultiByte(CP_UTF8, 0, buffer, -1, out, (int)cap, NULL, NULL);
	return TEST_STATUS_OK;
}

TestStatus test_platform_set_cwd(const char *path)
{
	wchar_t *full = win_full_from_utf8(path);
	if (full == NULL)
		return TEST_STATUS_FAIL;
	BOOL ok = SetCurrentDirectoryW(full);
	win_hfree(full);
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

static int win_helper_make_dirs(const wchar_t *full)
{
	size_t length = win_wlen(full);
	size_t start = 0;
	if (length >= 2 && full[0] == L'\\' && full[1] == L'\\') {
		size_t position = 2;
		int skip = 2;
		while (position < length) {
			while (position < length && full[position] == L'\\')
				position++;
			size_t component_start = position;
			while (position < length && full[position] != L'\\')
				position++;
			if (position > component_start) {
				if (skip > 0) {
					skip--;
					if (skip == 0)
						break;
				}
			} else {
				break;
			}
		}
		start = position;
		if (start < length && full[start] == L'\\')
			start++;
	} else if (length >= 2 &&
			   ((full[0] >= L'A' && full[0] <= L'Z') ||
				(full[0] >= L'a' && full[0] <= L'z')) &&
			   full[1] == L':') {
		start = (length >= 3 && full[2] == L'\\') ? 3 : 2;
	}
	wchar_t *buffer = (wchar_t *)win_halloc((length + 1) * sizeof(wchar_t));
	if (buffer == NULL)
		return 0;
	for (size_t i = 0; i < length; i++)
		buffer[i] = full[i];
	buffer[length] = L'\0';
	int ok = 1;
	for (size_t i = start; i <= length; i++) {
		if (i != length && buffer[i] != L'\\')
			continue;
		if (i == start && i == length)
			break;
		if (i > start && buffer[i - 1] == L'\\' && i != length)
			continue;
		wchar_t *ext = win_ext_from_full(buffer, i);
		if (ext == NULL) {
			ok = 0;
			break;
		}
		if (!CreateDirectoryW(ext, NULL)) {
			DWORD last = GetLastError();
			if (last != ERROR_ALREADY_EXISTS && last != ERROR_FILE_EXISTS) {
				win_hfree(ext);
				ok = 0;
				break;
			}
		}
		win_hfree(ext);
		if (i == length)
			break;
	}
	win_hfree(buffer);
	return ok;
}

TestStatus test_platform_make_dirs(const char *path)
{
	wchar_t *full = win_full_from_utf8(path);
	if (full == NULL)
		return TEST_STATUS_FAIL;
	int ok = win_helper_make_dirs(full);
	win_hfree(full);
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_write_file(const char *path, const void *data,
									size_t size)
{
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	HANDLE handle = CreateFileW(ext, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
								FILE_ATTRIBUTE_NORMAL, NULL);
	win_hfree(ext);
	if (handle == INVALID_HANDLE_VALUE)
		return TEST_STATUS_FAIL;
	const unsigned char *bytes = (const unsigned char *)data;
	size_t offset = 0;
	int ok = 1;
	while (offset < size) {
		size_t amount = size - offset;
		if (amount > 0x1000000u)
			amount = 0x1000000u;
		DWORD written = 0;
		if (!WriteFile(handle, bytes + offset, (DWORD)amount, &written, NULL) ||
			written == 0) {
			ok = 0;
			break;
		}
		offset += written;
	}
	CloseHandle(handle);
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_read_file(const char *path, char *out, size_t cap,
								   size_t *out_length)
{
	if (cap == 0)
		return TEST_STATUS_FAIL;
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	HANDLE handle = CreateFileW(ext, GENERIC_READ, FILE_SHARE_READ, NULL,
								OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	win_hfree(ext);
	if (handle == INVALID_HANDLE_VALUE)
		return TEST_STATUS_FAIL;
	size_t total = 0;
	int ok = 1;
	for (;;) {
		if (total + 1 >= cap) {
			char extra;
			DWORD got = 0;
			if (!ReadFile(handle, &extra, 1, &got, NULL) || got != 0)
				ok = 0;
			break;
		}
		DWORD got = 0;
		size_t available = cap - 1 - total;
		DWORD want = available > 0x1000000u ? 0x1000000u : (DWORD)available;
		if (!ReadFile(handle, out + total, want, &got, NULL)) {
			ok = 0;
			break;
		}
		if (got == 0)
			break;
		total += (size_t)got;
	}
	CloseHandle(handle);
	if (!ok)
		return TEST_STATUS_FAIL;
	out[total] = '\0';
	if (out_length != NULL)
		*out_length = total;
	return TEST_STATUS_OK;
}

TestStatus test_platform_file_equals_bytes(const char *path, const void *data,
										   size_t size, int *equal)
{
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	HANDLE handle =
		CreateFileW(ext, GENERIC_READ,
					FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
					NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	win_hfree(ext);
	if (handle == INVALID_HANDLE_VALUE)
		return TEST_STATUS_FAIL;
	const unsigned char *expected = (const unsigned char *)data;
	unsigned char chunk[8192];
	size_t offset = 0;
	int result = 1;
	int ok = 1;
	for (;;) {
		DWORD read_count = 0;
		if (!ReadFile(handle, chunk, sizeof(chunk), &read_count, NULL)) {
			ok = 0;
			break;
		}
		if (read_count == 0)
			break;
		if (offset + (size_t)read_count > size) {
			result = 0;
			break;
		}
		for (DWORD i = 0; i < read_count; i++) {
			if (chunk[i] != expected[offset + i]) {
				result = 0;
				break;
			}
		}
		if (!result)
			break;
		offset += read_count;
	}
	CloseHandle(handle);
	if (!ok)
		return TEST_STATUS_FAIL;
	if (result && offset != size)
		result = 0;
	if (equal != NULL)
		*equal = result;
	return TEST_STATUS_OK;
}

TestStatus test_platform_path_kind(const char *path, TestPathKind *kind)
{
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	SetLastError(0);
	DWORD attrs = GetFileAttributesW(ext);
	DWORD last = attrs == INVALID_FILE_ATTRIBUTES ? GetLastError() : 0;
	win_hfree(ext);
	if (attrs == INVALID_FILE_ATTRIBUTES) {
		if (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND ||
			last == ERROR_INVALID_DRIVE || last == ERROR_BAD_NETPATH ||
			last == ERROR_BAD_NET_NAME || last == ERROR_INVALID_NAME) {
			*kind = TEST_PATH_MISSING;
			return TEST_STATUS_OK;
		}
		return TEST_STATUS_FAIL;
	}
	if (attrs & FILE_ATTRIBUTE_REPARSE_POINT)
		*kind = TEST_PATH_SYMLINK_OR_REPARSE;
	else if (attrs & FILE_ATTRIBUTE_DIRECTORY)
		*kind = TEST_PATH_DIRECTORY;
	else
		*kind = TEST_PATH_REGULAR_FILE;
	return TEST_STATUS_OK;
}

TestStatus test_platform_dir_has_prefix(const char *directory,
										const char *prefix, int *found)
{
	*found = 0;
	wchar_t *ext = win_ext_from_utf8(directory);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	size_t length = win_wlen(ext);
	wchar_t *search = (wchar_t *)win_halloc((length + 4) * sizeof(wchar_t));
	if (search == NULL) {
		win_hfree(ext);
		return TEST_STATUS_FAIL;
	}
	size_t position = 0;
	for (size_t i = 0; i < length; i++)
		search[position++] = ext[i];
	if (length > 0 && ext[length - 1] != L'\\')
		search[position++] = L'\\';
	search[position++] = L'*';
	search[position] = L'\0';
	win_hfree(ext);
	WIN32_FIND_DATAW data;
	HANDLE find = FindFirstFileW(search, &data);
	win_hfree(search);
	if (find == INVALID_HANDLE_VALUE) {
		DWORD last = GetLastError();
		if (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND ||
			last == ERROR_INVALID_DRIVE || last == ERROR_BAD_NETPATH ||
			last == ERROR_BAD_NET_NAME || last == ERROR_INVALID_NAME)
			return TEST_STATUS_OK;
		return TEST_STATUS_FAIL;
	}
	size_t prefix_length = 0;
	while (prefix[prefix_length] != '\0')
		prefix_length++;
	TestStatus result = TEST_STATUS_OK;
	for (;;) {
		int is_dot =
			data.cFileName[0] == L'.' &&
			(data.cFileName[1] == L'\0' ||
			 (data.cFileName[1] == L'.' && data.cFileName[2] == L'\0'));
		if (!is_dot) {
			char name[1024];
			int written = WideCharToMultiByte(CP_UTF8, 0, data.cFileName, -1,
											  name, sizeof(name), NULL, NULL);
			if (written > 0) {
				size_t name_length = (size_t)(written - 1);
				if (name_length >= prefix_length) {
					int match = 1;
					for (size_t i = 0; i < prefix_length; i++) {
						if (name[i] != prefix[i]) {
							match = 0;
							break;
						}
					}
					if (match) {
						*found = 1;
						break;
					}
				}
			}
		}
		SetLastError(0);
		if (!FindNextFileW(find, &data)) {
			DWORD last = GetLastError();
			if (last != ERROR_NO_MORE_FILES)
				result = TEST_STATUS_FAIL;
			break;
		}
	}
	FindClose(find);
	return result;
}

TestCreateResult test_platform_create_dir_symlink(const char *link_path,
												  const char *target)
{
	TestCreateResult result;
	result.status = TEST_STATUS_FAIL;
	wchar_t *link_ext = win_ext_from_utf8(link_path);
	wchar_t *target_wide = win_wide_from_utf8(target);
	if (link_ext == NULL || target_wide == NULL) {
		win_hfree(link_ext);
		win_hfree(target_wide);
		return result;
	}
	BOOL ok =
		CreateSymbolicLinkW(link_ext, target_wide,
							SYMBOLIC_LINK_FLAG_DIRECTORY |
								SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE);
	DWORD last = ok ? 0 : GetLastError();
	if (!ok && last == ERROR_INVALID_PARAMETER) {
		ok = CreateSymbolicLinkW(link_ext, target_wide,
								 SYMBOLIC_LINK_FLAG_DIRECTORY);
		last = ok ? 0 : GetLastError();
	}
	win_hfree(link_ext);
	win_hfree(target_wide);
	if (ok) {
		result.status = TEST_STATUS_OK;
	} else if (last == ERROR_PRIVILEGE_NOT_HELD) {
		result.status = TEST_STATUS_SKIP;
	}
	return result;
}

TestCreateResult test_platform_create_junction(const char *junction_path,
											   const char *target)
{
	TestCreateResult result;
	result.status = TEST_STATUS_FAIL;
	wchar_t *junction_ext = win_ext_from_utf8(junction_path);
	wchar_t *target_full = win_full_from_utf8(target);
	if (junction_ext == NULL || target_full == NULL) {
		win_hfree(junction_ext);
		win_hfree(target_full);
		return result;
	}
	if (!CreateDirectoryW(junction_ext, NULL)) {
		DWORD last = GetLastError();
		if (last != ERROR_ALREADY_EXISTS && last != ERROR_FILE_EXISTS) {
			win_hfree(junction_ext);
			win_hfree(target_full);
			return result;
		}
	}
	HANDLE handle = CreateFileW(
		junction_ext, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
		FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (handle == INVALID_HANDLE_VALUE) {
		win_hfree(junction_ext);
		win_hfree(target_full);
		return result;
	}
	size_t target_chars = win_wlen(target_full);
	size_t substitute_chars = 4 + target_chars;
	size_t print_chars = target_chars;
	size_t path_chars = substitute_chars + 1 + print_chars + 1;
	size_t reparse_data_length = 8 + path_chars * sizeof(wchar_t);
	size_t total = 8 + reparse_data_length;
	unsigned char *buffer =
		(unsigned char *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
	int ok = 0;
	if (buffer != NULL) {
		buffer[0] = 0x03;
		buffer[1] = 0x00;
		buffer[2] = 0x00;
		buffer[3] = 0xA0;
		buffer[4] = (unsigned char)(reparse_data_length & 0xFF);
		buffer[5] = (unsigned char)((reparse_data_length >> 8) & 0xFF);
		buffer[6] = 0;
		buffer[7] = 0;
		buffer[8] = 0;
		buffer[9] = 0;
		unsigned short substitute_bytes =
			(unsigned short)(substitute_chars * 2);
		buffer[10] = (unsigned char)(substitute_bytes & 0xFF);
		buffer[11] = (unsigned char)((substitute_bytes >> 8) & 0xFF);
		unsigned short print_offset =
			(unsigned short)((substitute_chars + 1) * 2);
		buffer[12] = (unsigned char)(print_offset & 0xFF);
		buffer[13] = (unsigned char)((print_offset >> 8) & 0xFF);
		unsigned short print_bytes = (unsigned short)(print_chars * 2);
		buffer[14] = (unsigned char)(print_bytes & 0xFF);
		buffer[15] = (unsigned char)((print_bytes >> 8) & 0xFF);
		wchar_t *path_buffer = (wchar_t *)(buffer + 16);
		size_t position = 0;
		path_buffer[position++] = L'\\';
		path_buffer[position++] = L'?';
		path_buffer[position++] = L'?';
		path_buffer[position++] = L'\\';
		for (size_t i = 0; i < target_chars; i++)
			path_buffer[position++] = target_full[i];
		path_buffer[position++] = L'\0';
		for (size_t i = 0; i < target_chars; i++)
			path_buffer[position++] = target_full[i];
		path_buffer[position++] = L'\0';
		DWORD returned = 0;
		ok = DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, buffer,
							 (DWORD)total, NULL, 0, &returned, NULL) != 0;
		HeapFree(GetProcessHeap(), 0, buffer);
	}
	CloseHandle(handle);
	win_hfree(junction_ext);
	win_hfree(target_full);
	if (ok)
		result.status = TEST_STATUS_OK;
	return result;
}

TestStatus test_platform_get_absolute(const char *path, char *out, size_t cap)
{
	wchar_t *full = win_full_from_utf8(path);
	if (full == NULL)
		return TEST_STATUS_FAIL;
	int ok = win_utf8_from_wide(full, out, cap);
	win_hfree(full);
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

int cli_main(int argc, const char **argv)
{
	(void)argc;
	(void)argv;
	return test_main();
}
