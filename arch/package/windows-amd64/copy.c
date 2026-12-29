#include "package/copy_internal.h"

#include <stddef.h>
#include <stdint.h>

#include "fundamental/memory/memory.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#ifndef ERROR_BAD_NET_NAME
#define ERROR_BAD_NET_NAME 67
#endif
#ifndef ERROR_DIR_NOT_EMPTY
#define ERROR_DIR_NOT_EMPTY 145
#endif
#ifndef ERROR_FILENAME_EXCED_RANGE
#define ERROR_FILENAME_EXCED_RANGE 206
#endif

#define WIN_QUALIFIED_CAPACITY 32768

/* ─── Small helpers (no C stdlib) ────────────────────────────────── */

static void win_free_memory(void *pointer)
{
	if (pointer == NULL)
		return;
	Memory memory = pointer;
	fun_memory_free(&memory);
}

static FunPackageCopyError win_alloc_wide(size_t wchar_count, wchar_t **out)
{
	if (wchar_count > (size_t)-1 / sizeof(wchar_t))
		return FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
	MemoryResult result = fun_memory_allocate(wchar_count * sizeof(wchar_t));
	if (fun_error_is_error(result.error))
		return FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
	*out = (wchar_t *)result.value;
	return FUN_PACKAGE_COPY_OK;
}

static int win_is_sep_raw(char c)
{
	return c == '/' || c == '\\';
}

static int win_is_ascii_alpha(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static size_t win_wstr_len(const wchar_t *text)
{
	size_t length = 0;
	while (text[length] != L'\0')
		length++;
	return length;
}

static FunPackageCopyError win_utf8_to_wide_alloc(const char *text,
												  size_t length, wchar_t **out,
												  size_t *out_length)
{
	if (text == NULL || length == 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text,
									 (int)length, NULL, 0);
	if (needed <= 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	wchar_t *buffer = NULL;
	FunPackageCopyError error = win_alloc_wide((size_t)needed + 1, &buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text,
									  (int)length, buffer, needed);
	if (written != needed) {
		win_free_memory(buffer);
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	}
	buffer[needed] = L'\0';
	*out = buffer;
	if (out_length != NULL)
		*out_length = (size_t)needed;
	return FUN_PACKAGE_COPY_OK;
}

/* ─── Raw path validation and qualification ──────────────────────── */

static int win_raw_has_device_prefix(const char *path, size_t length)
{
	if (length < 4)
		return 0;
	if (!win_is_sep_raw(path[0]) || !win_is_sep_raw(path[1]))
		return 0;
	if (path[2] != '?' && path[2] != '.')
		return 0;
	return win_is_sep_raw(path[3]);
}

static int win_wide_has_device_prefix(const wchar_t *path, size_t length)
{
	if (length < 4)
		return 0;
	if (path[0] != L'\\' || path[1] != L'\\')
		return 0;
	if (path[2] != L'?' && path[2] != L'.')
		return 0;
	return path[3] == L'\\';
}

static FunPackageCopyError win_check_raw_path(const char *path, size_t length)
{
	if (path == NULL || length == 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	if (length >= FUN_PACKAGE_PATH_MAX_BYTES)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	for (size_t i = 0; i < length; i++) {
		if (path[i] == '\0')
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	}
	if (win_raw_has_device_prefix(path, length))
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	size_t component_length = 0;
	for (size_t i = 0; i < length; i++) {
		unsigned char c = (unsigned char)path[i];
		if (c == '/' || c == '\\') {
			component_length = 0;
			continue;
		}
		if (c < 0x20 || c == '<' || c == '>' || c == '"' || c == '|' ||
			c == '?' || c == '*')
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		if (c == ':' && !(i == 1 && win_is_ascii_alpha(path[0])))
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		component_length++;
		if (component_length > FUN_PACKAGE_NAME_MAX_BYTES)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	}
	return FUN_PACKAGE_COPY_OK;
}

static FunPackageCopyError win_prepare_extended(const char *path, size_t length,
												wchar_t **out_ext,
												size_t *out_ext_length)
{
	FunPackageCopyError error = win_check_raw_path(path, length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	wchar_t *input = NULL;
	size_t input_length = 0;
	error = win_utf8_to_wide_alloc(path, length, &input, &input_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	(void)input_length;
	wchar_t *full = NULL;
	error = win_alloc_wide(WIN_QUALIFIED_CAPACITY, &full);
	if (error != FUN_PACKAGE_COPY_OK) {
		win_free_memory(input);
		return error;
	}
	SetLastError(0);
	DWORD n =
		GetFullPathNameW(input, (DWORD)WIN_QUALIFIED_CAPACITY, full, NULL);
	if (n == 0) {
		DWORD last = GetLastError();
		win_free_memory(input);
		win_free_memory(full);
		if (last == ERROR_FILENAME_EXCED_RANGE)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		if (last == ERROR_NOT_ENOUGH_MEMORY)
			return FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
		if (last == ERROR_INVALID_NAME)
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	}
	win_free_memory(input);
	if (n >= WIN_QUALIFIED_CAPACITY || n > 32767) {
		win_free_memory(full);
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	}
	if (win_wide_has_device_prefix(full, (size_t)n)) {
		win_free_memory(full);
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	}
	size_t component_length = 0;
	for (size_t i = 0; i < (size_t)n; i++) {
		if (full[i] == L'\\' || full[i] == L'/') {
			component_length = 0;
			continue;
		}
		component_length++;
		if (component_length > FUN_PACKAGE_NAME_MAX_BYTES) {
			win_free_memory(full);
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		}
	}
	int is_unc = (n >= 2 && full[0] == L'\\' && full[1] == L'\\');
	size_t prefix_length = is_unc ? 8 : 4;
	size_t ext_length = prefix_length + (is_unc ? (size_t)n - 2 : (size_t)n);
	wchar_t *ext = NULL;
	error = win_alloc_wide(ext_length + 1, &ext);
	if (error != FUN_PACKAGE_COPY_OK) {
		win_free_memory(full);
		return error;
	}
	size_t position = 0;
	if (is_unc) {
		static const wchar_t prefix[8] = { L'\\', L'\\', L'?', L'\\',
										   L'U',  L'N',	 L'C', L'\\' };
		for (size_t i = 0; i < 8; i++)
			ext[position++] = prefix[i];
		for (size_t i = 2; i < (size_t)n; i++)
			ext[position++] = full[i];
	} else {
		static const wchar_t prefix[4] = { L'\\', L'\\', L'?', L'\\' };
		for (size_t i = 0; i < 4; i++)
			ext[position++] = prefix[i];
		for (size_t i = 0; i < (size_t)n; i++)
			ext[position++] = full[i];
	}
	ext[position] = L'\0';
	win_free_memory(full);
	*out_ext = ext;
	*out_ext_length = position;
	return FUN_PACKAGE_COPY_OK;
}

static FunPackageCopyError win_attrs_kind(const wchar_t *ext,
										  FunPackageEntryKind *out)
{
	SetLastError(0);
	DWORD attrs = GetFileAttributesW(ext);
	if (attrs == INVALID_FILE_ATTRIBUTES) {
		DWORD last = GetLastError();
		if (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND ||
			last == ERROR_INVALID_DRIVE || last == ERROR_BAD_NETPATH ||
			last == ERROR_BAD_NET_NAME) {
			if (out != NULL)
				*out = FUN_PACKAGE_ENTRY_MISSING;
			return FUN_PACKAGE_COPY_OK;
		}
		if (last == ERROR_INVALID_NAME)
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		if (last == ERROR_FILENAME_EXCED_RANGE)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	if (out != NULL) {
		if (attrs & FILE_ATTRIBUTE_REPARSE_POINT)
			*out = FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE;
		else if (attrs & FILE_ATTRIBUTE_DIRECTORY)
			*out = FUN_PACKAGE_ENTRY_DIRECTORY;
		else
			*out = FUN_PACKAGE_ENTRY_REGULAR_FILE;
	}
	return FUN_PACKAGE_COPY_OK;
}

/* ─── Arch operations ────────────────────────────────────────────── */

FunPackageCopyError fun_package_arch_validate_path(const char *path,
												   size_t length)
{
	wchar_t *ext = NULL;
	size_t ext_length = 0;
	FunPackageCopyError error =
		win_prepare_extended(path, length, &ext, &ext_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	win_free_memory(ext);
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError fun_package_arch_entry_kind(const char *path, size_t length,
												FunPackageEntryKind *out)
{
	wchar_t *ext = NULL;
	size_t ext_length = 0;
	FunPackageCopyError error =
		win_prepare_extended(path, length, &ext, &ext_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = win_attrs_kind(ext, out);
	win_free_memory(ext);
	return error;
}

static size_t win_trim_trailing(char *buffer, size_t length)
{
	size_t len = length;
	for (;;) {
		while (len > 0 && (buffer[len - 1] == '/' || buffer[len - 1] == '\\')) {
			if (len == 1)
				break;
			if (len == 3 && win_is_ascii_alpha(buffer[0]) && buffer[1] == ':')
				break;
			len--;
		}
		size_t start = len;
		while (start > 0 && buffer[start - 1] != '/' &&
			   buffer[start - 1] != '\\')
			start--;
		if (len - start == 1 && buffer[start] == '.') {
			if (start == 0) {
				len = 0;
				break;
			}
			len = start;
			continue;
		}
		break;
	}
	if (len == 0) {
		buffer[0] = '.';
		len = 1;
	}
	buffer[len] = '\0';
	return len;
}

static int win_next_component(const char *buffer, size_t length,
							  size_t *position, int *unc_skip,
							  size_t *component_end)
{
	for (;;) {
		while (*position < length && win_is_sep_raw(buffer[*position]))
			(*position)++;
		if (*position >= length)
			return 0;
		size_t start = *position;
		while (*position < length && !win_is_sep_raw(buffer[*position]))
			(*position)++;
		size_t end = *position;
		if (end - start == 1 && buffer[start] == '.')
			continue;
		if (*unc_skip > 0) {
			(*unc_skip)--;
			continue;
		}
		*component_end = end;
		return 1;
	}
}

FunPackageCopyError fun_package_arch_source_kind(const char *path,
												 size_t length,
												 FunPackageEntryKind *out)
{
	FunPackageCopyError error = fun_package_arch_validate_path(path, length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	char buffer[FUN_PACKAGE_PATH_MAX_BYTES + 16];
	if (length >= sizeof(buffer))
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	for (size_t i = 0; i < length; i++)
		buffer[i] = path[i];
	buffer[length] = '\0';
	size_t len = win_trim_trailing(buffer, length);
	int is_unc =
		(len >= 2 && win_is_sep_raw(buffer[0]) && win_is_sep_raw(buffer[1]));
	int is_drive = (!is_unc && len >= 2 && win_is_ascii_alpha(buffer[0]) &&
					buffer[1] == ':');
	size_t position = is_drive ? 2 : 0;
	int unc_skip = is_unc ? 2 : 0;
	size_t component_end = 0;
	int have =
		win_next_component(buffer, len, &position, &unc_skip, &component_end);
	if (!have) {
		wchar_t *ext = NULL;
		size_t ext_length = 0;
		error = win_prepare_extended(buffer, len, &ext, &ext_length);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		FunPackageEntryKind kind = FUN_PACKAGE_ENTRY_MISSING;
		error = win_attrs_kind(ext, &kind);
		win_free_memory(ext);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		if (kind == FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE)
			return FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK;
		if (out != NULL)
			*out = kind;
		return FUN_PACKAGE_COPY_OK;
	}
	while (have) {
		size_t look_position = position;
		int look_unc = unc_skip;
		size_t next_end = 0;
		int has_next = win_next_component(buffer, len, &look_position,
										  &look_unc, &next_end);
		wchar_t *ext = NULL;
		size_t ext_length = 0;
		error = win_prepare_extended(buffer, component_end, &ext, &ext_length);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		FunPackageEntryKind kind = FUN_PACKAGE_ENTRY_MISSING;
		error = win_attrs_kind(ext, &kind);
		win_free_memory(ext);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		if (kind == FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE)
			return FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK;
		if (has_next) {
			if (kind != FUN_PACKAGE_ENTRY_DIRECTORY) {
				if (out != NULL)
					*out = FUN_PACKAGE_ENTRY_MISSING;
				return FUN_PACKAGE_COPY_OK;
			}
		} else {
			if (out != NULL)
				*out = kind;
			return FUN_PACKAGE_COPY_OK;
		}
		have = 1;
		position = look_position;
		unc_skip = look_unc;
		component_end = next_end;
	}
	return FUN_PACKAGE_COPY_OK;
}

static FunPackageCopyError win_wide_name_to_utf8(const wchar_t *name, char *out,
												 size_t cap, size_t *out_length)
{
	int written = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1,
									  out, (int)cap, NULL, NULL);
	if (written <= 0)
		return FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY;
	*out_length = (size_t)(written - 1);
	return FUN_PACKAGE_COPY_OK;
}

static int win_wide_name_is_dot(const wchar_t *name)
{
	if (name[0] != L'.')
		return 0;
	if (name[1] == L'\0')
		return 1;
	return name[1] == L'.' && name[2] == L'\0';
}

FunPackageCopyError
fun_package_arch_list_directory(const char *path, size_t length,
								FunPackageListCallback callback, void *context)
{
	wchar_t *ext = NULL;
	size_t ext_length = 0;
	FunPackageCopyError error =
		win_prepare_extended(path, length, &ext, &ext_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	size_t search_length = ext_length + 3;
	wchar_t *search = NULL;
	error = win_alloc_wide(search_length, &search);
	if (error != FUN_PACKAGE_COPY_OK) {
		win_free_memory(ext);
		return error;
	}
	size_t position = 0;
	for (size_t i = 0; i < ext_length; i++)
		search[position++] = ext[i];
	if (ext_length > 0 && ext[ext_length - 1] != L'\\')
		search[position++] = L'\\';
	search[position++] = L'*';
	search[position] = L'\0';
	WIN32_FIND_DATAW data;
	SetLastError(0);
	HANDLE find = FindFirstFileW(search, &data);
	if (find == INVALID_HANDLE_VALUE) {
		DWORD last = GetLastError();
		win_free_memory(search);
		win_free_memory(ext);
		if (last == ERROR_INVALID_NAME)
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		if (last == ERROR_FILENAME_EXCED_RANGE)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	win_free_memory(search);
	win_free_memory(ext);
	FunPackageCopyError result = FUN_PACKAGE_COPY_OK;
	for (;;) {
		if (!win_wide_name_is_dot(data.cFileName)) {
			char name_bytes[1024];
			size_t name_length = 0;
			result = win_wide_name_to_utf8(data.cFileName, name_bytes,
										   sizeof(name_bytes), &name_length);
			if (result != FUN_PACKAGE_COPY_OK)
				break;
			FunPackageEntryKind kind;
			if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
				kind = FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE;
			else if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				kind = FUN_PACKAGE_ENTRY_DIRECTORY;
			else
				kind = FUN_PACKAGE_ENTRY_REGULAR_FILE;
			if (callback(name_bytes, name_length, kind, context) != 0)
				break;
		}
		SetLastError(0);
		if (!FindNextFileW(find, &data)) {
			DWORD last = GetLastError();
			if (last != ERROR_NO_MORE_FILES)
				result = FUN_PACKAGE_COPY_ERR_IO;
			break;
		}
	}
	FindClose(find);
	return result;
}

FunPackageCopyError fun_package_arch_create_directory(const char *path,
													  size_t length)
{
	wchar_t *ext = NULL;
	size_t ext_length = 0;
	FunPackageCopyError error =
		win_prepare_extended(path, length, &ext, &ext_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	SetLastError(0);
	BOOL ok = CreateDirectoryW(ext, NULL);
	DWORD last = ok ? 0 : GetLastError();
	win_free_memory(ext);
	if (ok)
		return FUN_PACKAGE_COPY_OK;
	if (last == ERROR_ALREADY_EXISTS || last == ERROR_FILE_EXISTS)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	if (last == ERROR_FILENAME_EXCED_RANGE)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	if (last == ERROR_INVALID_NAME)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	return FUN_PACKAGE_COPY_ERR_IO;
}

FunPackageCopyError fun_package_arch_remove_empty_directory(const char *path,
															size_t length)
{
	wchar_t *ext = NULL;
	size_t ext_length = 0;
	FunPackageCopyError error =
		win_prepare_extended(path, length, &ext, &ext_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	SetLastError(0);
	BOOL ok = RemoveDirectoryW(ext);
	DWORD last = ok ? 0 : GetLastError();
	win_free_memory(ext);
	if (ok)
		return FUN_PACKAGE_COPY_OK;
	if (last == ERROR_DIR_NOT_EMPTY)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
	return FUN_PACKAGE_COPY_ERR_IO;
}

FunPackageCopyError fun_package_arch_rename(const char *from,
											size_t from_length, const char *to,
											size_t to_length)
{
	wchar_t *from_ext = NULL;
	size_t from_ext_length = 0;
	FunPackageCopyError error =
		win_prepare_extended(from, from_length, &from_ext, &from_ext_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	wchar_t *to_ext = NULL;
	size_t to_ext_length = 0;
	error = win_prepare_extended(to, to_length, &to_ext, &to_ext_length);
	if (error != FUN_PACKAGE_COPY_OK) {
		win_free_memory(from_ext);
		return error;
	}
	SetLastError(0);
	BOOL ok = MoveFileExW(from_ext, to_ext, 0);
	DWORD last = ok ? 0 : GetLastError();
	win_free_memory(from_ext);
	win_free_memory(to_ext);
	if (ok)
		return FUN_PACKAGE_COPY_OK;
	if (last == ERROR_ALREADY_EXISTS || last == ERROR_FILE_EXISTS)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	if (last == ERROR_FILENAME_EXCED_RANGE)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	if (last == ERROR_INVALID_NAME)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	return FUN_PACKAGE_COPY_ERR_IO;
}

FunPackageCopyError fun_package_arch_copy_file(const char *source,
											   size_t source_length,
											   const char *destination,
											   size_t destination_length)
{
	wchar_t *source_ext = NULL;
	size_t source_ext_length = 0;
	FunPackageCopyError error = win_prepare_extended(
		source, source_length, &source_ext, &source_ext_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	wchar_t *destination_ext = NULL;
	size_t destination_ext_length = 0;
	error = win_prepare_extended(destination, destination_length,
								 &destination_ext, &destination_ext_length);
	if (error != FUN_PACKAGE_COPY_OK) {
		win_free_memory(source_ext);
		return error;
	}
	HANDLE source_handle =
		CreateFileW(source_ext, GENERIC_READ,
					FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
					NULL, OPEN_EXISTING,
					FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (source_handle == INVALID_HANDLE_VALUE) {
		DWORD last = GetLastError();
		win_free_memory(source_ext);
		win_free_memory(destination_ext);
		if (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND)
			return FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND;
		if (last == ERROR_FILENAME_EXCED_RANGE)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		if (last == ERROR_INVALID_NAME)
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	BY_HANDLE_FILE_INFORMATION information;
	SetLastError(0);
	if (!GetFileInformationByHandle(source_handle, &information)) {
		CloseHandle(source_handle);
		win_free_memory(source_ext);
		win_free_memory(destination_ext);
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	if (information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
		CloseHandle(source_handle);
		win_free_memory(source_ext);
		win_free_memory(destination_ext);
		return FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK;
	}
	if (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
		CloseHandle(source_handle);
		win_free_memory(source_ext);
		win_free_memory(destination_ext);
		return FUN_PACKAGE_COPY_ERR_SOURCE_NOT_DIRECTORY;
	}
	SetLastError(0);
	HANDLE destination_handle = CreateFileW(destination_ext, GENERIC_WRITE, 0,
											NULL, CREATE_NEW,
											FILE_ATTRIBUTE_NORMAL, NULL);
	if (destination_handle == INVALID_HANDLE_VALUE) {
		DWORD last = GetLastError();
		CloseHandle(source_handle);
		win_free_memory(source_ext);
		win_free_memory(destination_ext);
		if (last == ERROR_FILE_EXISTS || last == ERROR_ALREADY_EXISTS)
			return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
		if (last == ERROR_FILENAME_EXCED_RANGE)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		if (last == ERROR_INVALID_NAME)
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	unsigned char chunk[65536];
	FunPackageCopyError copy_error = FUN_PACKAGE_COPY_OK;
	for (;;) {
		DWORD read_count = 0;
		SetLastError(0);
		if (!ReadFile(source_handle, chunk, (DWORD)sizeof(chunk), &read_count,
					  NULL)) {
			copy_error = FUN_PACKAGE_COPY_ERR_IO;
			break;
		}
		if (read_count == 0)
			break;
		DWORD offset = 0;
		while (offset < read_count) {
			DWORD written = 0;
			SetLastError(0);
			if (!WriteFile(destination_handle, chunk + offset,
						   read_count - offset, &written, NULL) ||
				written == 0) {
				copy_error = FUN_PACKAGE_COPY_ERR_IO;
				break;
			}
			offset += written;
		}
		if (copy_error != FUN_PACKAGE_COPY_OK)
			break;
	}
	CloseHandle(destination_handle);
	CloseHandle(source_handle);
	if (copy_error != FUN_PACKAGE_COPY_OK) {
		(void)DeleteFileW(destination_ext);
		win_free_memory(source_ext);
		win_free_memory(destination_ext);
		return copy_error;
	}
	win_free_memory(source_ext);
	win_free_memory(destination_ext);
	return FUN_PACKAGE_COPY_OK;
}

typedef struct {
	size_t length;
	int expanded;
	char path[FUN_PACKAGE_PATH_MAX_BYTES];
} WinRemoveFrame;

typedef struct {
	WinRemoveFrame *frames;
	size_t count;
	size_t capacity;
} WinRemoveStack;

static void win_remove_stack_free(WinRemoveStack *stack)
{
	if (stack->frames != NULL) {
		win_free_memory(stack->frames);
		stack->frames = NULL;
	}
	stack->count = 0;
	stack->capacity = 0;
}

static FunPackageCopyError win_remove_stack_push(WinRemoveStack *stack,
												 const char *path,
												 size_t length, int expanded)
{
	if (length >= FUN_PACKAGE_PATH_MAX_BYTES)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	if (stack->count == stack->capacity) {
		size_t new_capacity = stack->capacity == 0 ? 8 : stack->capacity * 2;
		if (new_capacity > (size_t)-1 / sizeof(WinRemoveFrame))
			return FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
		size_t bytes = new_capacity * sizeof(WinRemoveFrame);
		MemoryResult result;
		if (stack->frames == NULL)
			result = fun_memory_allocate(bytes);
		else
			result = fun_memory_reallocate(stack->frames, bytes);
		if (fun_error_is_error(result.error))
			return FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
		stack->frames = (WinRemoveFrame *)result.value;
		stack->capacity = new_capacity;
	}
	WinRemoveFrame *frame = &stack->frames[stack->count++];
	frame->length = length;
	frame->expanded = expanded;
	for (size_t i = 0; i < length; i++)
		frame->path[i] = path[i];
	frame->path[length] = '\0';
	return FUN_PACKAGE_COPY_OK;
}

static int win_error_is_missing(DWORD last)
{
	return last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND ||
		   last == ERROR_INVALID_DRIVE || last == ERROR_BAD_NETPATH ||
		   last == ERROR_BAD_NET_NAME;
}

FunPackageCopyError fun_package_arch_remove_tree(const char *path,
												 size_t length)
{
	WinRemoveStack stack;
	stack.frames = NULL;
	stack.count = 0;
	stack.capacity = 0;
	FunPackageCopyError error = win_remove_stack_push(&stack, path, length, 0);
	if (error != FUN_PACKAGE_COPY_OK) {
		win_remove_stack_free(&stack);
		return error;
	}
	char frame_path[FUN_PACKAGE_PATH_MAX_BYTES];
	char child_path[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError result = FUN_PACKAGE_COPY_OK;
	while (stack.count > 0) {
		stack.count--;
		WinRemoveFrame *top = &stack.frames[stack.count];
		size_t frame_length = top->length;
		int expanded = top->expanded;
		for (size_t i = 0; i < frame_length; i++)
			frame_path[i] = top->path[i];
		frame_path[frame_length] = '\0';
		wchar_t *ext = NULL;
		size_t ext_length = 0;
		error =
			win_prepare_extended(frame_path, frame_length, &ext, &ext_length);
		if (error != FUN_PACKAGE_COPY_OK) {
			result = error;
			break;
		}
		if (expanded) {
			SetLastError(0);
			DWORD dir_attrs = GetFileAttributesW(ext);
			if (dir_attrs != INVALID_FILE_ATTRIBUTES &&
				!(dir_attrs & FILE_ATTRIBUTE_REPARSE_POINT) &&
				(dir_attrs & FILE_ATTRIBUTE_READONLY)) {
				SetLastError(0);
				if (!SetFileAttributesW(ext,
										dir_attrs & ~FILE_ATTRIBUTE_READONLY)) {
					DWORD last = GetLastError();
					if (!win_error_is_missing(last)) {
						win_free_memory(ext);
						result = FUN_PACKAGE_COPY_ERR_IO;
						break;
					}
				}
			}
			SetLastError(0);
			BOOL ok = RemoveDirectoryW(ext);
			DWORD last = ok ? 0 : GetLastError();
			win_free_memory(ext);
			if (!ok && !win_error_is_missing(last)) {
				result = FUN_PACKAGE_COPY_ERR_IO;
				break;
			}
			continue;
		}
		SetLastError(0);
		DWORD attrs = GetFileAttributesW(ext);
		if (attrs == INVALID_FILE_ATTRIBUTES) {
			DWORD last = GetLastError();
			win_free_memory(ext);
			if (win_error_is_missing(last))
				continue;
			if (last == ERROR_FILENAME_EXCED_RANGE)
				result = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
			else if (last == ERROR_INVALID_NAME)
				result = FUN_PACKAGE_COPY_ERR_INVALID_PATH;
			else
				result = FUN_PACKAGE_COPY_ERR_IO;
			break;
		}
		if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
			SetLastError(0);
			BOOL ok;
			if (attrs & FILE_ATTRIBUTE_DIRECTORY)
				ok = RemoveDirectoryW(ext);
			else
				ok = DeleteFileW(ext);
			DWORD last = ok ? 0 : GetLastError();
			win_free_memory(ext);
			if (!ok && !win_error_is_missing(last)) {
				result = FUN_PACKAGE_COPY_ERR_IO;
				break;
			}
			continue;
		}
		if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
			size_t search_length = ext_length + 3;
			wchar_t *search = NULL;
			error = win_alloc_wide(search_length, &search);
			if (error != FUN_PACKAGE_COPY_OK) {
				win_free_memory(ext);
				result = error;
				break;
			}
			size_t position = 0;
			for (size_t i = 0; i < ext_length; i++)
				search[position++] = ext[i];
			if (ext_length > 0 && ext[ext_length - 1] != L'\\')
				search[position++] = L'\\';
			search[position++] = L'*';
			search[position] = L'\0';
			win_free_memory(ext);
			WIN32_FIND_DATAW data;
			SetLastError(0);
			HANDLE find = FindFirstFileW(search, &data);
			if (find == INVALID_HANDLE_VALUE) {
				DWORD last = GetLastError();
				win_free_memory(search);
				if (win_error_is_missing(last))
					continue;
				result = FUN_PACKAGE_COPY_ERR_IO;
				break;
			}
			error = win_remove_stack_push(&stack, frame_path, frame_length, 1);
			if (error != FUN_PACKAGE_COPY_OK) {
				FindClose(find);
				win_free_memory(search);
				result = error;
				break;
			}
			int failed = 0;
			for (;;) {
				if (!win_wide_name_is_dot(data.cFileName)) {
					char name_bytes[1024];
					size_t name_length = 0;
					error = win_wide_name_to_utf8(data.cFileName, name_bytes,
												  sizeof(name_bytes),
												  &name_length);
					if (error != FUN_PACKAGE_COPY_OK) {
						result = error;
						failed = 1;
						break;
					}
					int need_slash = frame_length > 0 &&
									 frame_path[frame_length - 1] != '/';
					size_t total =
						frame_length + (need_slash ? 1 : 0) + name_length;
					if (total >= sizeof(child_path)) {
						result = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
						failed = 1;
						break;
					}
					size_t child_position = 0;
					for (size_t i = 0; i < frame_length; i++)
						child_path[child_position++] = frame_path[i];
					if (need_slash)
						child_path[child_position++] = '/';
					for (size_t i = 0; i < name_length; i++)
						child_path[child_position++] = name_bytes[i];
					child_path[child_position] = '\0';
					error = win_remove_stack_push(&stack, child_path,
												  child_position, 0);
					if (error != FUN_PACKAGE_COPY_OK) {
						result = error;
						failed = 1;
						break;
					}
				}
				SetLastError(0);
				if (!FindNextFileW(find, &data)) {
					DWORD last = GetLastError();
					if (last != ERROR_NO_MORE_FILES) {
						result = FUN_PACKAGE_COPY_ERR_IO;
						failed = 1;
					}
					break;
				}
			}
			FindClose(find);
			win_free_memory(search);
			if (failed)
				break;
			continue;
		}
		if (attrs & FILE_ATTRIBUTE_READONLY) {
			SetLastError(0);
			if (!SetFileAttributesW(ext, attrs & ~FILE_ATTRIBUTE_READONLY)) {
				DWORD last = GetLastError();
				win_free_memory(ext);
				if (win_error_is_missing(last))
					continue;
				result = FUN_PACKAGE_COPY_ERR_IO;
				break;
			}
		}
		SetLastError(0);
		BOOL ok = DeleteFileW(ext);
		DWORD last = ok ? 0 : GetLastError();
		win_free_memory(ext);
		if (!ok && !win_error_is_missing(last)) {
			result = FUN_PACKAGE_COPY_ERR_IO;
			break;
		}
	}
	win_remove_stack_free(&stack);
	return result;
}

FunPackageCopyError fun_package_arch_write_marker_file(const char *path,
													   size_t path_length,
													   const char *bytes,
													   size_t bytes_length)
{
	if (path == NULL || path_length == 0 || (bytes == NULL && bytes_length > 0))
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	wchar_t *ext = NULL;
	size_t ext_length = 0;
	FunPackageCopyError error =
		win_prepare_extended(path, path_length, &ext, &ext_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	SetLastError(0);
	DWORD attrs = GetFileAttributesW(ext);
	if (attrs != INVALID_FILE_ATTRIBUTES) {
		if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
			(attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
			win_free_memory(ext);
			return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
		}
	} else {
		DWORD last = GetLastError();
		if (last == ERROR_FILENAME_EXCED_RANGE) {
			win_free_memory(ext);
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		}
		if (last == ERROR_INVALID_NAME) {
			win_free_memory(ext);
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		}
	}
	SetLastError(0);
	HANDLE handle =
		CreateFileW(ext, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
					FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (handle == INVALID_HANDLE_VALUE) {
		DWORD last = GetLastError();
		win_free_memory(ext);
		if (last == ERROR_FILENAME_EXCED_RANGE)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		if (last == ERROR_INVALID_NAME)
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		if (last == ERROR_ACCESS_DENIED)
			return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	win_free_memory(ext);
	BY_HANDLE_FILE_INFORMATION information;
	if (!GetFileInformationByHandle(handle, &information)) {
		CloseHandle(handle);
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	if ((information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
		(information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
		CloseHandle(handle);
		return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
	}
	LARGE_INTEGER zero;
	zero.QuadPart = 0;
	if (!SetFilePointerEx(handle, zero, NULL, FILE_BEGIN) ||
		!SetEndOfFile(handle)) {
		CloseHandle(handle);
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	size_t offset = 0;
	while (offset < bytes_length) {
		DWORD chunk = bytes_length - offset > 0x1000000u ?
						  0x1000000u :
						  (DWORD)(bytes_length - offset);
		DWORD written = 0;
		SetLastError(0);
		if (!WriteFile(handle, bytes + offset, chunk, &written, NULL) ||
			written == 0) {
			CloseHandle(handle);
			return FUN_PACKAGE_COPY_ERR_IO;
		}
		offset += written;
	}
	if (!CloseHandle(handle))
		return FUN_PACKAGE_COPY_ERR_IO;
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError
fun_package_arch_read_marker_file(const char *path, size_t path_length,
								  char *buffer, size_t capacity, size_t *length,
								  FunPackageMarkerReadStatus *status)
{
	if (path == NULL || path_length == 0 || buffer == NULL || length == NULL ||
		status == NULL || capacity == 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	*length = 0;
	*status = FUN_PACKAGE_MARKER_READ_UNREADABLE;
	wchar_t *ext = NULL;
	size_t ext_length = 0;
	FunPackageCopyError error =
		win_prepare_extended(path, path_length, &ext, &ext_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	SetLastError(0);
	DWORD attrs = GetFileAttributesW(ext);
	if (attrs == INVALID_FILE_ATTRIBUTES) {
		DWORD last = GetLastError();
		win_free_memory(ext);
		if (win_error_is_missing(last)) {
			*status = FUN_PACKAGE_MARKER_READ_MISSING;
			return FUN_PACKAGE_COPY_OK;
		}
		if (last == ERROR_FILENAME_EXCED_RANGE)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		if (last == ERROR_INVALID_NAME)
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		return FUN_PACKAGE_COPY_OK;
	}
	if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
		(attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
		win_free_memory(ext);
		return FUN_PACKAGE_COPY_OK;
	}
	SetLastError(0);
	HANDLE handle =
		CreateFileW(ext, GENERIC_READ,
					FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
					NULL, OPEN_EXISTING,
					FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (handle == INVALID_HANDLE_VALUE) {
		DWORD last = GetLastError();
		win_free_memory(ext);
		if (win_error_is_missing(last)) {
			*status = FUN_PACKAGE_MARKER_READ_MISSING;
			return FUN_PACKAGE_COPY_OK;
		}
		if (last == ERROR_FILENAME_EXCED_RANGE)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		if (last == ERROR_INVALID_NAME)
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
		return FUN_PACKAGE_COPY_OK;
	}
	win_free_memory(ext);
	BY_HANDLE_FILE_INFORMATION information;
	if (!GetFileInformationByHandle(handle, &information) ||
		(information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
		(information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
		CloseHandle(handle);
		return FUN_PACKAGE_COPY_OK;
	}
	LARGE_INTEGER size;
	if (!GetFileSizeEx(handle, &size) || size.QuadPart < 0) {
		CloseHandle(handle);
		return FUN_PACKAGE_COPY_OK;
	}
	if ((unsigned long long)size.QuadPart > (unsigned long long)capacity) {
		CloseHandle(handle);
		*status = FUN_PACKAGE_MARKER_READ_TOO_LARGE;
		return FUN_PACKAGE_COPY_OK;
	}
	size_t total = (size_t)size.QuadPart;
	size_t offset = 0;
	while (offset < total) {
		DWORD chunk = total - offset > 0x1000000u ? 0x1000000u :
													(DWORD)(total - offset);
		DWORD got = 0;
		SetLastError(0);
		if (!ReadFile(handle, buffer + offset, chunk, &got, NULL)) {
			CloseHandle(handle);
			*length = 0;
			return FUN_PACKAGE_COPY_OK;
		}
		if (got == 0)
			break;
		offset += got;
	}
	CloseHandle(handle);
	*length = offset;
	*status = FUN_PACKAGE_MARKER_READ_OK;
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError fun_package_arch_same_directory(const char *a,
													size_t a_length,
													const char *b,
													size_t b_length, int *same)
{
	wchar_t *a_ext = NULL;
	size_t a_ext_length = 0;
	FunPackageCopyError error =
		win_prepare_extended(a, a_length, &a_ext, &a_ext_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	wchar_t *b_ext = NULL;
	size_t b_ext_length = 0;
	error = win_prepare_extended(b, b_length, &b_ext, &b_ext_length);
	if (error != FUN_PACKAGE_COPY_OK) {
		win_free_memory(a_ext);
		return error;
	}
	HANDLE a_handle = CreateFileW(
		a_ext, FILE_READ_ATTRIBUTES,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
		OPEN_EXISTING,
		FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	HANDLE b_handle = INVALID_HANDLE_VALUE;
	if (a_handle != INVALID_HANDLE_VALUE) {
		b_handle = CreateFileW(
			b_ext, FILE_READ_ATTRIBUTES,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
			OPEN_EXISTING,
			FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	}
	win_free_memory(a_ext);
	win_free_memory(b_ext);
	if (a_handle == INVALID_HANDLE_VALUE || b_handle == INVALID_HANDLE_VALUE) {
		if (a_handle != INVALID_HANDLE_VALUE)
			CloseHandle(a_handle);
		if (b_handle != INVALID_HANDLE_VALUE)
			CloseHandle(b_handle);
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	BY_HANDLE_FILE_INFORMATION a_info;
	BY_HANDLE_FILE_INFORMATION b_info;
	if (!GetFileInformationByHandle(a_handle, &a_info) ||
		!GetFileInformationByHandle(b_handle, &b_info)) {
		CloseHandle(a_handle);
		CloseHandle(b_handle);
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	CloseHandle(a_handle);
	CloseHandle(b_handle);
	if (same != NULL) {
		*same = (a_info.dwVolumeSerialNumber == b_info.dwVolumeSerialNumber &&
				 a_info.nFileIndexHigh == b_info.nFileIndexHigh &&
				 a_info.nFileIndexLow == b_info.nFileIndexLow) ?
					1 :
					0;
	}
	return FUN_PACKAGE_COPY_OK;
}
