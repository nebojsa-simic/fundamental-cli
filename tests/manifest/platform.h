#ifndef MANIFEST_TEST_PLATFORM_H
#define MANIFEST_TEST_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>

/*
 * Platform helper interface for tests/manifest.
 *
 * Shared test.c includes only this header (no OS headers, no #ifdef, no C
 * stdlib) and uses platform helpers for scratch directories, directory
 * targets, and file read/write/compare.
 */

#define TEST_SCRATCH_DIR "work"
#define TEST_MANIFEST_PATH "work/fun.ini"

typedef enum {
	TEST_STATUS_OK = 0,
	TEST_STATUS_SKIP,
	TEST_STATUS_FAIL
} TestStatus;

typedef struct {
	TestStatus status;
} TestCreateResult;

/* Config get_exe_dir callback pointing at the isolated scratch directory. */
bool test_platform_get_exe_dir(char *out_dir, size_t buf_size, void *context);

TestStatus test_platform_prepare_work(void);
TestStatus test_platform_cleanup_work(void);
TestStatus test_platform_remove_tree(const char *path);
TestStatus test_platform_make_dir(const char *path);
TestStatus test_platform_is_directory(const char *path, int *is_directory);

TestStatus test_platform_write_file(const char *path, const void *data,
									size_t size);
TestStatus test_platform_read_file(const char *path, char *out, size_t cap,
								   size_t *out_size);
TestStatus test_platform_file_equals_bytes(const char *path, const void *data,
										   size_t size, int *equal);
TestStatus test_platform_file_exists(const char *path, int *exists);
TestCreateResult test_platform_create_dir_link(const char *link_path,
											   const char *target);

/* Entry point shared between test.c and the platform helper entry wrapper. */
int test_main(void);

#endif
