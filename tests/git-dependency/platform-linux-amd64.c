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

static size_t linux_text_length(const char *text)
{
	return (size_t)fun_string_length(text);
}

static int linux_join(char *out, size_t cap, const char *left,
					  const char *right)
{
	voidResult joined = fun_string_join(left, right, out, cap);
	return !fun_error_is_error(joined.error);
}

static int linux_join_path(char *out, size_t cap, const char *parent,
						   const char *name)
{
	char prefix[4096];
	if (!linux_join(prefix, sizeof(prefix), parent, "/"))
		return 0;
	return linux_join(out, cap, prefix, name);
}

TestCapability test_platform_capability(TestCapabilityId capability)
{
	TestCapability result;
	result.applicable = 0;
	result.available = 0;
	switch (capability) {
	case TEST_CAP_UNREADABLE_FILE:
		result.applicable = 1;
		result.available = geteuid() != 0 ? 1 : 0;
		break;
	default:
		break;
	}
	return result;
}

TestExpectation test_platform_expect(TestExpectationId expectation)
{
	TestExpectation result;
	result.applicable = 0;
	result.expected = FUN_PACKAGE_GIT_OK;
	(void)expectation;
	return result;
}

TestRawPathExpectation test_platform_colon_backslash_raw_path_expectation(void)
{
	return TEST_RAW_PATH_COLON_BACKSLASH_ACCEPTED;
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

TestStatus test_platform_make_dirs(const char *path)
{
	size_t length = linux_text_length(path);
	if (length == 0 || length >= 4096)
		return TEST_STATUS_FAIL;
	char buffer[4096];
	if (fun_error_is_error(fun_string_copy(path, buffer, sizeof(buffer)).error))
		return TEST_STATUS_FAIL;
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

TestStatus test_platform_write_file(const char *path, const void *data,
									size_t size)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return TEST_STATUS_FAIL;
	int ok = linux_write_all(fd, (const unsigned char *)data, size);
	if (close(fd) != 0)
		ok = 0;
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_file_equals_bytes(const char *path, const void *data,
										   size_t size, int *equal)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return TEST_STATUS_FAIL;
	const unsigned char *expected = (const unsigned char *)data;
	unsigned char chunk[8192];
	size_t offset = 0;
	int result = 1;
	int ok = 1;
	for (;;) {
		ssize_t read_count;
		do {
			read_count = read(fd, chunk, sizeof(chunk));
		} while (read_count < 0 && errno == EINTR);
		if (read_count < 0) {
			ok = 0;
			break;
		}
		if (read_count == 0)
			break;
		if (offset + (size_t)read_count > size ||
			fun_memory_compare((void *)chunk, (void *)(expected + offset),
							   (size_t)read_count)
					.value != 0) {
			result = 0;
			break;
		}
		offset += (size_t)read_count;
	}
	close(fd);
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
	size_t prefix_length = linux_text_length(prefix);
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		size_t name_length = linux_text_length(entry->d_name);
		if (name_length >= prefix_length &&
			fun_memory_compare((void *)entry->d_name, (void *)prefix,
							   prefix_length)
					.value == 0) {
			*found = 1;
			break;
		}
	}
	closedir(dir);
	return TEST_STATUS_OK;
}

TestCreateResult test_platform_create_dir_link(const char *link_path,
											   const char *target)
{
	TestCreateResult result;
	result.status = symlink(target, link_path) == 0 ? TEST_STATUS_OK :
													  TEST_STATUS_FAIL;
	return result;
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
	if (!linux_join_path(out, cap, cwd, path))
		return TEST_STATUS_FAIL;
	return TEST_STATUS_OK;
}

TestStatus test_platform_build_drive_raw_path(const char *relative_path,
											  char *out, size_t cap)
{
	(void)relative_path;
	(void)out;
	(void)cap;
	return TEST_STATUS_FAIL;
}

TestStatus test_platform_build_unc_loopback_path(const char *relative_path,
												 char *out, size_t cap)
{
	(void)relative_path;
	(void)out;
	(void)cap;
	return TEST_STATUS_FAIL;
}

static TestStatus linux_set_tree_readonly(const char *path)
{
	struct stat st;
	if (lstat(path, &st) != 0)
		return TEST_STATUS_FAIL;
	if (S_ISLNK(st.st_mode))
		return TEST_STATUS_OK;
	if (S_ISDIR(st.st_mode)) {
		DIR *dir = opendir(path);
		if (dir == NULL)
			return TEST_STATUS_FAIL;
		struct dirent *entry;
		TestStatus status = TEST_STATUS_OK;
		while ((entry = readdir(dir)) != NULL) {
			if (fun_string_compare(entry->d_name, ".") == 0 ||
				fun_string_compare(entry->d_name, "..") == 0)
				continue;
			char child[4096];
			if (!linux_join_path(child, sizeof(child), path, entry->d_name)) {
				status = TEST_STATUS_FAIL;
				break;
			}
			status = linux_set_tree_readonly(child);
			if (status != TEST_STATUS_OK)
				break;
		}
		closedir(dir);
		return status;
	}
	if (S_ISREG(st.st_mode)) {
		if (chmod(path, 0444) != 0)
			return TEST_STATUS_FAIL;
	}
	return TEST_STATUS_OK;
}

TestStatus test_platform_set_tree_readonly(const char *path)
{
	return linux_set_tree_readonly(path);
}

TestStatus test_platform_hold_file_no_delete(const char *path)
{
	(void)path;
	return TEST_STATUS_FAIL;
}

TestStatus test_platform_make_file_unreadable(const char *path)
{
	return chmod(path, 000) == 0 ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

void test_platform_release_held_file(void)
{
}

int main(void)
{
	fun_arch_set_envp((const char **)environ);
	return test_main();
}
