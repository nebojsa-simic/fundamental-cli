#ifndef FILE_DEPENDENCY_COPY_PLATFORM_H
#define FILE_DEPENDENCY_COPY_PLATFORM_H

#include <stddef.h>

#include "package/copy.h"

/*
 * Platform helper interface for tests/file-dependency-copy.
 *
 * Shared test.c includes only this header (no OS headers, no #ifdef, no C
 * stdlib) and never branches on platform identity. Platform-specific helpers
 * live in platform-windows-amd64.c and platform-linux-amd64.c; divergent
 * expectations and OS-scoped capabilities are selected through the
 * capability/expectation tables implemented in those files.
 */

#define TEST_PATTERN_SEED_DEFAULT 1u

static inline unsigned char test_pattern_byte(size_t index, unsigned int seed)
{
	return (unsigned char)(((index * 131u) ^ (index >> 8) ^ (seed * 17u)) &
						   0xFFu);
}

typedef enum {
	TEST_STATUS_OK = 0,
	TEST_STATUS_SKIP,
	TEST_STATUS_FAIL
} TestStatus;

typedef enum {
	TEST_SKIP_NONE = 0,
	TEST_SKIP_SYMLINK_PRIVILEGE,
	TEST_SKIP_UNC_LOOPBACK
} TestSkipReason;

typedef struct {
	TestStatus status;
	TestSkipReason skip_reason;
} TestCreateResult;

typedef enum {
	TEST_CAP_SYMLINK_CREATE = 0,
	TEST_CAP_JUNCTION_CREATE,
	TEST_CAP_FIFO_CREATE,
	TEST_CAP_INVALID_UTF8_NAME,
	TEST_CAP_UNC_LOOPBACK,
	TEST_CAP_DRIVE_PATHS,
	TEST_CAP_DEVICE_NAMESPACE,
	TEST_CAP_WIDE_COMPONENT_NAME
} TestCapabilityId;

typedef struct {
	int applicable;
	int available;
	TestSkipReason skip_reason;
} TestCapability;

typedef enum {
	TEST_PATH_MISSING = 0,
	TEST_PATH_REGULAR_FILE,
	TEST_PATH_DIRECTORY,
	TEST_PATH_SYMLINK_OR_REPARSE,
	TEST_PATH_OTHER
} TestPathKind;

typedef enum {
	TEST_EXPECT_PATH_FORBIDDEN_SYNTAX = 0,
	TEST_EXPECT_PATH_PREFIXED_EXTENDED,
	TEST_EXPECT_PATH_DEVICE_NAMESPACE,
	TEST_EXPECT_LITERAL_DRIVE_NAME,
	TEST_EXPECT_ENTRY_FIFO,
	TEST_EXPECT_ENTRY_INVALID_UTF8_NAME,
	TEST_EXPECT_ENTRY_SURROGATE_NAME
} TestExpectationId;

typedef struct {
	int applicable;
	FunPackageCopyError expected; /* OK means expected success */
} TestExpectation;

TestCapability test_platform_capability(TestCapabilityId capability);
TestExpectation test_platform_expect(TestExpectationId expectation);
void test_platform_report_skip(TestSkipReason reason);
int test_platform_skip_count(void);

TestStatus test_platform_prepare_work(void);
TestStatus test_platform_cleanup_work(void);
TestStatus test_platform_get_cwd(char *out, size_t cap);
TestStatus test_platform_set_cwd(const char *path);

TestStatus test_platform_make_dirs(const char *path);
TestStatus test_platform_write_file(const char *path, const void *data,
									size_t size);
TestStatus test_platform_write_pattern_file(const char *path, size_t size,
											unsigned int seed);
TestStatus test_platform_files_equal(const char *a, const char *b, int *equal);
TestStatus test_platform_file_equals_bytes(const char *path, const void *data,
										   size_t size, int *equal);
TestStatus test_platform_path_kind(const char *path, TestPathKind *kind);
TestStatus test_platform_tree_has_only_real_entries(const char *root,
													int *clean);
TestStatus test_platform_remove_tree(const char *path);
TestStatus test_platform_dir_has_prefix(const char *directory,
										const char *prefix, int *found);

TestCreateResult test_platform_create_file_symlink(const char *link_path,
												   const char *target);
TestCreateResult test_platform_create_dir_symlink(const char *link_path,
												  const char *target);
TestCreateResult test_platform_create_junction(const char *junction_path,
											   const char *target);
TestStatus test_platform_create_fifo(const char *path);
TestStatus test_platform_create_invalid_utf8_entry(const char *directory);
TestStatus test_platform_create_surrogate_entry(const char *directory);

TestStatus test_platform_get_absolute(const char *path, char *out, size_t cap);
TestStatus test_platform_build_unc_loopback_path(const char *relative_path,
												 char *out, size_t cap);

/* Entry point shared between test.c and the platform helper entry wrapper. */
int test_main(void);

#endif
