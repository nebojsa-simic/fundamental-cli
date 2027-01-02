#include "platform.h"

#include <windows.h>

#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"

extern int test_main(void);

#ifndef SYMBOLIC_LINK_FLAG_DIRECTORY
#define SYMBOLIC_LINK_FLAG_DIRECTORY 0x1
#endif
#ifndef SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
#define SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE 0x2
#endif
#ifndef FSCTL_SET_REPARSE_POINT
#define FSCTL_SET_REPARSE_POINT 0x000900A4u
#endif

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

static int win_utf8_from_wide(const wchar_t *wide, char *out, size_t cap)
{
	int written =
		WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)cap, NULL, NULL);
	return written > 0 ? 1 : 0;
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

static wchar_t *win_ext_from_utf8(const char *text)
{
	wchar_t *full = win_full_from_utf8(text);
	if (full == NULL)
		return NULL;
	size_t length = win_wlen(full);
	int is_unc = length >= 2 && full[0] == L'\\' && full[1] == L'\\';
	const wchar_t *prefix = is_unc ? L"\\\\?\\UNC\\" : L"\\\\?\\";
	size_t prefix_length = lstrlenW(prefix);
	size_t body_start = is_unc ? 2 : 0;
	size_t ext_length = prefix_length + (length - body_start);
	wchar_t *ext = (wchar_t *)win_halloc((ext_length + 1) * sizeof(wchar_t));
	if (ext == NULL) {
		win_hfree(full);
		return NULL;
	}
	lstrcpyW(ext, prefix);
	lstrcatW(ext, full + body_start);
	win_hfree(full);
	return ext;
}

bool test_platform_get_exe_dir(char *out_dir, size_t buf_size, void *context)
{
	const char *dir = context != NULL ? (const char *)context :
										TEST_SCRATCH_DIR;
	wchar_t *full = win_full_from_utf8(dir);
	if (full == NULL)
		return false;
	int ok = win_utf8_from_wide(full, out_dir, buf_size);
	win_hfree(full);
	return ok != 0;
}

static TestStatus win_remove_wide(const wchar_t *ext)
{
	DWORD attrs = GetFileAttributesW(ext);
	if (attrs == INVALID_FILE_ATTRIBUTES) {
		DWORD last = GetLastError();
		if (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND ||
			last == ERROR_INVALID_DRIVE || last == ERROR_BAD_NETPATH ||
			last == ERROR_BAD_NET_NAME)
			return TEST_STATUS_OK;
		return TEST_STATUS_FAIL;
	}
	if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
		BOOL ok = (attrs & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(ext) :
													   DeleteFileW(ext);
		return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
	}
	if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
		if (attrs & FILE_ATTRIBUTE_READONLY)
			SetFileAttributesW(ext, attrs & ~FILE_ATTRIBUTE_READONLY);
		if (DeleteFileW(ext))
			return TEST_STATUS_OK;
		DWORD last = GetLastError();
		return (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND) ?
				   TEST_STATUS_OK :
				   TEST_STATUS_FAIL;
	}
	size_t length = win_wlen(ext);
	wchar_t *search = (wchar_t *)win_halloc((length + 4) * sizeof(wchar_t));
	if (search == NULL)
		return TEST_STATUS_FAIL;
	lstrcpyW(search, ext);
	if (length > 0 && ext[length - 1] != L'\\')
		lstrcatW(search, L"\\");
	lstrcatW(search, L"*");
	WIN32_FIND_DATAW data;
	HANDLE find = FindFirstFileW(search, &data);
	win_hfree(search);
	if (find != INVALID_HANDLE_VALUE) {
		for (;;) {
			int is_dot =
				data.cFileName[0] == L'.' &&
				(data.cFileName[1] == L'\0' ||
				 (data.cFileName[1] == L'.' && data.cFileName[2] == L'\0'));
			if (!is_dot) {
				size_t name_length = win_wlen(data.cFileName);
				size_t child_length = length + 2 + name_length;
				wchar_t *child =
					(wchar_t *)win_halloc((child_length + 1) * sizeof(wchar_t));
				if (child == NULL) {
					FindClose(find);
					return TEST_STATUS_FAIL;
				}
				lstrcpyW(child, ext);
				if (length > 0 && ext[length - 1] != L'\\')
					lstrcatW(child, L"\\");
				lstrcatW(child, data.cFileName);
				TestStatus status = win_remove_wide(child);
				win_hfree(child);
				if (status != TEST_STATUS_OK) {
					FindClose(find);
					return status;
				}
			}
			if (!FindNextFileW(find, &data))
				break;
		}
		FindClose(find);
	}
	if (RemoveDirectoryW(ext))
		return TEST_STATUS_OK;
	DWORD last = GetLastError();
	return (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND) ?
			   TEST_STATUS_OK :
			   TEST_STATUS_FAIL;
}

TestStatus test_platform_remove_tree(const char *path)
{
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	TestStatus status = win_remove_wide(ext);
	win_hfree(ext);
	return status;
}

TestStatus test_platform_make_dir(const char *path)
{
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	BOOL created = CreateDirectoryW(ext, NULL);
	TestStatus status = TEST_STATUS_OK;
	if (!created && GetLastError() != ERROR_ALREADY_EXISTS)
		status = TEST_STATUS_FAIL;
	win_hfree(ext);
	return status;
}

TestStatus test_platform_make_dirs(const char *path)
{
	char buffer[4096];
	if (fun_error_is_error(fun_string_copy(path, buffer, sizeof(buffer)).error))
		return TEST_STATUS_FAIL;
	size_t length = (size_t)fun_string_length(buffer);
	for (size_t i = 1; i <= length; i++) {
		int separator = (i < length && (buffer[i] == '/' || buffer[i] == '\\'));
		if (i != length && !separator)
			continue;
		char saved = buffer[i];
		buffer[i] = '\0';
		if (buffer[0] != '\0') {
			wchar_t *ext = win_ext_from_utf8(buffer);
			if (ext == NULL) {
				buffer[i] = saved;
				return TEST_STATUS_FAIL;
			}
			BOOL created = CreateDirectoryW(ext, NULL);
			DWORD last = created ? 0 : GetLastError();
			win_hfree(ext);
			if (!created && last != ERROR_ALREADY_EXISTS) {
				buffer[i] = saved;
				return TEST_STATUS_FAIL;
			}
		}
		buffer[i] = saved;
	}
	return TEST_STATUS_OK;
}

TestStatus test_platform_prepare_work(void)
{
	if (test_platform_remove_tree(TEST_SCRATCH_DIR) != TEST_STATUS_OK)
		return TEST_STATUS_FAIL;
	return test_platform_make_dir(TEST_SCRATCH_DIR);
}

TestStatus test_platform_cleanup_work(void)
{
	return test_platform_remove_tree(TEST_SCRATCH_DIR);
}

TestStatus test_platform_is_directory(const char *path, int *is_directory)
{
	*is_directory = 0;
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	DWORD attrs = GetFileAttributesW(ext);
	win_hfree(ext);
	if (attrs != INVALID_FILE_ATTRIBUTES &&
		(attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
		(attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
		*is_directory = 1;
	return TEST_STATUS_OK;
}

TestStatus test_platform_file_exists(const char *path, int *exists)
{
	*exists = 0;
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	DWORD attrs = GetFileAttributesW(ext);
	win_hfree(ext);
	if (attrs != INVALID_FILE_ATTRIBUTES)
		*exists = 1;
	return TEST_STATUS_OK;
}

TestStatus test_platform_path_kind(const char *path, TestPathKind *kind)
{
	*kind = TEST_PATH_MISSING;
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	DWORD attrs = GetFileAttributesW(ext);
	win_hfree(ext);
	if (attrs == INVALID_FILE_ATTRIBUTES)
		return TEST_STATUS_OK;
	if (attrs & FILE_ATTRIBUTE_REPARSE_POINT)
		*kind = TEST_PATH_SYMLINK_OR_REPARSE;
	else if (attrs & FILE_ATTRIBUTE_DIRECTORY)
		*kind = TEST_PATH_DIRECTORY;
	else
		*kind = TEST_PATH_REGULAR_FILE;
	return TEST_STATUS_OK;
}

TestStatus test_platform_get_cwd(char *out, size_t cap)
{
	wchar_t *wide = (wchar_t *)win_halloc(32768 * sizeof(wchar_t));
	if (wide == NULL)
		return TEST_STATUS_FAIL;
	DWORD length = GetCurrentDirectoryW(32768, wide);
	if (length == 0 || length >= 32768) {
		win_hfree(wide);
		return TEST_STATUS_FAIL;
	}
	int ok = win_utf8_from_wide(wide, out, cap);
	win_hfree(wide);
	if (!ok)
		return TEST_STATUS_FAIL;
	for (size_t i = 0; out[i] != '\0'; i++)
		if (out[i] == '\\')
			out[i] = '/';
	return TEST_STATUS_OK;
}

TestStatus test_platform_set_cwd(const char *path)
{
	wchar_t *wide = win_wide_from_utf8(path);
	if (wide == NULL)
		return TEST_STATUS_FAIL;
	BOOL ok = SetCurrentDirectoryW(wide);
	win_hfree(wide);
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_is_executable(const char *path, int *is_executable)
{
	*is_executable = 0;
	int exists = 0;
	TestStatus status = test_platform_file_exists(path, &exists);
	if (status != TEST_STATUS_OK)
		return status;
	if (exists)
		*is_executable = 1;
	return TEST_STATUS_OK;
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
								   size_t *out_size)
{
	*out_size = 0;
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
	LARGE_INTEGER size;
	if (!GetFileSizeEx(handle, &size) || size.QuadPart < 0 ||
		(uint64_t)size.QuadPart > (uint64_t)cap) {
		CloseHandle(handle);
		return TEST_STATUS_FAIL;
	}
	size_t total = (size_t)size.QuadPart;
	size_t offset = 0;
	int ok = 1;
	while (offset < total) {
		size_t remaining = total - offset;
		DWORD amount = remaining > 0x1000000u ? 0x1000000u : (DWORD)remaining;
		DWORD got = 0;
		if (!ReadFile(handle, out + offset, amount, &got, NULL) || got == 0) {
			ok = 0;
			break;
		}
		offset += got;
	}
	CloseHandle(handle);
	if (!ok)
		return TEST_STATUS_FAIL;
	*out_size = total;
	return TEST_STATUS_OK;
}

TestStatus test_platform_file_equals_bytes(const char *path, const void *data,
										   size_t size, int *equal)
{
	*equal = 0;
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
	LARGE_INTEGER file_size;
	if (!GetFileSizeEx(handle, &file_size)) {
		CloseHandle(handle);
		return TEST_STATUS_FAIL;
	}
	if (file_size.QuadPart < 0 ||
		(uint64_t)file_size.QuadPart != (uint64_t)size) {
		CloseHandle(handle);
		*equal = 0;
		return TEST_STATUS_OK;
	}
	unsigned char buffer[4096];
	size_t offset = 0;
	int same = 1;
	while (offset < size) {
		size_t remaining = size - offset;
		DWORD amount = remaining > sizeof(buffer) ? (DWORD)sizeof(buffer) :
													(DWORD)remaining;
		DWORD got = 0;
		if (!ReadFile(handle, buffer, amount, &got, NULL) || got != amount) {
			same = 0;
			break;
		}
		int32_tResult compared = fun_memory_compare(
			(void *)((const unsigned char *)data + offset), buffer, got);
		if (fun_error_is_error(compared.error) || compared.value != 0) {
			same = 0;
			break;
		}
		offset += got;
	}
	CloseHandle(handle);
	*equal = same;
	return TEST_STATUS_OK;
}

static TestCreateResult win_create_dir_symlink(const char *link_path,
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
	if (ok)
		result.status = TEST_STATUS_OK;
	else if (last == ERROR_PRIVILEGE_NOT_HELD)
		result.status = TEST_STATUS_SKIP;
	return result;
}

static TestCreateResult win_create_junction(const char *junction_path,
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

TestCreateResult test_platform_create_dir_link(const char *link_path,
											   const char *target)
{
	TestCreateResult result = win_create_dir_symlink(link_path, target);
	if (result.status == TEST_STATUS_OK)
		return result;
	return win_create_junction(link_path, target);
}

static TestCreateResult win_create_file_symlink(const char *link_path,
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
	for (size_t i = 0; target_wide[i] != L'\0'; i++) {
		if (target_wide[i] == L'/')
			target_wide[i] = L'\\';
	}
	BOOL ok = CreateSymbolicLinkW(link_ext, target_wide,
								  SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE);
	DWORD last = ok ? 0 : GetLastError();
	if (!ok && last == ERROR_INVALID_PARAMETER) {
		ok = CreateSymbolicLinkW(link_ext, target_wide, 0);
		last = ok ? 0 : GetLastError();
	}
	win_hfree(link_ext);
	win_hfree(target_wide);
	if (ok)
		result.status = TEST_STATUS_OK;
	else if (last == ERROR_PRIVILEGE_NOT_HELD)
		result.status = TEST_STATUS_SKIP;
	return result;
}

TestCreateResult test_platform_create_file_link(const char *link_path,
												const char *target)
{
	return win_create_file_symlink(link_path, target);
}

TestStatus test_platform_make_file_readonly(const char *path)
{
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	DWORD attrs = GetFileAttributesW(ext);
	if (attrs == INVALID_FILE_ATTRIBUTES ||
		(attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
		win_hfree(ext);
		return TEST_STATUS_FAIL;
	}
	BOOL set = SetFileAttributesW(ext, attrs | FILE_ATTRIBUTE_READONLY);
	if (!set) {
		win_hfree(ext);
		return TEST_STATUS_FAIL;
	}
	HANDLE probe = CreateFileW(ext, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
							   FILE_ATTRIBUTE_NORMAL, NULL);
	TestStatus status = TEST_STATUS_FAIL;
	if (probe != INVALID_HANDLE_VALUE) {
		CloseHandle(probe);
		SetFileAttributesW(ext, attrs);
		status = TEST_STATUS_SKIP;
	} else if (GetLastError() == ERROR_ACCESS_DENIED) {
		status = TEST_STATUS_OK;
	} else {
		SetFileAttributesW(ext, attrs);
	}
	win_hfree(ext);
	return status;
}

TestStatus test_platform_restore_file_writable(const char *path)
{
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	DWORD attrs = GetFileAttributesW(ext);
	if (attrs == INVALID_FILE_ATTRIBUTES) {
		win_hfree(ext);
		return TEST_STATUS_FAIL;
	}
	BOOL ok = SetFileAttributesW(ext, attrs & ~FILE_ATTRIBUTE_READONLY);
	win_hfree(ext);
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

int cli_main(int argc, const char **argv)
{
	(void)argc;
	(void)argv;
	return test_main();
}
