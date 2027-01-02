#ifndef DEPENDENCY_COMMANDS_TEST_PLATFORM_H
#define DEPENDENCY_COMMANDS_TEST_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>

#define TEST_SCRATCH_DIR "work"

typedef enum {
	TEST_STATUS_OK = 0,
	TEST_STATUS_SKIP,
	TEST_STATUS_FAIL
} TestStatus;

typedef struct {
	TestStatus status;
} TestCreateResult;

typedef enum {
	TEST_PATH_MISSING = 0,
	TEST_PATH_REGULAR_FILE,
	TEST_PATH_DIRECTORY,
	TEST_PATH_SYMLINK_OR_REPARSE,
	TEST_PATH_OTHER
} TestPathKind;

/* Context is an optional NUL-terminated exe-dir path; NULL -> TEST_SCRATCH_DIR. */
bool test_platform_get_exe_dir(char *out_dir, size_t buf_size, void *context);

TestStatus test_platform_prepare_work(void);
TestStatus test_platform_cleanup_work(void);
TestStatus test_platform_remove_tree(const char *path);
TestStatus test_platform_make_dir(const char *path);
TestStatus test_platform_make_dirs(const char *path);
TestStatus test_platform_is_directory(const char *path, int *is_directory);
TestStatus test_platform_file_exists(const char *path, int *exists);
TestStatus test_platform_path_kind(const char *path, TestPathKind *kind);
TestStatus test_platform_is_executable(const char *path, int *is_executable);

TestStatus test_platform_get_cwd(char *out, size_t cap);
TestStatus test_platform_set_cwd(const char *path);

TestStatus test_platform_write_file(const char *path, const void *data,
									size_t size);
TestStatus test_platform_read_file(const char *path, char *out, size_t cap,
								   size_t *out_size);
TestStatus test_platform_file_equals_bytes(const char *path, const void *data,
										   size_t size, int *equal);

TestCreateResult test_platform_create_dir_link(const char *link_path,
											   const char *target);
TestCreateResult test_platform_create_file_link(const char *link_path,
												const char *target);
TestStatus test_platform_make_file_readonly(const char *path);
TestStatus test_platform_restore_file_writable(const char *path);

int test_main(void);

#endif
