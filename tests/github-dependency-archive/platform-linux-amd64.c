#define _DEFAULT_SOURCE

#include "platform.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

extern int test_main(void);
extern void fun_arch_set_envp(const char **envp);

static const char *g_config_env[3];
static const char *g_config_empty_env[1] = { NULL };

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
	switch (capability) {
	case TEST_CAP_SYMLINK_CREATE:
		result.applicable = 1;
		result.available = 1;
		break;
	case TEST_CAP_LONG_SOURCE_PATH:
		result.applicable = 1;
		result.available = 1;
		break;
	default:
		break;
	}
	return result;
}

TestStatus test_platform_set_config_env(const char *name, const char *cpu)
{
	static char name_env[256];
	static char cpu_env[128];
	if (name == NULL || cpu == NULL)
		return TEST_STATUS_FAIL;
	size_t name_length = strlen(name);
	size_t cpu_length = strlen(cpu);
	if (name_length + 10 > sizeof(name_env) || cpu_length + 9 > sizeof(cpu_env))
		return TEST_STATUS_FAIL;
	memcpy(name_env, "FUN_NAME=", 9);
	memcpy(name_env + 9, name, name_length + 1);
	memcpy(cpu_env, "FUN_CPU=", 8);
	memcpy(cpu_env + 8, cpu, cpu_length + 1);
	g_config_env[0] = name_env;
	g_config_env[1] = cpu_env;
	g_config_env[2] = NULL;
	fun_arch_set_envp(g_config_env);
	return TEST_STATUS_OK;
}

void test_platform_clear_config_env(void)
{
	fun_arch_set_envp(g_config_empty_env);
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

TestStatus test_platform_read_file(const char *path, char *out, size_t cap,
								   size_t *out_length)
{
	if (cap == 0)
		return TEST_STATUS_FAIL;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return TEST_STATUS_FAIL;
	size_t total = 0;
	for (;;) {
		if (total + 1 >= cap) {
			close(fd);
			return TEST_STATUS_FAIL;
		}
		ssize_t got = read(fd, out + total, cap - 1 - total);
		if (got < 0) {
			if (errno == EINTR)
				continue;
			close(fd);
			return TEST_STATUS_FAIL;
		}
		if (got == 0)
			break;
		total += (size_t)got;
	}
	close(fd);
	out[total] = '\0';
	if (out_length != NULL)
		*out_length = total;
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

TestCreateResult test_platform_create_dir_symlink(const char *link_path,
												  const char *target)
{
	TestCreateResult result;
	result.status = symlink(target, link_path) == 0 ? TEST_STATUS_OK :
													  TEST_STATUS_FAIL;
	return result;
}

TestCreateResult test_platform_create_junction(const char *junction_path,
											   const char *target)
{
	(void)junction_path;
	(void)target;
	TestCreateResult result;
	result.status = TEST_STATUS_FAIL;
	return result;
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

int main(void)
{
	return test_main();
}
