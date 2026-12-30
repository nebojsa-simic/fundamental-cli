#include "platform.h"

#include <windows.h>

#include "fundamental/async/async.h"
#include "fundamental/config/config.h"
#include "fundamental/error/error.h"
#include "fundamental/memory/memory.h"
#include "fundamental/process/process.h"
#include "fundamental/string/string.h"

extern int test_main(void);
extern const char **fun_arch_get_envp(void);
extern void fun_arch_set_envp(const char **envp);

static char g_work_abs[2048];
static const char **g_saved_envp = NULL;
static const char *g_mock_env[3];
static const char *g_empty_env[1] = { NULL };
static char g_name_env[256];
static char g_cpu_env[128];
static wchar_t *g_saved_path = NULL;
static int g_saved_path_present = 0;
static int g_path_modified = 0;
static int g_env_active = 0;
static int g_initial_git_available = 0;
static int g_hide_git = 0;

static void *win_halloc(size_t bytes)
{
	return HeapAlloc(GetProcessHeap(), 0, bytes);
}

static void win_hfree(void *pointer)
{
	if (pointer != NULL)
		HeapFree(GetProcessHeap(), 0, pointer);
}

static size_t win_text_len(const char *text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

static int win_text_copy(char *out, size_t cap, const char *text)
{
	size_t length = win_text_len(text);
	if (length + 1 > cap)
		return 0;
	for (size_t i = 0; i <= length; i++)
		out[i] = text[i];
	return 1;
}

static int win_text_join(char *out, size_t cap, const char *left,
						 const char *right)
{
	size_t left_len = win_text_len(left);
	size_t right_len = win_text_len(right);
	if (left_len + right_len + 1 > cap)
		return 0;
	for (size_t i = 0; i < left_len; i++)
		out[i] = left[i];
	for (size_t i = 0; i <= right_len; i++)
		out[left_len + i] = right[i];
	return 1;
}

static int win_text_starts(const char *text, const char *prefix)
{
	size_t i = 0;
	while (prefix[i] != '\0') {
		if (text[i] != prefix[i])
			return 0;
		i++;
	}
	return 1;
}

static int win_text_equal(const char *left, const char *right)
{
	return fun_string_compare((String)left, (String)right) == 0;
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
	size_t prefix_length = win_wlen(prefix);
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

static int win_is_missing_error(DWORD last)
{
	return last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND ||
		   last == ERROR_INVALID_DRIVE || last == ERROR_BAD_NETPATH ||
		   last == ERROR_BAD_NET_NAME || last == ERROR_INVALID_NAME;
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
		return win_is_missing_error(last) ? TEST_STATUS_OK : TEST_STATUS_FAIL;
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
		return win_is_missing_error(last) ? TEST_STATUS_OK : TEST_STATUS_FAIL;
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
	return win_is_missing_error(last) ? TEST_STATUS_OK : TEST_STATUS_FAIL;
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

TestStatus test_platform_make_dirs(const char *path)
{
	char buffer[4096];
	if (!win_text_copy(buffer, sizeof(buffer), path))
		return TEST_STATUS_FAIL;
	size_t length = win_text_len(buffer);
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
	if (test_platform_make_dirs(TEST_SCRATCH_DIR) != TEST_STATUS_OK)
		return TEST_STATUS_FAIL;
	wchar_t *full = win_full_from_utf8(TEST_SCRATCH_DIR);
	if (full == NULL)
		return TEST_STATUS_FAIL;
	int ok = win_utf8_from_wide(full, g_work_abs, sizeof(g_work_abs));
	win_hfree(full);
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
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

TestStatus test_platform_get_temp_dir(char *out, size_t cap)
{
	wchar_t buffer[1024];
	DWORD length = GetTempPathW(1024, buffer);
	if (length == 0 || length >= 1024)
		return TEST_STATUS_FAIL;
	char utf8[2048];
	if (!win_utf8_from_wide(buffer, utf8, sizeof(utf8)))
		return TEST_STATUS_FAIL;
	size_t text_length = win_text_len(utf8);
	while (text_length > 1 &&
		   (utf8[text_length - 1] == '\\' || utf8[text_length - 1] == '/'))
		text_length--;
	if (text_length + 1 > cap)
		return TEST_STATUS_FAIL;
	for (size_t i = 0; i < text_length; i++)
		out[i] = utf8[i];
	out[text_length] = '\0';
	return TEST_STATUS_OK;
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
		return win_is_missing_error(last) ? TEST_STATUS_OK : TEST_STATUS_FAIL;
	}
	size_t prefix_length = win_text_len(prefix);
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

/* ---------------------------------------------------------------------
 * Recursive deterministic snapshot
 * --------------------------------------------------------------------- */

#define WIN_SNAPSHOT_MAX_ENTRIES 512
#define WIN_SNAPSHOT_MAX_REL 1024

typedef struct {
	char rel[WIN_SNAPSHOT_MAX_REL];
	char kind;
	unsigned long long size;
} WinSnapEntry;

static WinSnapEntry g_snap_entries[WIN_SNAPSHOT_MAX_ENTRIES];
static size_t g_snap_count = 0;

static int win_snap_collect(const wchar_t *root_ext, const char *prefix)
{
	size_t root_len = win_wlen(root_ext);
	wchar_t *search = (wchar_t *)win_halloc((root_len + 4) * sizeof(wchar_t));
	if (search == NULL)
		return 0;
	lstrcpyW(search, root_ext);
	if (root_len > 0 && root_ext[root_len - 1] != L'\\')
		lstrcatW(search, L"\\");
	lstrcatW(search, L"*");
	WIN32_FIND_DATAW data;
	HANDLE find = FindFirstFileW(search, &data);
	win_hfree(search);
	if (find == INVALID_HANDLE_VALUE) {
		DWORD last = GetLastError();
		return win_is_missing_error(last) ? 1 : 0;
	}
	int result = 1;
	for (;;) {
		int is_dot =
			data.cFileName[0] == L'.' &&
			(data.cFileName[1] == L'\0' ||
			 (data.cFileName[1] == L'.' && data.cFileName[2] == L'\0'));
		if (!is_dot) {
			char name[1024];
			int written = WideCharToMultiByte(CP_UTF8, 0, data.cFileName, -1,
											  name, sizeof(name), NULL, NULL);
			if (written <= 0) {
				result = 0;
				break;
			}
			if (g_snap_count >= WIN_SNAPSHOT_MAX_ENTRIES) {
				result = -1;
				break;
			}
			WinSnapEntry *entry = &g_snap_entries[g_snap_count];
			size_t p_len = win_text_len(prefix);
			size_t n_len = win_text_len(name);
			if (p_len + (p_len == 0 ? 0 : 1) + n_len + 1 > sizeof(entry->rel)) {
				result = -1;
				break;
			}
			for (size_t i = 0; i < p_len; i++)
				entry->rel[i] = prefix[i];
			size_t at = p_len;
			if (p_len != 0)
				entry->rel[at++] = '/';
			for (size_t i = 0; i <= n_len; i++)
				entry->rel[at + i] = name[i];
			entry->kind = 'F';
			entry->size = 0;
			if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
				entry->kind = 'L';
			} else if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
				entry->kind = 'D';
			} else {
				entry->size = ((unsigned long long)data.nFileSizeHigh << 32) |
							  (unsigned long long)data.nFileSizeLow;
			}
			g_snap_count++;
			if (entry->kind == 'D') {
				size_t child_len = root_len + 1 + win_wlen(data.cFileName) + 1;
				wchar_t *child =
					(wchar_t *)win_halloc(child_len * sizeof(wchar_t));
				if (child == NULL) {
					result = 0;
					break;
				}
				lstrcpyW(child, root_ext);
				if (root_len > 0 && root_ext[root_len - 1] != L'\\')
					lstrcatW(child, L"\\");
				lstrcatW(child, data.cFileName);
				int sub = win_snap_collect(child, entry->rel);
				win_hfree(child);
				if (sub != 1) {
					result = sub;
					break;
				}
			}
		}
		SetLastError(0);
		if (!FindNextFileW(find, &data)) {
			DWORD last = GetLastError();
			if (last != ERROR_NO_MORE_FILES)
				result = 0;
			break;
		}
	}
	FindClose(find);
	return result;
}

static int win_snap_less(const WinSnapEntry *a, const WinSnapEntry *b)
{
	size_t i = 0;
	for (;;) {
		unsigned char ca = (unsigned char)a->rel[i];
		unsigned char cb = (unsigned char)b->rel[i];
		if (ca != cb)
			return ca < cb;
		if (ca == 0)
			return 0;
		i++;
	}
}

static void win_snap_sort(void)
{
	for (size_t i = 1; i < g_snap_count; i++) {
		WinSnapEntry key = g_snap_entries[i];
		size_t j = i;
		while (j > 0 && win_snap_less(&key, &g_snap_entries[j - 1])) {
			g_snap_entries[j] = g_snap_entries[j - 1];
			j--;
		}
		g_snap_entries[j] = key;
	}
}

static int win_snap_append(char *out, size_t cap, size_t *length,
						   const void *bytes, size_t size)
{
	if (*length + size > cap)
		return 0;
	const unsigned char *source = (const unsigned char *)bytes;
	for (size_t i = 0; i < size; i++)
		out[*length + i] = (char)source[i];
	*length += size;
	return 1;
}

static int win_snap_append_text(char *out, size_t cap, size_t *length,
								const char *text)
{
	return win_snap_append(out, cap, length, text, win_text_len(text));
}

static int win_snap_append_uint(char *out, size_t cap, size_t *length,
								unsigned long long value)
{
	char digits[24];
	size_t count = 0;
	if (value == 0) {
		digits[count++] = '0';
	} else {
		while (value > 0 && count < sizeof(digits)) {
			digits[count++] = (char)('0' + (value % 10));
			value /= 10;
		}
	}
	char reversed[24];
	for (size_t i = 0; i < count; i++)
		reversed[i] = digits[count - 1 - i];
	return win_snap_append(out, cap, length, reversed, count);
}

TestStatus test_platform_snapshot_tree(const char *path, char *out, size_t cap,
									   size_t *out_length, int *exists)
{
	*exists = 0;
	*out_length = 0;
	wchar_t *ext = win_ext_from_utf8(path);
	if (ext == NULL)
		return TEST_STATUS_FAIL;
	DWORD attrs = GetFileAttributesW(ext);
	if (attrs == INVALID_FILE_ATTRIBUTES) {
		DWORD last = GetLastError();
		win_hfree(ext);
		return win_is_missing_error(last) ? TEST_STATUS_OK : TEST_STATUS_FAIL;
	}
	if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
		(attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
		win_hfree(ext);
		return TEST_STATUS_FAIL;
	}
	*exists = 1;
	g_snap_count = 0;
	int collected = win_snap_collect(ext, "");
	win_hfree(ext);
	if (collected == -1)
		return TEST_STATUS_OVERFLOW;
	if (collected != 1)
		return TEST_STATUS_FAIL;
	win_snap_sort();
	size_t length = 0;
	for (size_t i = 0; i < g_snap_count; i++) {
		const WinSnapEntry *entry = &g_snap_entries[i];
		char kind_text[2];
		kind_text[0] = entry->kind;
		kind_text[1] = '\0';
		if (!win_snap_append_text(out, cap, &length, kind_text) ||
			!win_snap_append_text(out, cap, &length, " ") ||
			!win_snap_append_uint(out, cap, &length, entry->size) ||
			!win_snap_append_text(out, cap, &length, " ") ||
			!win_snap_append_text(out, cap, &length, entry->rel) ||
			!win_snap_append_text(out, cap, &length, "\n"))
			return TEST_STATUS_OVERFLOW;
		if (entry->kind == 'F') {
			char full[4096];
			size_t path_len = win_text_len(path);
			size_t rel_len = win_text_len(entry->rel);
			if (path_len + 1 + rel_len + 1 > sizeof(full))
				return TEST_STATUS_OVERFLOW;
			for (size_t j = 0; j < path_len; j++)
				full[j] = path[j];
			full[path_len] = '/';
			for (size_t j = 0; j <= rel_len; j++)
				full[path_len + 1 + j] = entry->rel[j];
			wchar_t *full_ext = win_ext_from_utf8(full);
			if (full_ext == NULL)
				return TEST_STATUS_FAIL;
			HANDLE handle = CreateFileW(
				full_ext, GENERIC_READ,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
				OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
			win_hfree(full_ext);
			if (handle == INVALID_HANDLE_VALUE)
				return TEST_STATUS_FAIL;
			unsigned long long remaining = entry->size;
			unsigned char chunk[4096];
			int ok = 1;
			while (remaining > 0) {
				DWORD amount = remaining > sizeof(chunk) ?
								   (DWORD)sizeof(chunk) :
								   (DWORD)remaining;
				DWORD got = 0;
				if (!ReadFile(handle, chunk, amount, &got, NULL) ||
					got != amount) {
					ok = 0;
					break;
				}
				if (!win_snap_append(out, cap, &length, chunk, got)) {
					ok = 0;
					break;
				}
				remaining -= got;
			}
			CloseHandle(handle);
			if (!ok)
				return TEST_STATUS_FAIL;
			if (!win_snap_append_text(out, cap, &length, "\n"))
				return TEST_STATUS_OVERFLOW;
		}
	}
	*out_length = length;
	return TEST_STATUS_OK;
}

/* ---------------------------------------------------------------------
 * Environment helper (mock config env + real PATH hiding)
 * --------------------------------------------------------------------- */

static int win_direct_git_version(int *not_found)
{
	char out[128];
	char err[128];
	ProcessResult proc = { 0 };
	proc.stdout_data = out;
	proc.stdout_capacity = sizeof(out);
	proc.stderr_data = err;
	proc.stderr_capacity = sizeof(err);
	const char *args[] = { "git", "--version", NULL };
	AsyncResult spawned = fun_process_spawn("git", args, NULL, &proc);
	if (spawned.status == ASYNC_PENDING)
		fun_async_await(&spawned, -1);
	int ok = !fun_error_is_error(spawned.error) &&
			 spawned.status == ASYNC_COMPLETED && proc.exit_code == 0;
	if (not_found != NULL) {
		*not_found = fun_error_is_error(spawned.error) &&
					 spawned.error.code == ERROR_CODE_PROCESS_NOT_FOUND;
	}
	(void)fun_process_free(&proc);
	return ok;
}

static int win_config_reads(const char *name, const char *cpu)
{
	Config config;
	ErrorResult initialized = fun_async_await_result(
		fun_config_init(&config, (String) "fun", 0, NULL), -1);
	if (fun_error_is_error(initialized))
		return 0;
	StringResult got_name = fun_config_get_string(&config, (String) "name");
	StringResult got_cpu = fun_config_get_string(&config, (String) "cpu");
	int ok = fun_error_is_ok(got_name.error) &&
			 fun_error_is_ok(got_cpu.error) &&
			 win_text_equal(got_name.value, name) &&
			 win_text_equal(got_cpu.value, cpu);
	fun_config_destroy(&config);
	return ok;
}

static TestStatus win_set_mock_env(const char *name, const char *cpu)
{
	if (name == NULL && cpu == NULL) {
		fun_arch_set_envp(g_empty_env);
		return TEST_STATUS_OK;
	}
	if (name == NULL || cpu == NULL)
		return TEST_STATUS_FAIL;
	if (!win_text_copy(g_name_env, sizeof(g_name_env), "FUN_NAME=") ||
		!win_text_copy(g_name_env + 9, sizeof(g_name_env) - 9, name) ||
		!win_text_copy(g_cpu_env, sizeof(g_cpu_env), "FUN_CPU=") ||
		!win_text_copy(g_cpu_env + 8, sizeof(g_cpu_env) - 8, cpu))
		return TEST_STATUS_FAIL;
	g_mock_env[0] = g_name_env;
	g_mock_env[1] = g_cpu_env;
	g_mock_env[2] = NULL;
	fun_arch_set_envp(g_mock_env);
	if (!win_config_reads(name, cpu))
		return TEST_STATUS_FAIL;
	return TEST_STATUS_OK;
}

static TestStatus win_restore_environment(void)
{
	if (g_path_modified) {
		if (g_saved_path_present)
			(void)SetEnvironmentVariableW(L"PATH", g_saved_path);
		else
			(void)SetEnvironmentVariableW(L"PATH", NULL);
		g_path_modified = 0;
	}
	if (g_saved_path != NULL) {
		win_hfree(g_saved_path);
		g_saved_path = NULL;
	}
	g_saved_path_present = 0;
	fun_arch_set_envp(g_saved_envp);
	g_saved_envp = NULL;
	g_env_active = 0;
	return TEST_STATUS_OK;
}

TestStatus test_platform_env_begin(const char *name, const char *cpu,
								   int hide_git)
{
	if (g_env_active)
		return TEST_STATUS_FAIL;
	if (g_work_abs[0] == '\0')
		return TEST_STATUS_FAIL;
	if ((name == NULL) != (cpu == NULL))
		return TEST_STATUS_FAIL;
	g_saved_envp = fun_arch_get_envp();
	g_hide_git = hide_git;
	g_initial_git_available = win_direct_git_version(NULL);
	if (hide_git) {
		char empty_dir[2048];
		if (!win_text_join(empty_dir, sizeof(empty_dir), g_work_abs,
						   "/empty-path")) {
			win_restore_environment();
			return TEST_STATUS_FAIL;
		}
		if (test_platform_remove_tree(empty_dir) != TEST_STATUS_OK ||
			test_platform_make_dirs(empty_dir) != TEST_STATUS_OK) {
			win_restore_environment();
			return TEST_STATUS_FAIL;
		}
		DWORD needed = GetEnvironmentVariableW(L"PATH", NULL, 0);
		if (needed > 0) {
			g_saved_path =
				(wchar_t *)win_halloc(((size_t)needed + 1) * sizeof(wchar_t));
			if (g_saved_path == NULL) {
				win_restore_environment();
				return TEST_STATUS_FAIL;
			}
			DWORD got =
				GetEnvironmentVariableW(L"PATH", g_saved_path, needed + 1);
			if (got == 0 || got > needed) {
				win_restore_environment();
				return TEST_STATUS_FAIL;
			}
			g_saved_path_present = 1;
		} else if (GetLastError() != ERROR_ENVVAR_NOT_FOUND) {
			win_restore_environment();
			return TEST_STATUS_FAIL;
		}
		wchar_t *empty_wide = win_wide_from_utf8(empty_dir);
		if (empty_wide == NULL) {
			win_restore_environment();
			return TEST_STATUS_FAIL;
		}
		BOOL set = SetEnvironmentVariableW(L"PATH", empty_wide);
		win_hfree(empty_wide);
		if (!set) {
			win_restore_environment();
			return TEST_STATUS_FAIL;
		}
		g_path_modified = 1;
		int not_found = 0;
		int resolved = win_direct_git_version(&not_found);
		if (resolved || !not_found) {
			win_restore_environment();
			return TEST_STATUS_FAIL;
		}
	}
	if (win_set_mock_env(name, cpu) != TEST_STATUS_OK) {
		win_restore_environment();
		return TEST_STATUS_FAIL;
	}
	g_env_active = 1;
	return TEST_STATUS_OK;
}

TestStatus test_platform_env_set_build_config(const char *name, const char *cpu)
{
	if (!g_env_active || name == NULL || cpu == NULL)
		return TEST_STATUS_FAIL;
	if (win_set_mock_env(name, cpu) != TEST_STATUS_OK)
		return TEST_STATUS_FAIL;
	if (g_hide_git) {
		int not_found = 0;
		int resolved = win_direct_git_version(&not_found);
		if (resolved || !not_found)
			return TEST_STATUS_FAIL;
	}
	return TEST_STATUS_OK;
}

TestStatus test_platform_env_end(void)
{
	if (!g_env_active)
		return TEST_STATUS_FAIL;
	win_restore_environment();
	int resolved = win_direct_git_version(NULL);
	if (resolved != g_initial_git_available)
		return TEST_STATUS_FAIL;
	return TEST_STATUS_OK;
}

int cli_main(int argc, const char **argv)
{
	(void)argc;
	(void)argv;
	return test_main();
}
