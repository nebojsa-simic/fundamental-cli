#ifndef GITHUB_DEPENDENCY_ARCHIVE_PLATFORM_H
#define GITHUB_DEPENDENCY_ARCHIVE_PLATFORM_H

#include <stddef.h>

/*
 * Platform helper interface for tests/github-dependency-archive.
 *
 * Shared test.c includes only this header (no OS headers, no #ifdef, no C
 * stdlib) and never branches on platform identity. Platform-specific helpers
 * live in platform-windows-amd64.c and platform-linux-amd64.c.
 */

typedef enum {
	TEST_STATUS_OK = 0,
	TEST_STATUS_SKIP,
	TEST_STATUS_FAIL
} TestStatus;

typedef struct {
	TestStatus status;
} TestCreateResult;

typedef enum {
	TEST_CAP_SYMLINK_CREATE = 0,
	TEST_CAP_JUNCTION_CREATE,
	TEST_CAP_LONG_SOURCE_PATH
} TestCapabilityId;

typedef struct {
	int applicable;
	int available;
} TestCapability;

typedef enum {
	TEST_PATH_MISSING = 0,
	TEST_PATH_REGULAR_FILE,
	TEST_PATH_DIRECTORY,
	TEST_PATH_SYMLINK_OR_REPARSE,
	TEST_PATH_OTHER
} TestPathKind;

TestCapability test_platform_capability(TestCapabilityId capability);

TestStatus test_platform_prepare_work(void);
TestStatus test_platform_cleanup_work(void);
TestStatus test_platform_get_cwd(char *out, size_t cap);
TestStatus test_platform_set_cwd(const char *path);

TestStatus test_platform_make_dirs(const char *path);
TestStatus test_platform_write_file(const char *path, const void *data,
									size_t size);
TestStatus test_platform_read_file(const char *path, char *out, size_t cap,
								   size_t *out_length);
TestStatus test_platform_file_equals_bytes(const char *path, const void *data,
										   size_t size, int *equal);
TestStatus test_platform_path_kind(const char *path, TestPathKind *kind);
TestStatus test_platform_remove_tree(const char *path);
TestStatus test_platform_dir_has_prefix(const char *directory,
										const char *prefix, int *found);

TestCreateResult test_platform_create_dir_symlink(const char *link_path,
												  const char *target);
TestCreateResult test_platform_create_junction(const char *junction_path,
											   const char *target);

TestStatus test_platform_get_absolute(const char *path, char *out, size_t cap);

/* Isolate generator config lookups to mock FUN_* environment values. */
TestStatus test_platform_set_config_env(const char *name, const char *cpu);
void test_platform_clear_config_env(void);

/* Entry point shared between test.c and the platform helper entry wrapper. */
int test_main(void);

#endif
