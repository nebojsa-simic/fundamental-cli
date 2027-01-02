#define _DEFAULT_SOURCE

#include "platform.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"

extern int test_main(void);
extern void fun_arch_set_envp(const char **envp);
extern char **environ;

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

static int linux_join_path(char *out, size_t cap, const char *parent,
						   const char *name)
{
	char prefix[4096];
	voidResult joined = fun_string_join(parent, "/", prefix, sizeof(prefix));
	if (fun_error_is_error(joined.error))
		return 0;
	joined = fun_string_join(prefix, name, out, cap);
	return fun_error_is_ok(joined.error);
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
			if (fun_string_compare(entry->d_name, ".") == 0 ||
				fun_string_compare(entry->d_name, "..") == 0)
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

TestStatus test_platform_prepare_work(void)
{
	if (test_platform_remove_tree(TEST_SCRATCH_DIR) != TEST_STATUS_OK)
		return TEST_STATUS_FAIL;
	return test_platform_make_dirs(TEST_SCRATCH_DIR);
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

TestStatus test_platform_make_dir(const char *path)
{
	if (mkdir(path, 0700) == 0)
		return TEST_STATUS_OK;
	if (errno == EEXIST) {
		struct stat st;
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode))
			return TEST_STATUS_OK;
	}
	return TEST_STATUS_FAIL;
}

TestStatus test_platform_make_dirs(const char *path)
{
	char buffer[4096];
	if (fun_error_is_error(fun_string_copy(path, buffer, sizeof(buffer)).error))
		return TEST_STATUS_FAIL;
	size_t length = (size_t)fun_string_length(buffer);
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

TestStatus test_platform_is_executable(const char *path, int *is_executable)
{
	*is_executable = 0;
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return TEST_STATUS_OK;
	if (access(path, X_OK) == 0)
		*is_executable = 1;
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

TestCreateResult test_platform_create_dir_link(const char *link_path,
											   const char *target)
{
	TestCreateResult result;
	if (symlink(target, link_path) == 0) {
		result.status = TEST_STATUS_OK;
	} else if (errno == EPERM || errno == EACCES || errno == ENOSYS ||
			   errno == EOPNOTSUPP) {
		result.status = TEST_STATUS_SKIP;
	} else {
		result.status = TEST_STATUS_FAIL;
	}
	return result;
}

TestCreateResult test_platform_create_file_link(const char *link_path,
												const char *target)
{
	return test_platform_create_dir_link(link_path, target);
}

TestStatus test_platform_make_file_readonly(const char *path)
{
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return TEST_STATUS_FAIL;
	mode_t original = st.st_mode & 07777;
	if (chmod(path, 0444) != 0)
		return TEST_STATUS_FAIL;
	int fd = open(path, O_WRONLY);
	if (fd >= 0) {
		close(fd);
		(void)chmod(path, original);
		return TEST_STATUS_SKIP;
	}
	if (errno == EACCES)
		return TEST_STATUS_OK;
	TestStatus status = TEST_STATUS_FAIL;
	(void)chmod(path, original);
	return status;
}

TestStatus test_platform_restore_file_writable(const char *path)
{
	return chmod(path, 0644) == 0 ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

int main(void)
{
	fun_arch_set_envp((const char **)environ);
	return test_main();
}
