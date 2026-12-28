#define _DEFAULT_SOURCE

#include "platform.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

extern int test_main(void);

static int g_platform_skips = 0;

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

TestCapability test_platform_capability(TestCapabilityId capability)
{
	TestCapability result;
	result.applicable = 0;
	result.available = 0;
	result.skip_reason = TEST_SKIP_NONE;
	switch (capability) {
	case TEST_CAP_SYMLINK_CREATE:
		result.applicable = 1;
		result.available = 1;
		break;
	case TEST_CAP_FIFO_CREATE:
	case TEST_CAP_INVALID_UTF8_NAME:
		result.applicable = 1;
		result.available = 1;
		break;
	default:
		break;
	}
	return result;
}

TestExpectation test_platform_expect(TestExpectationId expectation)
{
	TestExpectation result;
	result.applicable = 1;
	result.expected = FUN_PACKAGE_COPY_OK;
	switch (expectation) {
	case TEST_EXPECT_PATH_FORBIDDEN_SYNTAX:
		result.expected = FUN_PACKAGE_COPY_OK;
		break;
	case TEST_EXPECT_PATH_PREFIXED_EXTENDED:
	case TEST_EXPECT_PATH_DEVICE_NAMESPACE:
		result.expected = FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND;
		break;
	case TEST_EXPECT_LITERAL_DRIVE_NAME:
		result.expected = FUN_PACKAGE_COPY_OK;
		break;
	case TEST_EXPECT_ENTRY_FIFO:
		result.expected = FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY;
		break;
	case TEST_EXPECT_ENTRY_INVALID_UTF8_NAME:
		result.expected = FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY;
		break;
	case TEST_EXPECT_ENTRY_SURROGATE_NAME:
		result.applicable = 0;
		break;
	}
	return result;
}

void test_platform_report_skip(TestSkipReason reason)
{
	g_platform_skips++;
	if (reason == TEST_SKIP_SYMLINK_PRIVILEGE)
		printf("SKIP: symlink creation privilege denied\n");
	else
		printf("SKIP: UNC loopback share unavailable\n");
}

int test_platform_skip_count(void)
{
	return g_platform_skips;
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
			if (strcmp(entry->d_name, ".") == 0 ||
				strcmp(entry->d_name, "..") == 0)
				continue;
			char child[4096];
			if (snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) >=
				(int)sizeof(child)) {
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

TestStatus test_platform_make_dirs(const char *path)
{
	size_t length = strlen(path);
	if (length == 0 || length >= 4096)
		return TEST_STATUS_FAIL;
	char buffer[4096];
	memcpy(buffer, path, length + 1);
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

TestStatus test_platform_write_pattern_file(const char *path, size_t size,
											unsigned int seed)
{
	static unsigned char chunk[65536];
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return TEST_STATUS_FAIL;
	size_t offset = 0;
	int ok = 1;
	while (offset < size) {
		size_t amount = size - offset;
		if (amount > sizeof(chunk))
			amount = sizeof(chunk);
		for (size_t i = 0; i < amount; i++)
			chunk[i] = test_pattern_byte(offset + i, seed);
		if (!linux_write_all(fd, chunk, amount)) {
			ok = 0;
			break;
		}
		offset += amount;
	}
	if (close(fd) != 0)
		ok = 0;
	return ok ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_files_equal(const char *a, const char *b, int *equal)
{
	int fd_a = open(a, O_RDONLY);
	if (fd_a < 0)
		return TEST_STATUS_FAIL;
	int fd_b = open(b, O_RDONLY);
	if (fd_b < 0) {
		close(fd_a);
		return TEST_STATUS_FAIL;
	}
	unsigned char buf_a[8192];
	unsigned char buf_b[8192];
	int result = 1;
	int ok = 1;
	for (;;) {
		ssize_t read_a;
		do {
			read_a = read(fd_a, buf_a, sizeof(buf_a));
		} while (read_a < 0 && errno == EINTR);
		ssize_t read_b;
		do {
			read_b = read(fd_b, buf_b, sizeof(buf_b));
		} while (read_b < 0 && errno == EINTR);
		if (read_a < 0 || read_b < 0) {
			ok = 0;
			break;
		}
		if (read_a != read_b) {
			result = 0;
			break;
		}
		if (read_a == 0)
			break;
		if (memcmp(buf_a, buf_b, (size_t)read_a) != 0) {
			result = 0;
			break;
		}
	}
	close(fd_a);
	close(fd_b);
	if (!ok)
		return TEST_STATUS_FAIL;
	if (equal != NULL)
		*equal = result;
	return TEST_STATUS_OK;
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
			memcmp(chunk, expected + offset, (size_t)read_count) != 0) {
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

static TestStatus linux_tree_check(const char *path, int *clean)
{
	struct stat st;
	if (lstat(path, &st) != 0)
		return TEST_STATUS_FAIL;
	if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
		*clean = 0;
		return TEST_STATUS_OK;
	}
	DIR *dir = opendir(path);
	if (dir == NULL)
		return TEST_STATUS_FAIL;
	TestStatus result = TEST_STATUS_OK;
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;
		char child[4096];
		if (snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) >=
			(int)sizeof(child)) {
			result = TEST_STATUS_FAIL;
			break;
		}
		struct stat child_st;
		if (lstat(child, &child_st) != 0) {
			result = TEST_STATUS_FAIL;
			break;
		}
		if (S_ISLNK(child_st.st_mode) ||
			!(S_ISDIR(child_st.st_mode) || S_ISREG(child_st.st_mode))) {
			*clean = 0;
			continue;
		}
		if (S_ISDIR(child_st.st_mode)) {
			result = linux_tree_check(child, clean);
			if (result != TEST_STATUS_OK)
				break;
		}
	}
	closedir(dir);
	return result;
}

TestStatus test_platform_tree_has_only_real_entries(const char *root,
													int *clean)
{
	*clean = 1;
	return linux_tree_check(root, clean);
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
	size_t prefix_length = strlen(prefix);
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		if (strncmp(entry->d_name, prefix, prefix_length) == 0) {
			*found = 1;
			break;
		}
	}
	closedir(dir);
	return TEST_STATUS_OK;
}

TestCreateResult test_platform_create_file_symlink(const char *link_path,
												   const char *target)
{
	TestCreateResult result;
	result.status = symlink(target, link_path) == 0 ? TEST_STATUS_OK :
													  TEST_STATUS_FAIL;
	result.skip_reason = TEST_SKIP_NONE;
	return result;
}

TestCreateResult test_platform_create_dir_symlink(const char *link_path,
												  const char *target)
{
	TestCreateResult result;
	result.status = symlink(target, link_path) == 0 ? TEST_STATUS_OK :
													  TEST_STATUS_FAIL;
	result.skip_reason = TEST_SKIP_NONE;
	return result;
}

TestCreateResult test_platform_create_junction(const char *junction_path,
											   const char *target)
{
	(void)junction_path;
	(void)target;
	TestCreateResult result;
	result.status = TEST_STATUS_FAIL;
	result.skip_reason = TEST_SKIP_NONE;
	return result;
}

TestStatus test_platform_create_fifo(const char *path)
{
	return mkfifo(path, 0600) == 0 ? TEST_STATUS_OK : TEST_STATUS_FAIL;
}

TestStatus test_platform_create_invalid_utf8_entry(const char *directory)
{
	char path[4096];
	size_t length = strlen(directory);
	if (length + 2 >= sizeof(path))
		return TEST_STATUS_FAIL;
	memcpy(path, directory, length);
	path[length] = '/';
	path[length + 1] = (char)0xFF;
	path[length + 2] = '\0';
	int fd = open(path, O_CREAT | O_WRONLY | O_EXCL, 0600);
	if (fd < 0)
		return TEST_STATUS_FAIL;
	close(fd);
	return TEST_STATUS_OK;
}

TestStatus test_platform_create_surrogate_entry(const char *directory)
{
	(void)directory;
	return TEST_STATUS_FAIL;
}

TestStatus test_platform_get_absolute(const char *path, char *out, size_t cap)
{
	if (path[0] == '/') {
		size_t length = strlen(path);
		if (length + 1 > cap)
			return TEST_STATUS_FAIL;
		memcpy(out, path, length + 1);
		return TEST_STATUS_OK;
	}
	char cwd[2048];
	if (getcwd(cwd, sizeof(cwd)) == NULL)
		return TEST_STATUS_FAIL;
	size_t cwd_length = strlen(cwd);
	size_t path_length = strlen(path);
	if (cwd_length + 1 + path_length + 1 > cap)
		return TEST_STATUS_FAIL;
	memcpy(out, cwd, cwd_length);
	out[cwd_length] = '/';
	memcpy(out + cwd_length + 1, path, path_length + 1);
	return TEST_STATUS_OK;
}

TestStatus test_platform_build_unc_loopback_path(const char *relative_path,
												 char *out, size_t cap)
{
	(void)relative_path;
	(void)out;
	(void)cap;
	return TEST_STATUS_FAIL;
}

int main(void)
{
	return test_main();
}
