#ifndef GIT_DEPENDENCY_PLATFORM_H
#define GIT_DEPENDENCY_PLATFORM_H

#include <stddef.h>

#include "package/git.h"

/*
 * Platform helper interface for tests/git-dependency.
 *
 * Shared test.c includes only this header (no OS headers, no #ifdef, no C
 * stdlib) and never branches on platform identity. Platform-specific helpers
 * live in platform-windows-amd64.c and platform-linux-amd64.c; divergent
 * expectations and OS-scoped capabilities are selected through the
 * capability/expectation tables implemented in those files.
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
	TEST_CAP_DELETE_HOLD_FAILURE = 0,
	TEST_CAP_UNREADABLE_FILE,
	TEST_CAP_DRIVE_PATHS,
	TEST_CAP_UNC_LOOPBACK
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

typedef enum {
	TEST_RAW_PATH_COLON_BACKSLASH_INVALID = 0,
	TEST_RAW_PATH_COLON_BACKSLASH_ACCEPTED
} TestRawPathExpectation;

typedef enum { TEST_EXPECT_RAW_WINDOWS_SYNTAX = 0 } TestExpectationId;

typedef struct {
	int applicable;
	FunPackageGitError expected;
} TestExpectation;

TestCapability test_platform_capability(TestCapabilityId capability);
TestExpectation test_platform_expect(TestExpectationId expectation);
TestRawPathExpectation test_platform_colon_backslash_raw_path_expectation(void);

TestStatus test_platform_prepare_work(void);
TestStatus test_platform_cleanup_work(void);
TestStatus test_platform_get_cwd(char *out, size_t cap);
TestStatus test_platform_set_cwd(const char *path);
TestStatus test_platform_get_temp_dir(char *out, size_t cap);

TestStatus test_platform_make_dirs(const char *path);
TestStatus test_platform_write_file(const char *path, const void *data,
									size_t size);
TestStatus test_platform_file_equals_bytes(const char *path, const void *data,
										   size_t size, int *equal);
TestStatus test_platform_path_kind(const char *path, TestPathKind *kind);
TestStatus test_platform_remove_tree(const char *path);
TestStatus test_platform_dir_has_prefix(const char *directory,
										const char *prefix, int *found);

TestCreateResult test_platform_create_dir_link(const char *link_path,
											   const char *target);
TestStatus test_platform_get_absolute(const char *path, char *out, size_t cap);
TestStatus test_platform_build_drive_raw_path(const char *relative_path,
											  char *out, size_t cap);
TestStatus test_platform_build_unc_loopback_path(const char *relative_path,
												 char *out, size_t cap);

/* Platform-specific read-only fixture: Windows files+directories, Linux files. */
TestStatus test_platform_set_tree_readonly(const char *path);

/* Windows exclusive-held file handle denying delete sharing. */
TestStatus test_platform_hold_file_no_delete(const char *path);
/* Make an existing regular file unreadable for the module open path. */
TestStatus test_platform_make_file_unreadable(const char *path);
void test_platform_release_held_file(void);

/* Entry point shared between test.c and the platform helper entry wrapper. */
int test_main(void);

#endif
