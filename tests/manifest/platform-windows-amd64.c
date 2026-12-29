#include "platform.h"

#include <windows.h>

#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"

extern int test_main(void);

static void *win_halloc(size_t bytes)
{
	return HeapAlloc(GetProcessHeap(), 0, bytes);
}

static void win_hfree(void *pointer)
{
	if (pointer != NULL)
		HeapFree(GetProcessHeap(), 0, pointer);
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

static wchar_t *win_ext_from_utf8(const char *text)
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
	(void)context;
	voidResult copied = fun_string_copy(TEST_SCRATCH_DIR, out_dir, buf_size);
	return fun_error_is_ok(copied.error);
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
	if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
		if (DeleteFileW(ext))
			return TEST_STATUS_OK;
		DWORD last = GetLastError();
		return (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND) ?
				   TEST_STATUS_OK :
				   TEST_STATUS_FAIL;
	}
	size_t length = lstrlenW(ext);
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
				size_t name_length = lstrlenW(data.cFileName);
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
		(attrs & FILE_ATTRIBUTE_DIRECTORY) != 0)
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

int cli_main(int argc, const char **argv)
{
	(void)argc;
	(void)argv;
	return test_main();
}
