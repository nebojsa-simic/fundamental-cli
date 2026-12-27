/*
 * Linux AMD64 platform operations for the streaming INI writer.
 *
 * Zero-libc raw-syscall implementation. Platform ops return platform/file
 * ErrorResult codes only; the portable writer maps them centrally through
 * fun_ini_writer_map_error().
 */

#include "iniReplace.h"

#include "../../../src/config/configIniPlatform.h"
#include "../../../src/config/iniWriter.h"
#include "../../file/linux-amd64/file_error.h"
#include "../../file/linux-amd64/fileHandle.h"
#include "../../file/linux-amd64/syscall_nums.h"

#include "fundamental/string/string.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define INI_SYS_lstat 6
#define INI_SYS_getpid 39
#define INI_SYS_rename 82
#define INI_SYS_unlink 87
#define INI_SYS_fchmod 91
#define INI_SYS_fchown 93

#define INI_O_EXCL 0200
#define INI_ERRNO_EINTR 4
#define INI_ERRNO_EEXIST 17
#define INI_ERRNO_ENOSYS 38
#define INI_ERRNO_ENOTSUP 95
#define INI_S_IFLNK 0120000

struct ini_stat {
	unsigned long st_dev;
	unsigned long st_ino;
	unsigned long st_nlink;
	unsigned int st_mode;
	unsigned int st_uid;
	unsigned int st_gid;
	unsigned long st_rdev;
	unsigned long st_size;
	unsigned long st_blksize;
	unsigned long st_blocks;
	unsigned long st_atime;
	unsigned long st_atime_nsec;
	unsigned long st_mtime;
	unsigned long st_mtime_nsec;
	unsigned long st_ctime;
	unsigned long st_ctime_nsec;
	unsigned long __unused[3];
};

static inline long ini_syscall0(long n)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n)
						 : "rcx", "r11", "memory");
	return ret;
}

static inline long ini_syscall1(long n, long a1)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1)
						 : "rcx", "r11", "memory");
	return ret;
}

static inline long ini_syscall2(long n, long a1, long a2)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1), "S"(a2)
						 : "rcx", "r11", "memory");
	return ret;
}

static inline long ini_syscall3(long n, long a1, long a2, long a3)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1), "S"(a2), "d"(a3)
						 : "rcx", "r11", "memory");
	return ret;
}

/* ------------------------------------------------------------------
 * Owner/fchown test seam (tests-only compile define)
 * ------------------------------------------------------------------ */

#ifdef FUN_INI_TEST_SEAMS
static FunIniLinuxOwnerTestMode g_owner_test_mode = FUN_INI_LINUX_OWNER_REAL;
static uint32_t g_owner_test_uid = 0;
static uint32_t g_owner_test_gid = 0;
static unsigned g_owner_test_calls = 0;

void fun_ini_linux_set_owner_test_mode(FunIniLinuxOwnerTestMode mode)
{
	g_owner_test_mode = mode;
	g_owner_test_uid = 0;
	g_owner_test_gid = 0;
	g_owner_test_calls = 0;
}

void fun_ini_linux_get_owner_test_capture(uint32_t *uid, uint32_t *gid,
										  unsigned *calls)
{
	if (uid)
		*uid = g_owner_test_uid;
	if (gid)
		*gid = g_owner_test_gid;
	if (calls)
		*calls = g_owner_test_calls;
}
#endif

/* ------------------------------------------------------------------
 * Directory-sync classifier
 * ------------------------------------------------------------------ */

FunIniDirSyncStatus fun_ini_linux_classify_dir_sync(long err)
{
	if (err < 0)
		err = -err;
	if (err == 0)
		return FUN_INI_DIR_SYNC_OK;
	if (err == ARCH_ERRNO_EINVAL || err == INI_ERRNO_ENOTSUP ||
		err == INI_ERRNO_ENOSYS)
		return FUN_INI_DIR_SYNC_UNSUPPORTED;
	return FUN_INI_DIR_SYNC_FAILED;
}

/* ------------------------------------------------------------------
 * Path helpers
 * ------------------------------------------------------------------ */

static bool ini_linux_path_prefix(const char *target_path, size_t *prefix_len)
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

static ErrorResult ini_linux_build_candidate(const char *prefix,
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

/* ------------------------------------------------------------------
 * Default operations
 * ------------------------------------------------------------------ */

static ErrorResult ini_linux_source_info(FileHandle *source, void *context,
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

static ErrorResult ini_linux_read_source(FileHandle *source, uint64_t offset,
										 void *dest, size_t cap, size_t *got,
										 void *context)
{
	(void)context;
	return fun_async_await_result(
		fun_file_read_at(source, offset, dest, cap, got), -1);
}

static ErrorResult ini_linux_create_temp(FileHandle *source,
										 const char *target_path, void *context,
										 FunIniTemp *out)
{
	(void)source;
	(void)context;
	if (!target_path || !out)
		return ERROR_RESULT_NULL_POINTER;
	*out = (FunIniTemp){ 0 };

	size_t prefix_len = 0;
	if (!ini_linux_path_prefix(target_path, &prefix_len))
		return ERROR_RESULT_FILE_IO_FAILED;

	char pid_str[32];
	voidResult fmt = fun_string_from_int((int64_t)ini_syscall0(INI_SYS_getpid),
										 10, pid_str, sizeof(pid_str));
	if (fun_error_is_error(fmt.error))
		return ERROR_RESULT_FILE_IO_FAILED;
	size_t pid_digits = (size_t)fun_string_length(pid_str);

	char prefix[CONFIG_INI_PATH_MAX];
	prefix[0] = '\0';
	long flags = O_WRONLY | O_CREAT | INI_O_EXCL | O_NOFOLLOW | O_CLOEXEC;

	for (unsigned attempt = 0; attempt < 64; attempt++) {
		char attempt_str[16];
		fmt = fun_string_from_int((int64_t)attempt, 10, attempt_str,
								  sizeof(attempt_str));
		if (fun_error_is_error(fmt.error))
			return ERROR_RESULT_FILE_IO_FAILED;
		size_t attempt_digits = (size_t)fun_string_length(attempt_str);

		/* Exact per-attempt candidate length: prefix_len + digits(pid) +
		 * digits(attempt) + 11 must stay below CONFIG_INI_PATH_MAX. */
		if (prefix_len > CONFIG_INI_PATH_MAX ||
			prefix_len + pid_digits + attempt_digits + 11 >=
				CONFIG_INI_PATH_MAX)
			return ERROR_RESULT_PATH_TOO_LONG;

		if (prefix[0] == '\0') {
			voidResult sub = fun_string_substring(target_path, 0, prefix_len,
												  prefix, sizeof(prefix));
			if (fun_error_is_error(sub.error))
				return ERROR_RESULT_PATH_TOO_LONG;
		}

		ErrorResult build = ini_linux_build_candidate(
			prefix, pid_str, attempt_str, out->path, sizeof(out->path));
		if (fun_error_is_error(build))
			return build;

		long fd = ini_syscall3(SYS_open, (long)out->path, flags, 0600);
		if (fd < 0) {
			long err = -fd;
			if (err == INI_ERRNO_EEXIST)
				continue;
			return file_error_from_errno(err,
										 "Failed to create temporary INI file");
		}

		out->native = (intptr_t)fd;
		out->open = true;
		out->created = true;
		return ERROR_RESULT_NO_ERROR;
	}

	out->path[0] = '\0';
	return ERROR_RESULT_FILE_IO_FAILED;
}

static ErrorResult ini_linux_write_temp(FunIniTemp *temp, const void *data,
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
	long fd = (long)temp->native;
	while (remaining > 0) {
		size_t chunk = remaining > 0x7ffff000u ? 0x7ffff000u : remaining;
		long written = ini_syscall3(SYS_write, fd, (long)cursor, (long)chunk);
		if (written < 0) {
			long err = -written;
			if (err == INI_ERRNO_EINTR)
				continue;
			return file_io_error_from_errno(
				err, "Failed to write temporary INI file");
		}
		if (written == 0)
			return ERROR_RESULT_FILE_IO_FAILED;
		cursor += written;
		remaining -= (size_t)written;
	}
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_linux_flush_temp(FunIniTemp *temp, void *context)
{
	(void)context;
	if (!temp)
		return ERROR_RESULT_NULL_POINTER;
	if (!temp->open)
		return ERROR_RESULT_FILE_NOT_OPEN;
	long result;
	do {
		result = ini_syscall1(SYS_fsync, (long)temp->native);
	} while (result == -INI_ERRNO_EINTR);
	if (result < 0)
		return file_io_error_from_errno(-result,
										"Failed to flush temporary INI file");
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_linux_apply_metadata(FunIniTemp *temp,
											const FunIniSourceInfo *source,
											void *context)
{
	(void)context;
	if (!temp || !source)
		return ERROR_RESULT_NULL_POINTER;
	if (!temp->open)
		return ERROR_RESULT_FILE_NOT_OPEN;

	long fd = (long)temp->native;
	if (source->has_posix_metadata) {
#ifdef FUN_INI_TEST_SEAMS
		if (g_owner_test_mode == FUN_INI_LINUX_OWNER_FAIL) {
			g_owner_test_uid = source->uid;
			g_owner_test_gid = source->gid;
			g_owner_test_calls++;
			/* Simulated fchown failure (-EPERM) is ignored. */
		} else if (g_owner_test_mode == FUN_INI_LINUX_OWNER_PRESERVE) {
			g_owner_test_uid = source->uid;
			g_owner_test_gid = source->gid;
			g_owner_test_calls++;
			/* Simulated successful fchown: owner preserved. */
		} else {
			g_owner_test_uid = source->uid;
			g_owner_test_gid = source->gid;
			g_owner_test_calls++;
			long ignored = ini_syscall3(INI_SYS_fchown, fd, (long)source->uid,
										(long)source->gid);
			(void)ignored;
		}
#else
		long ignored = ini_syscall3(INI_SYS_fchown, fd, (long)source->uid,
									(long)source->gid);
		(void)ignored;
#endif
	}

	long mode_result =
		ini_syscall2(INI_SYS_fchmod, fd, (long)(source->mode & 07777u));
	if (mode_result < 0)
		return file_io_error_from_errno(
			-mode_result, "Failed to set temporary INI file mode");
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_linux_close_temp(FunIniTemp *temp, void *context)
{
	(void)context;
	if (!temp)
		return ERROR_RESULT_NULL_POINTER;
	if (!temp->open)
		return ERROR_RESULT_FILE_NOT_OPEN;
	long fd = (long)temp->native;
	temp->open = false;
	temp->native = -1;
	long result;
	do {
		result = ini_syscall1(SYS_close, fd);
	} while (result == -INI_ERRNO_EINTR);
	if (result < 0)
		return file_io_error_from_errno(-result,
										"Failed to close temporary INI file");
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_linux_classify_target_path(const char *target_path)
{
	struct ini_stat st;
	long result = ini_syscall2(INI_SYS_lstat, (long)target_path, (long)&st);
	if (result < 0)
		return file_error_from_errno(-result, "Failed to classify INI target");
	unsigned int mode = st.st_mode;
	if ((mode & ARCH_S_IFMT) == INI_S_IFLNK)
		return ERROR_RESULT_PATH_INVALID;
	if (!ARCH_IS_REGULAR(mode))
		return ERROR_RESULT_FILE_NOT_REGULAR;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_linux_validate_target(const char *target_path,
											 const FunIniSourceInfo *source,
											 void *context)
{
	(void)context;
	if (!target_path || !source)
		return ERROR_RESULT_NULL_POINTER;
	struct ini_stat st;
	long result = ini_syscall2(INI_SYS_lstat, (long)target_path, (long)&st);
	if (result < 0)
		return file_error_from_errno(-result, "Failed to classify INI target");
	unsigned int mode = st.st_mode;
	if ((mode & ARCH_S_IFMT) == INI_S_IFLNK)
		return ERROR_RESULT_PATH_INVALID;
	if (!ARCH_IS_REGULAR(mode))
		return ERROR_RESULT_FILE_NOT_REGULAR;
	if (source->has_posix_metadata && ((uint64_t)st.st_dev != source->dev ||
									   (uint64_t)st.st_ino != source->ino))
		return ERROR_RESULT_FILE_IO_FAILED;
	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult ini_linux_replace_target(FunIniTemp *temp,
											const char *target_path,
											void *context)
{
	(void)context;
	if (!temp || !target_path)
		return ERROR_RESULT_NULL_POINTER;
	if (!temp->created)
		return ERROR_RESULT_FILE_NOT_FOUND;

	/* Refuse a target that vanished or became a link/non-regular path
	 * immediately before replacement. */
	ErrorResult classify = ini_linux_classify_target_path(target_path);
	if (fun_error_is_error(classify))
		return classify;

	long result =
		ini_syscall2(INI_SYS_rename, (long)temp->path, (long)target_path);
	if (result < 0)
		return file_error_from_errno(-result, "Failed to replace INI file");

	temp->created = false;
	return ERROR_RESULT_NO_ERROR;
}

static FunIniDirSyncStatus ini_linux_sync_directory(const char *target_path,
													void *context)
{
	(void)context;
	if (!target_path)
		return FUN_INI_DIR_SYNC_FAILED;
	size_t prefix_len = 0;
	if (!ini_linux_path_prefix(target_path, &prefix_len))
		return FUN_INI_DIR_SYNC_FAILED;

	char dir[CONFIG_INI_PATH_MAX];
	voidResult sub =
		fun_string_substring(target_path, 0, prefix_len, dir, sizeof(dir));
	if (fun_error_is_error(sub.error))
		return FUN_INI_DIR_SYNC_FAILED;

	long fd = ini_syscall3(SYS_open, (long)dir,
						   O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
	if (fd < 0)
		return FUN_INI_DIR_SYNC_FAILED;
	long result;
	do {
		result = ini_syscall1(SYS_fsync, fd);
	} while (result == -INI_ERRNO_EINTR);
	(void)ini_syscall1(SYS_close, fd);
	if (result == 0)
		return FUN_INI_DIR_SYNC_OK;
	return fun_ini_linux_classify_dir_sync(-result);
}

static void ini_linux_remove_temp(FunIniTemp *temp, void *context)
{
	(void)context;
	if (!temp || temp->open || !temp->created)
		return;
	(void)ini_syscall1(INI_SYS_unlink, (long)temp->path);
	temp->created = false;
}

static MemoryResult ini_linux_allocate(size_t size, void *context)
{
	(void)context;
	return fun_memory_allocate(size);
}

static void ini_linux_deallocate(Memory memory, void *context)
{
	(void)context;
	Memory value = memory;
	(void)fun_memory_free(&value);
}

static const FunIniWriterOps ini_linux_default_ops = {
	.context = NULL,
	.source_info = ini_linux_source_info,
	.read_source = ini_linux_read_source,
	.create_temp = ini_linux_create_temp,
	.write_temp = ini_linux_write_temp,
	.flush_temp = ini_linux_flush_temp,
	.apply_metadata = ini_linux_apply_metadata,
	.close_temp = ini_linux_close_temp,
	.validate_target = ini_linux_validate_target,
	.replace_target = ini_linux_replace_target,
	.sync_directory = ini_linux_sync_directory,
	.remove_temp = ini_linux_remove_temp,
	.allocate = ini_linux_allocate,
	.deallocate = ini_linux_deallocate,
#ifdef FUN_INI_TEST_SEAMS
	.on_before_replace = NULL,
#endif
};

const FunIniWriterOps *fun_ini_platform_default_ops(void)
{
	return &ini_linux_default_ops;
}
