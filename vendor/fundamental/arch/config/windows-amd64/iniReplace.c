/*
 * Windows AMD64 platform operations for the streaming INI writer.
 *
 * Platform ops return platform/file ErrorResult codes only; the portable
 * writer maps them centrally through fun_ini_writer_map_error().
 */

#include <windows.h>
#include <aclapi.h>
#include <accctrl.h>

#include "../../../src/config/configIniPlatform.h"
#include "../../../src/config/iniWriter.h"
#include "../../file/windows-amd64/file_error.h"
#include "../../file/windows-amd64/fileHandle.h"

#include "fundamental/string/string.h"

static bool ini_win_path_prefix(const char *target_path, size_t *prefix_len)
{
	size_t len = (size_t)fun_string_length(target_path);
	size_t last = 0;
	bool found = false;
	for (size_t i = 0; i < len; i++) {
		if (target_path[i] == '/' || target_path[i] == '\\') {
			last = i;
			found = true;
		}
	}
	if (!found)
		return false;
	*prefix_len = last + 1;
	return true;
}

static ErrorResult ini_win_build_candidate(const char *prefix,
										   const char *pid_str,
										   const char *attempt_str,
										   char *out_path, size_t out_size)
{
	char step1[64];
	char step2[64];
	char basename[64];

	voidResult join = fun_string_join(".funi-", pid_str, step1, sizeof(step1));
	if (fun_error_is_error(join.error))
		return ERROR_RESULT_FILE_IO_FAILED;
	join = fun_string_join(step1, "-", step2, sizeof(step2));
	if (fun_error_is_error(join.error))
		return ERROR_RESULT_FILE_IO_FAILED;
	join = fun_string_join(step2, attempt_str, step1, sizeof(step1));
	if (fun_error_is_error(join.error))
		return ERROR_RESULT_FILE_IO_FAILED;
	join = fun_string_join(step1, ".tmp", basename, sizeof(basename));
	if (fun_error_is_error(join.error))
		return ERROR_RESULT_FILE_IO_FAILED;

	join = fun_string_join(prefix, basename, out_path, out_size);
	if (fun_error_is_error(join.error))
		return ERROR_RESULT_PATH_TOO_LONG;
	return ERROR_RESULT_NO_ERROR;
}

static int ini_win_path_entry_exists(const wchar_t *wide_path)
{
	WIN32_FIND_DATAW data;
	HANDLE find = FindFirstFileW(wide_path, &data);
	if (find == INVALID_HANDLE_VALUE)
		return 0;
	FindClose(find);
	return 1;
}

static int ini_win_delete_temp_handle(HANDLE handle, const wchar_t *wide_path)
{
	if (handle && handle != INVALID_HANDLE_VALUE) {
		FILE_DISPOSITION_INFO disposition;
		disposition.DeleteFile = TRUE;
		(void)SetFileInformationByHandle(handle, FileDispositionInfo,
										 &disposition, sizeof(disposition));
		CloseHandle(handle);
	}
	if (!ini_win_path_entry_exists(wide_path))
		return 1;
	if (DeleteFileW(wide_path))
		return 1;
	return !ini_win_path_entry_exists(wide_path);
}

static int ini_win_current_user_sid(PSID sid, DWORD *sid_capacity)
{
	HANDLE token = NULL;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
		return 0;
	DWORD token_storage[128];
	DWORD token_len = 0;
	BOOL ok = GetTokenInformation(token, TokenUser, token_storage,
								  sizeof(token_storage), &token_len);
	int result = 0;
	if (ok) {
		TOKEN_USER *user = (TOKEN_USER *)token_storage;
		if (CopySid(*sid_capacity, sid, user->User.Sid))
			result = 1;
	}
	CloseHandle(token);
	return result;
}

static int ini_win_delete_temp_path(const wchar_t *wide_path)
{
	if (DeleteFileW(wide_path))
		return 1;
	if (!ini_win_path_entry_exists(wide_path))
		return 1;

	/* The temp's copied DACL may lack DELETE and the directory may lack
	 * FILE_DELETE_CHILD. The process is the temp's owner, so it can reopen
	 * with WRITE_DAC (without read data or DELETE), temporarily grant the
	 * caller DELETE (never broadening read access), then delete it. */
	HANDLE handle =
		CreateFileW(wide_path, WRITE_DAC | READ_CONTROL,
					FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
					NULL, OPEN_EXISTING,
					FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (handle == INVALID_HANDLE_VALUE)
		return !ini_win_path_entry_exists(wide_path);

	BY_HANDLE_FILE_INFORMATION info;
	if (!GetFileInformationByHandle(handle, &info) ||
		(info.dwFileAttributes &
		 (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
		CloseHandle(handle);
		return !ini_win_path_entry_exists(wide_path);
	}

	DWORD sid_storage[(SECURITY_MAX_SID_SIZE + 3) / 4];
	DWORD sid_capacity = sizeof(sid_storage);
	DWORD acl_storage[64];
	ACL *acl = (ACL *)acl_storage;
	int allowed = 0;
	if (ini_win_current_user_sid((PSID)sid_storage, &sid_capacity) &&
		InitializeAcl(acl, sizeof(acl_storage), ACL_REVISION) &&
		AddAccessAllowedAceEx(acl, ACL_REVISION, 0, DELETE,
							  (PSID)sid_storage) &&
		SetSecurityInfo(handle, SE_FILE_OBJECT,
						DACL_SECURITY_INFORMATION |
							PROTECTED_DACL_SECURITY_INFORMATION,
						NULL, NULL, acl, NULL) == ERROR_SUCCESS)
		allowed = 1;
	CloseHandle(handle);

	if (allowed) {
		if (DeleteFileW(wide_path))
			return 1;
		if (!ini_win_path_entry_exists(wide_path))
			return 1;
		HANDLE delete_handle = CreateFileW(
			wide_path, DELETE | SYNCHRONIZE,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
			OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
			NULL);
		if (delete_handle != INVALID_HANDLE_VALUE) {
			FILE_DISPOSITION_INFO disposition;
			disposition.DeleteFile = TRUE;
			(void)SetFileInformationByHandle(delete_handle, FileDispositionInfo,
											 &disposition, sizeof(disposition));
			CloseHandle(delete_handle);
		}
	}
	return !ini_win_path_entry_exists(wide_path);
}

static ErrorResult ini_win_source_security_descriptor(FileHandle *source,
													  PSECURITY_DESCRIPTOR *out)
{
	intptr_t native = 0;
	ErrorResult err = file_handle_native(source, &native);
	if (fun_error_is_error(err))
		return err;
	PSECURITY_DESCRIPTOR descriptor = NULL;
	PACL dacl = NULL;
	DWORD result = GetSecurityInfo((HANDLE)native, SE_FILE_OBJECT,
								   DACL_SECURITY_INFORMATION, NULL, NULL, &dacl,
								   NULL, &descriptor);
	if (result != ERROR_SUCCESS)
		return file_io_error_from_win32(
			result, "Failed to read source file security descriptor");
	if (!descriptor)
		return ERROR_RESULT_FILE_IO_FAILED;
	*out = descriptor;
	return ERROR_RESULT_NO_ERROR;
}

/* ------------------------------------------------------------------
 * Portable INI change-stamp wrapper (config lazy guard)
 * ------------------------------------------------------------------ */

ErrorResult fun_platform_ini_change_stamp(FileHandle *handle,
										  ConfigIniChangeStamp *out)
{
	if (!handle || !out)
		return ERROR_RESULT_NULL_POINTER;

	FileHandleChangeStamp stamp;
	ErrorResult err = file_handle_change_stamp(handle, &stamp);
	if (fun_error_is_error(err))
		return err;

	*out = (ConfigIniChangeStamp){
		.size = stamp.size,
		.mtime_sec = stamp.mtime_sec,
		.mtime_nsec = stamp.mtime_nsec,
		.ctime_sec = stamp.ctime_sec,
		.ctime_nsec = stamp.ctime_nsec,
	};
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_win_source_info(FileHandle *source, void *context,
									   FunIniSourceInfo *out)
{
	(void)context;
	if (!source || !out)
		return ERROR_RESULT_NULL_POINTER;
	FileHandleIdentity identity;
	ErrorResult err = file_handle_identity(source, &identity);
	if (fun_error_is_error(err))
		return err;
	*out = (FunIniSourceInfo){
		.dev = identity.dev,
		.ino = identity.ino,
		.volume_serial = identity.volume_serial,
		.file_index = identity.file_index,
		.mode = identity.mode,
		.uid = identity.uid,
		.gid = identity.gid,
		.has_posix_metadata = identity.has_posix_metadata,
	};
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_win_read_source(FileHandle *source, uint64_t offset,
									   void *dest, size_t cap, size_t *got,
									   void *context)
{
	(void)context;
	return fun_async_await_result(
		fun_file_read_at(source, offset, dest, cap, got), -1);
}

static ErrorResult ini_win_create_temp(FileHandle *source,
									   const char *target_path, void *context,
									   FunIniTemp *out)
{
	(void)context;
	if (!source || !target_path || !out)
		return ERROR_RESULT_NULL_POINTER;
	*out = (FunIniTemp){ 0 };

	size_t prefix_len = 0;
	if (!ini_win_path_prefix(target_path, &prefix_len))
		return ERROR_RESULT_FILE_IO_FAILED;

	/* Capture the DACL from the already-open source handle so the temporary
	 * file never has a broader ACL than the source file, even if the target
	 * path is swapped between opening the source and creating the temp. */
	PSECURITY_DESCRIPTOR target_sd = NULL;
	ErrorResult descriptor_error =
		ini_win_source_security_descriptor(source, &target_sd);
	if (fun_error_is_error(descriptor_error))
		return descriptor_error;

	SECURITY_ATTRIBUTES security_attributes = {
		.nLength = sizeof(SECURITY_ATTRIBUTES),
		.lpSecurityDescriptor = target_sd,
		.bInheritHandle = FALSE,
	};

	char pid_str[32];
	voidResult fmt = fun_string_from_int((int64_t)GetCurrentProcessId(), 10,
										 pid_str, sizeof(pid_str));
	ErrorResult result = ERROR_RESULT_FILE_IO_FAILED;
	PACL target_dacl = NULL;
	BOOL dacl_present = FALSE;
	BOOL dacl_defaulted = FALSE;
	if (!GetSecurityDescriptorDacl(target_sd, &dacl_present, &target_dacl,
								   &dacl_defaulted)) {
		result = file_io_error_from_win32(GetLastError(),
										  "Failed to read source file DACL");
		goto cleanup;
	}
	(void)dacl_present;
	(void)dacl_defaulted;
	if (fun_error_is_error(fmt.error))
		goto cleanup;
	size_t pid_digits = (size_t)fun_string_length(pid_str);

	char prefix[CONFIG_INI_PATH_MAX];
	prefix[0] = '\0';

	for (unsigned attempt = 0; attempt < 64; attempt++) {
		char attempt_str[16];
		fmt = fun_string_from_int((int64_t)attempt, 10, attempt_str,
								  sizeof(attempt_str));
		if (fun_error_is_error(fmt.error)) {
			result = ERROR_RESULT_FILE_IO_FAILED;
			goto cleanup;
		}
		size_t attempt_digits = (size_t)fun_string_length(attempt_str);

		/* Exact per-attempt candidate basename length: 6 + digits(pid) + 1 +
		 * digits(attempt) + 4 = digits(pid) + digits(attempt) + 11. */
		size_t candidate_len = prefix_len + pid_digits + attempt_digits + 11;
		if (prefix_len > CONFIG_INI_PATH_MAX ||
			candidate_len >= CONFIG_INI_PATH_MAX) {
			result = ERROR_RESULT_PATH_TOO_LONG;
			goto cleanup;
		}

		if (prefix[0] == '\0') {
			voidResult sub = fun_string_substring(target_path, 0, prefix_len,
												  prefix, sizeof(prefix));
			if (fun_error_is_error(sub.error)) {
				result = ERROR_RESULT_PATH_TOO_LONG;
				goto cleanup;
			}
		}

		ErrorResult build = ini_win_build_candidate(
			prefix, pid_str, attempt_str, out->path, sizeof(out->path));
		if (fun_error_is_error(build)) {
			result = build;
			goto cleanup;
		}

		wchar_t wide_path[MAX_PATH];
		if (MultiByteToWideChar(CP_UTF8, 0, out->path, -1, wide_path,
								MAX_PATH) == 0) {
			result = file_error_from_win32(
				GetLastError(), "Temporary INI path conversion failed");
			goto cleanup;
		}

		HANDLE handle = CreateFileW(
			wide_path, GENERIC_WRITE | WRITE_DAC | DELETE,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			&security_attributes, CREATE_NEW,
			FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
		if (handle == INVALID_HANDLE_VALUE) {
			DWORD error = GetLastError();
			if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS)
				continue;
			if (error == ERROR_ACCESS_DENIED) {
				DWORD attrs = GetFileAttributesW(wide_path);
				if (attrs != INVALID_FILE_ATTRIBUTES)
					continue;
			}
			result = file_open_error_win32_code(
				error, out->path, "Failed to create temporary INI file");
			goto cleanup;
		}

		if (target_dacl) {
			DWORD set_dacl = SetSecurityInfo(
				handle, SE_FILE_OBJECT,
				DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
				NULL, NULL, target_dacl, NULL);
			if (set_dacl != ERROR_SUCCESS) {
				(void)ini_win_delete_temp_handle(handle, wide_path);
				result = file_io_error_from_win32(
					set_dacl, "Failed to restrict temporary INI file ACL");
				goto cleanup;
			}
		}

		out->native = (intptr_t)handle;
		out->open = true;
		out->created = true;
		result = ERROR_RESULT_NO_ERROR;
		goto cleanup;
	}

	result = ERROR_RESULT_FILE_IO_FAILED;

cleanup:
	if (target_sd)
		LocalFree(target_sd);
	if (fun_error_is_error(result))
		out->path[0] = '\0';
	return result;
}

static ErrorResult ini_win_write_temp(FunIniTemp *temp, const void *data,
									  size_t len, void *context)
{
	(void)context;
	if (!temp)
		return ERROR_RESULT_NULL_POINTER;
	if (!temp->open)
		return ERROR_RESULT_FILE_NOT_OPEN;
	if (len == 0)
		return ERROR_RESULT_NO_ERROR;
	if (!data)
		return ERROR_RESULT_NULL_POINTER;

	const unsigned char *cursor = (const unsigned char *)data;
	size_t remaining = len;
	HANDLE handle = (HANDLE)temp->native;
	while (remaining > 0) {
		DWORD chunk = remaining > 0x10000u ? 0x10000u : (DWORD)remaining;
		DWORD written = 0;
		if (!WriteFile(handle, cursor, chunk, &written, NULL))
			return file_io_error_from_win32(
				GetLastError(), "Failed to write temporary INI file");
		if (written == 0)
			return ERROR_RESULT_FILE_IO_FAILED;
		cursor += written;
		remaining -= written;
	}
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_win_flush_temp(FunIniTemp *temp, void *context)
{
	(void)context;
	if (!temp)
		return ERROR_RESULT_NULL_POINTER;
	if (!temp->open)
		return ERROR_RESULT_FILE_NOT_OPEN;
	if (!FlushFileBuffers((HANDLE)temp->native))
		return file_io_error_from_win32(GetLastError(),
										"Failed to flush temporary INI file");
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_win_apply_metadata(FunIniTemp *temp,
										  const FunIniSourceInfo *source,
										  void *context)
{
	(void)source;
	(void)context;
	if (!temp)
		return ERROR_RESULT_NULL_POINTER;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_win_close_temp(FunIniTemp *temp, void *context)
{
	(void)context;
	if (!temp)
		return ERROR_RESULT_NULL_POINTER;
	if (!temp->open)
		return ERROR_RESULT_FILE_NOT_OPEN;
	HANDLE handle = (HANDLE)temp->native;
	temp->open = false;
	temp->native = -1;
	if (!CloseHandle(handle))
		return file_io_error_from_win32(GetLastError(),
										"Failed to close temporary INI file");
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_win_classify_target(const char *target_path,
										   const FunIniSourceInfo *source,
										   bool compare_identity)
{
	if (!target_path)
		return ERROR_RESULT_NULL_POINTER;
	wchar_t wide_path[MAX_PATH];
	if (MultiByteToWideChar(CP_UTF8, 0, target_path, -1, wide_path, MAX_PATH) ==
		0)
		return file_error_from_win32(GetLastError(),
									 "INI target path conversion failed");

	HANDLE handle = CreateFileW(
		wide_path, FILE_READ_ATTRIBUTES,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
		OPEN_EXISTING,
		FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
	if (handle == INVALID_HANDLE_VALUE)
		return file_open_error_win32_code(GetLastError(), target_path,
										  "Failed to classify INI target");

	BY_HANDLE_FILE_INFORMATION info;
	if (!GetFileInformationByHandle(handle, &info)) {
		ErrorResult err = file_io_error_from_win32(
			GetLastError(), "Failed to query INI target information");
		CloseHandle(handle);
		return err;
	}

	ErrorResult result = ERROR_RESULT_NO_ERROR;
	if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
		result = ERROR_RESULT_PATH_INVALID;
	} else if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
		result = ERROR_RESULT_FILE_NOT_REGULAR;
	} else if (GetFileType(handle) != FILE_TYPE_DISK) {
		result = ERROR_RESULT_FILE_NOT_REGULAR;
	} else if (compare_identity) {
		uint64_t file_index = ((uint64_t)info.nFileIndexHigh << 32) |
							  (uint64_t)info.nFileIndexLow;
		if ((uint32_t)info.dwVolumeSerialNumber != source->volume_serial ||
			file_index != source->file_index)
			result = ERROR_RESULT_FILE_IO_FAILED;
	}
	CloseHandle(handle);
	return result;
}

static ErrorResult ini_win_validate_target(const char *target_path,
										   const FunIniSourceInfo *source,
										   void *context)
{
	(void)context;
	if (!target_path || !source)
		return ERROR_RESULT_NULL_POINTER;
	return ini_win_classify_target(target_path, source, true);
}

static ErrorResult
ini_win_replace_target(FunIniTemp *temp, const char *target_path, void *context)
{
	(void)context;
	if (!temp || !target_path)
		return ERROR_RESULT_NULL_POINTER;
	if (!temp->created)
		return ERROR_RESULT_FILE_NOT_FOUND;

	/* Refuse a target that vanished or became a link/non-regular path
	 * immediately before replacement. */
	ErrorResult classify = ini_win_classify_target(target_path, NULL, false);
	if (fun_error_is_error(classify))
		return classify;

	wchar_t target_wide[MAX_PATH];
	wchar_t temp_wide[MAX_PATH];
	if (MultiByteToWideChar(CP_UTF8, 0, target_path, -1, target_wide,
							MAX_PATH) == 0 ||
		MultiByteToWideChar(CP_UTF8, 0, temp->path, -1, temp_wide, MAX_PATH) ==
			0)
		return file_error_from_win32(GetLastError(),
									 "INI replacement path conversion failed");

	DWORD replace_error = ERROR_SUCCESS;
	for (unsigned attempt = 0; attempt < 5; attempt++) {
		if (ReplaceFileW(target_wide, temp_wide, NULL, 0, NULL, NULL)) {
			temp->created = false;
			return ERROR_RESULT_NO_ERROR;
		}
		replace_error = GetLastError();
		if ((replace_error == ERROR_SHARING_VIOLATION ||
			 replace_error == ERROR_LOCK_VIOLATION) &&
			attempt + 1 < 5) {
			Sleep(1 + attempt);
			continue;
		}
		break;
	}
	return file_error_from_win32(replace_error, "Failed to replace INI file");
}

static FunIniDirSyncStatus ini_win_sync_directory(const char *target_path,
												  void *context)
{
	(void)target_path;
	(void)context;
	return FUN_INI_DIR_SYNC_OK;
}

static void ini_win_remove_temp(FunIniTemp *temp, void *context)
{
	(void)context;
	if (!temp)
		return;
	if (temp->open)
		return;
	if (!temp->created)
		return;
	wchar_t wide_path[MAX_PATH];
	if (MultiByteToWideChar(CP_UTF8, 0, temp->path, -1, wide_path, MAX_PATH) ==
		0)
		return;
	if (ini_win_delete_temp_path(wide_path))
		temp->created = false;
}

static MemoryResult ini_win_allocate(size_t size, void *context)
{
	(void)context;
	return fun_memory_allocate(size);
}

static void ini_win_deallocate(Memory memory, void *context)
{
	(void)context;
	Memory value = memory;
	(void)fun_memory_free(&value);
}

static const FunIniWriterOps ini_win_default_ops = {
	.context = NULL,
	.source_info = ini_win_source_info,
	.read_source = ini_win_read_source,
	.create_temp = ini_win_create_temp,
	.write_temp = ini_win_write_temp,
	.flush_temp = ini_win_flush_temp,
	.apply_metadata = ini_win_apply_metadata,
	.close_temp = ini_win_close_temp,
	.validate_target = ini_win_validate_target,
	.replace_target = ini_win_replace_target,
	.sync_directory = ini_win_sync_directory,
	.remove_temp = ini_win_remove_temp,
	.allocate = ini_win_allocate,
	.deallocate = ini_win_deallocate,
#ifdef FUN_INI_TEST_SEAMS
	.on_before_replace = NULL,
#endif
};

const FunIniWriterOps *fun_ini_platform_default_ops(void)
{
	return &ini_win_default_ops;
}
