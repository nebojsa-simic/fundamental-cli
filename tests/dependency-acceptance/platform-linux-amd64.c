#define _DEFAULT_SOURCE

#include "platform.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "fundamental/async/async.h"
#include "fundamental/config/config.h"
#include "fundamental/error/error.h"
#include "fundamental/memory/memory.h"
#include "fundamental/process/process.h"
#include "fundamental/string/string.h"

extern int test_main(void);
extern const char **fun_arch_get_envp(void);
extern void fun_arch_set_envp(const char **envp);
extern char **environ;

static char g_work_abs[4096];
static const char **g_saved_envp = NULL;
static const char *g_env_vector[512];
static char g_path_env[4096];
static char g_name_env[256];
static char g_cpu_env[128];
static char g_empty_dir[4096];
static int g_env_active = 0;
static int g_initial_git_available = 0;
static int g_hide_git = 0;

static size_t linux_text_len(const char *text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

static int linux_text_copy(char *out, size_t cap, const char *text)
{
	size_t length = linux_text_len(text);
	if (length + 1 > cap)
		return 0;
	for (size_t i = 0; i <= length; i++)
		out[i] = text[i];
	return 1;
}

static int linux_text_starts(const char *text, const char *prefix)
{
	size_t i = 0;
	while (prefix[i] != '\0') {
		if (text[i] != prefix[i])
			return 0;
		i++;
	}
	return 1;
}

static int linux_text_equal(const char *left, const char *right)
{
	return fun_string_compare((String)left, (String)right) == 0;
}

static int linux_join_path(char *out, size_t cap, const char *parent,
						   const char *name)
{
	size_t parent_len = linux_text_len(parent);
	size_t name_len = linux_text_len(name);
	if (parent_len + 1 + name_len + 1 > cap)
		return 0;
	for (size_t i = 0; i < parent_len; i++)
		out[i] = parent[i];
	out[parent_len] = '/';
	for (size_t i = 0; i <= name_len; i++)
		out[parent_len + 1 + i] = name[i];
	return 1;
}

static int linux_write_all(int fd, const unsigned char *data, size_t size)
{
	size_t offset = 0;
	while (offset < size) {
		ssize_t written = write(fd, data + offset, size - offset);
		if (written <= 0) {
			if (written < 0 && errno == EINTR)
				continue;
			return 0;
		}
		offset += (size_t)written;
	}
	return 1;
}

bool test_platform_get_exe_dir(char *out_dir, size_t buf_size, void *context)
{
	const char *dir = context != NULL ? (const char *)context :
										TEST_SCRATCH_DIR;
	if (dir[0] == '/') {
		voidResult copied = fun_string_copy(dir, out_dir, buf_size);
		return fun_error_is_ok(copied.error);
	}
	char cwd[2048];
	if (getcwd(cwd, sizeof(cwd)) == NULL)
		return false;
	char joined[4096];
	if (!linux_join_path(joined, sizeof(joined), cwd, dir))
		return false;
	voidResult copied = fun_string_copy(joined, out_dir, buf_size);
	return fun_error_is_ok(copied.error);
}

TestStatus test_platform_remove_tree(const char *path)
{
	struct stat st;
	if (lstat(path, &st) != 0) {
		if (errno == ENOENT || errno == ENOTDIR)
			return TEST_STATUS_OK;
		return TEST_STATUS_FAIL;
	}
	if (S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode)) {
		DIR *dir = opendir(path);
		if (dir == NULL)
			return TEST_STATUS_FAIL;
		struct dirent *entry;
		int ok = 1;
		while ((entry = readdir(dir)) != NULL) {
			if (linux_text_equal(entry->d_name, ".") ||
				linux_text_equal(entry->d_name, ".."))
				continue;
			char child[4096];
			if (!linux_join_path(child, sizeof(child), path, entry->d_name)) {
				ok = 0;
				break;
			}
			if (test_platform_remove_tree(child) != TEST_STATUS_OK) {
				ok = 0;
				break;
			}
		}
		closedir(dir);
		if (!ok)
			return TEST_STATUS_FAIL;
		(void)chmod(path, 0700);
		return rmdir(path) == 0 ? TEST_STATUS_OK : TEST_STATUS_FAIL;
	}
	return unlink(path) == 0 ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_make_dirs(const char *path)
{
	char buffer[4096];
	if (!linux_text_copy(buffer, sizeof(buffer), path))
		return TEST_STATUS_FAIL;
	size_t length = linux_text_len(buffer);
	for (size_t i = 1; i <= length; i++) {
		if (i != length && buffer[i] != '/')
			continue;
		if (i == 1 && buffer[0] == '/')
			continue;
		char saved = buffer[i];
		buffer[i] = '\0';
		if (buffer[0] != '\0') {
			if (mkdir(buffer, 0755) != 0 && errno != EEXIST) {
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
	char cwd[2048];
	if (getcwd(cwd, sizeof(cwd)) == NULL)
		return TEST_STATUS_FAIL;
	if (!linux_join_path(g_work_abs, sizeof(g_work_abs), cwd, TEST_SCRATCH_DIR))
		return TEST_STATUS_FAIL;
	return TEST_STATUS_OK;
}

TestStatus test_platform_cleanup_work(void)
{
	return test_platform_remove_tree(TEST_SCRATCH_DIR);
}

TestStatus test_platform_get_cwd(char *out, size_t cap)
{
	if (getcwd(out, cap) == NULL)
		return TEST_STATUS_FAIL;
	return TEST_STATUS_OK;
}

TestStatus test_platform_set_cwd(const char *path)
{
	return chdir(path) == 0 ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_get_temp_dir(char *out, size_t cap)
{
	if (cap < 5)
		return TEST_STATUS_FAIL;
	(void)fun_string_copy("/tmp", out, cap);
	return TEST_STATUS_OK;
}

TestStatus test_platform_get_absolute(const char *path, char *out, size_t cap)
{
	if (path[0] == '/')
		return fun_error_is_error(fun_string_copy(path, out, cap).error) ?
				   TEST_STATUS_FAIL :
				   TEST_STATUS_OK;
	char cwd[2048];
	if (getcwd(cwd, sizeof(cwd)) == NULL)
		return TEST_STATUS_FAIL;
	char joined[4096];
	if (!linux_join_path(joined, sizeof(joined), cwd, path))
		return TEST_STATUS_FAIL;
	voidResult copied = fun_string_copy(joined, out, cap);
	return fun_error_is_ok(copied.error) ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_is_directory(const char *path, int *is_directory)
{
	*is_directory = 0;
	struct stat st;
	if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode))
		*is_directory = 1;
	return TEST_STATUS_OK;
}

TestStatus test_platform_file_exists(const char *path, int *exists)
{
	*exists = 0;
	struct stat st;
	if (lstat(path, &st) == 0) {
		*exists = 1;
		return TEST_STATUS_OK;
	}
	if (errno == ENOENT || errno == ENOTDIR)
		return TEST_STATUS_OK;
	return TEST_STATUS_FAIL;
}

TestStatus test_platform_path_kind(const char *path, TestPathKind *kind)
{
	struct stat st;
	if (lstat(path, &st) != 0) {
		if (errno == ENOENT || errno == ENOTDIR) {
			*kind = TEST_PATH_MISSING;
			return TEST_STATUS_OK;
		}
		return TEST_STATUS_FAIL;
	}
	if (S_ISLNK(st.st_mode))
		*kind = TEST_PATH_SYMLINK_OR_REPARSE;
	else if (S_ISDIR(st.st_mode))
		*kind = TEST_PATH_DIRECTORY;
	else if (S_ISREG(st.st_mode))
		*kind = TEST_PATH_REGULAR_FILE;
	else
		*kind = TEST_PATH_OTHER;
	return TEST_STATUS_OK;
}

TestStatus test_platform_dir_has_prefix(const char *directory,
										const char *prefix, int *found)
{
	*found = 0;
	DIR *dir = opendir(directory);
	if (dir == NULL) {
		if (errno == ENOENT || errno == ENOTDIR)
			return TEST_STATUS_OK;
		return TEST_STATUS_FAIL;
	}
	size_t prefix_length = linux_text_len(prefix);
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		const char *name = entry->d_name;
		if (linux_text_equal(name, ".") || linux_text_equal(name, ".."))
			continue;
		size_t name_length = linux_text_len(name);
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
	closedir(dir);
	return TEST_STATUS_OK;
}

TestStatus test_platform_write_file(const char *path, const void *data,
									size_t size)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return TEST_STATUS_FAIL;
	int ok = linux_write_all(fd, (const unsigned char *)data, size);
	if (close(fd) != 0)
		ok = 0;
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_read_file(const char *path, char *out, size_t cap,
								   size_t *out_size)
{
	*out_size = 0;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return TEST_STATUS_FAIL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
		(uint64_t)st.st_size > (uint64_t)cap) {
		close(fd);
		return TEST_STATUS_FAIL;
	}
	size_t total = (size_t)st.st_size;
	size_t offset = 0;
	int ok = 1;
	while (offset < total) {
		ssize_t got = read(fd, out + offset, total - offset);
		if (got <= 0) {
			if (got < 0 && errno == EINTR)
				continue;
			ok = 0;
			break;
		}
		offset += (size_t)got;
	}
	close(fd);
	if (!ok)
		return TEST_STATUS_FAIL;
	*out_size = total;
	return TEST_STATUS_OK;
}

TestStatus test_platform_file_equals_bytes(const char *path, const void *data,
										   size_t size, int *equal)
{
	*equal = 0;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return TEST_STATUS_FAIL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
		close(fd);
		return TEST_STATUS_FAIL;
	}
	if ((uint64_t)st.st_size != (uint64_t)size) {
		close(fd);
		*equal = 0;
		return TEST_STATUS_OK;
	}
	unsigned char buffer[4096];
	size_t offset = 0;
	int same = 1;
	while (offset < size) {
		size_t remaining = size - offset;
		size_t amount = remaining > sizeof(buffer) ? sizeof(buffer) : remaining;
		ssize_t got = read(fd, buffer, amount);
		while (got < 0 && errno == EINTR)
			got = read(fd, buffer, amount);
		if (got <= 0 || (size_t)got != amount) {
			same = 0;
			break;
		}
		int32_tResult compared = fun_memory_compare(
			(void *)((const unsigned char *)data + offset), buffer, amount);
		if (fun_error_is_error(compared.error) || compared.value != 0) {
			same = 0;
			break;
		}
		offset += amount;
	}
	close(fd);
	*equal = same;
	return TEST_STATUS_OK;
}

/* ---------------------------------------------------------------------
 * Recursive deterministic snapshot
 * --------------------------------------------------------------------- */

#define LINUX_SNAPSHOT_MAX_ENTRIES 512
#define LINUX_SNAPSHOT_MAX_REL 1024

typedef struct {
	char rel[LINUX_SNAPSHOT_MAX_REL];
	char kind;
	unsigned long long size;
} LinuxSnapEntry;

static LinuxSnapEntry g_snap_entries[LINUX_SNAPSHOT_MAX_ENTRIES];
static size_t g_snap_count = 0;

static int linux_snap_collect(const char *dir_rel_path, const char *prefix)
{
	DIR *dir = opendir(dir_rel_path);
	if (dir == NULL)
		return errno == ENOENT || errno == ENOTDIR ? 1 : 0;
	int result = 1;
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		const char *name = entry->d_name;
		if (linux_text_equal(name, ".") || linux_text_equal(name, ".."))
			continue;
		if (g_snap_count >= LINUX_SNAPSHOT_MAX_ENTRIES) {
			result = -1;
			break;
		}
		LinuxSnapEntry *out = &g_snap_entries[g_snap_count];
		size_t p_len = linux_text_len(prefix);
		size_t n_len = linux_text_len(name);
		if (p_len + (p_len == 0 ? 0 : 1) + n_len + 1 > sizeof(out->rel)) {
			result = -1;
			break;
		}
		for (size_t i = 0; i < p_len; i++)
			out->rel[i] = prefix[i];
		size_t at = p_len;
		if (p_len != 0)
			out->rel[at++] = '/';
		for (size_t i = 0; i <= n_len; i++)
			out->rel[at + i] = name[i];

		char child_path[4096];
		if (!linux_join_path(child_path, sizeof(child_path), dir_rel_path,
							 name)) {
			result = -1;
			break;
		}
		struct stat st;
		if (lstat(child_path, &st) != 0) {
			result = 0;
			break;
		}
		out->kind = 'O';
		out->size = 0;
		if (S_ISLNK(st.st_mode)) {
			out->kind = 'L';
		} else if (S_ISDIR(st.st_mode)) {
			out->kind = 'D';
		} else if (S_ISREG(st.st_mode)) {
			out->kind = 'F';
			out->size = (unsigned long long)st.st_size;
		}
		g_snap_count++;
		if (out->kind == 'D') {
			int sub = linux_snap_collect(child_path, out->rel);
			if (sub != 1) {
				result = sub;
				break;
			}
		}
	}
	closedir(dir);
	return result;
}

static int linux_snap_less(const LinuxSnapEntry *a, const LinuxSnapEntry *b)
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

static void linux_snap_sort(void)
{
	for (size_t i = 1; i < g_snap_count; i++) {
		LinuxSnapEntry key = g_snap_entries[i];
		size_t j = i;
		while (j > 0 && linux_snap_less(&key, &g_snap_entries[j - 1])) {
			g_snap_entries[j] = g_snap_entries[j - 1];
			j--;
		}
		g_snap_entries[j] = key;
	}
}

static int linux_snap_append(char *out, size_t cap, size_t *length,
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

static int linux_snap_append_text(char *out, size_t cap, size_t *length,
								  const char *text)
{
	return linux_snap_append(out, cap, length, text, linux_text_len(text));
}

static int linux_snap_append_uint(char *out, size_t cap, size_t *length,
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
	return linux_snap_append(out, cap, length, reversed, count);
}

TestStatus test_platform_snapshot_tree(const char *path, char *out, size_t cap,
									   size_t *out_length, int *exists)
{
	*exists = 0;
	*out_length = 0;
	struct stat st;
	if (lstat(path, &st) != 0) {
		if (errno == ENOENT || errno == ENOTDIR)
			return TEST_STATUS_OK;
		return TEST_STATUS_FAIL;
	}
	if (!S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode))
		return TEST_STATUS_FAIL;
	*exists = 1;
	g_snap_count = 0;
	int collected = linux_snap_collect(path, "");
	if (collected == -1)
		return TEST_STATUS_OVERFLOW;
	if (collected != 1)
		return TEST_STATUS_FAIL;
	linux_snap_sort();
	size_t length = 0;
	for (size_t i = 0; i < g_snap_count; i++) {
		const LinuxSnapEntry *entry = &g_snap_entries[i];
		char kind_text[2];
		kind_text[0] = entry->kind;
		kind_text[1] = '\0';
		if (!linux_snap_append_text(out, cap, &length, kind_text) ||
			!linux_snap_append_text(out, cap, &length, " ") ||
			!linux_snap_append_uint(out, cap, &length, entry->size) ||
			!linux_snap_append_text(out, cap, &length, " ") ||
			!linux_snap_append_text(out, cap, &length, entry->rel) ||
			!linux_snap_append_text(out, cap, &length, "\n"))
			return TEST_STATUS_OVERFLOW;
		if (entry->kind == 'F') {
			char full[4096];
			if (!linux_join_path(full, sizeof(full), path, entry->rel))
				return TEST_STATUS_OVERFLOW;
			int fd = open(full, O_RDONLY);
			if (fd < 0)
				return TEST_STATUS_FAIL;
			unsigned long long remaining = entry->size;
			unsigned char chunk[4096];
			int ok = 1;
			while (remaining > 0) {
				size_t amount = remaining > sizeof(chunk) ? sizeof(chunk) :
															(size_t)remaining;
				ssize_t got = read(fd, chunk, amount);
				if (got < 0 && errno == EINTR)
					continue;
				if (got <= 0 || (size_t)got != amount) {
					ok = 0;
					break;
				}
				if (!linux_snap_append(out, cap, &length, chunk, (size_t)got)) {
					ok = 0;
					break;
				}
				remaining -= (unsigned long long)got;
			}
			close(fd);
			if (!ok)
				return TEST_STATUS_FAIL;
			if (!linux_snap_append_text(out, cap, &length, "\n"))
				return TEST_STATUS_OVERFLOW;
		}
	}
	*out_length = length;
	return TEST_STATUS_OK;
}

/* ---------------------------------------------------------------------
 * Environment helper (combined envp vector for config and PATH)
 * --------------------------------------------------------------------- */

static int linux_direct_git_version(int *not_found)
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

static int linux_config_reads(const char *name, const char *cpu)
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
			 linux_text_equal(got_name.value, name) &&
			 linux_text_equal(got_cpu.value, cpu);
	fun_config_destroy(&config);
	return ok;
}

static TestStatus linux_apply_env(const char *name, const char *cpu)
{
	if (g_saved_envp == NULL)
		return TEST_STATUS_FAIL;
	if ((name == NULL) != (cpu == NULL))
		return TEST_STATUS_FAIL;
	size_t count = 0;
	size_t max = sizeof(g_env_vector) / sizeof(g_env_vector[0]);
	for (size_t i = 0; g_saved_envp[i] != NULL; i++) {
		const char *entry = g_saved_envp[i];
		int is_path = linux_text_starts(entry, "PATH=");
		int is_fun_name = linux_text_starts(entry, "FUN_NAME=");
		int is_fun_cpu = linux_text_starts(entry, "FUN_CPU=");
		if (is_path && g_hide_git)
			continue;
		if (name != NULL && cpu != NULL && (is_fun_name || is_fun_cpu))
			continue;
		if (count + 4 >= max)
			return TEST_STATUS_FAIL;
		g_env_vector[count++] = entry;
	}
	if (g_hide_git) {
		if (!linux_text_copy(g_path_env, sizeof(g_path_env), "PATH=") ||
			!linux_text_copy(g_path_env + 5, sizeof(g_path_env) - 5,
							 g_empty_dir))
			return TEST_STATUS_FAIL;
		g_env_vector[count++] = g_path_env;
	}
	if (name != NULL && cpu != NULL) {
		if (!linux_text_copy(g_name_env, sizeof(g_name_env), "FUN_NAME=") ||
			!linux_text_copy(g_name_env + 9, sizeof(g_name_env) - 9, name) ||
			!linux_text_copy(g_cpu_env, sizeof(g_cpu_env), "FUN_CPU=") ||
			!linux_text_copy(g_cpu_env + 8, sizeof(g_cpu_env) - 8, cpu))
			return TEST_STATUS_FAIL;
		g_env_vector[count++] = g_name_env;
		g_env_vector[count++] = g_cpu_env;
	}
	g_env_vector[count] = NULL;
	fun_arch_set_envp(g_env_vector);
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
	const char **saved = fun_arch_get_envp();
	if (saved == NULL)
		return TEST_STATUS_FAIL;
	g_saved_envp = saved;
	g_hide_git = hide_git;
	g_initial_git_available = linux_direct_git_version(NULL);
	if (hide_git) {
		if (!linux_join_path(g_empty_dir, sizeof(g_empty_dir), g_work_abs,
							 "empty-path")) {
			g_saved_envp = NULL;
			return TEST_STATUS_FAIL;
		}
		if (test_platform_remove_tree(g_empty_dir) != TEST_STATUS_OK ||
			test_platform_make_dirs(g_empty_dir) != TEST_STATUS_OK) {
			g_saved_envp = NULL;
			return TEST_STATUS_FAIL;
		}
	}
	if (linux_apply_env(name, cpu) != TEST_STATUS_OK) {
		fun_arch_set_envp(g_saved_envp);
		g_saved_envp = NULL;
		return TEST_STATUS_FAIL;
	}
	if (hide_git) {
		int not_found = 0;
		int resolved = linux_direct_git_version(&not_found);
		if (resolved || !not_found) {
			fun_arch_set_envp(g_saved_envp);
			g_saved_envp = NULL;
			return TEST_STATUS_FAIL;
		}
	}
	if (name != NULL && cpu != NULL && !linux_config_reads(name, cpu)) {
		fun_arch_set_envp(g_saved_envp);
		g_saved_envp = NULL;
		return TEST_STATUS_FAIL;
	}
	g_env_active = 1;
	return TEST_STATUS_OK;
}

TestStatus test_platform_env_set_build_config(const char *name, const char *cpu)
{
	if (!g_env_active || name == NULL || cpu == NULL)
		return TEST_STATUS_FAIL;
	if (linux_apply_env(name, cpu) != TEST_STATUS_OK)
		return TEST_STATUS_FAIL;
	if (!linux_config_reads(name, cpu))
		return TEST_STATUS_FAIL;
	if (g_hide_git) {
		int not_found = 0;
		int resolved = linux_direct_git_version(&not_found);
		if (resolved || !not_found)
			return TEST_STATUS_FAIL;
	}
	return TEST_STATUS_OK;
}

TestStatus test_platform_env_end(void)
{
	if (!g_env_active)
		return TEST_STATUS_FAIL;
	fun_arch_set_envp(g_saved_envp);
	g_saved_envp = NULL;
	g_env_active = 0;
	int resolved = linux_direct_git_version(NULL);
	if (resolved != g_initial_git_available)
		return TEST_STATUS_FAIL;
	return TEST_STATUS_OK;
}

int main(void)
{
	fun_arch_set_envp((const char **)environ);
	return test_main();
}
