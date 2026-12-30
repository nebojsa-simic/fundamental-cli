#ifndef DEPENDENCY_ACCEPTANCE_TEST_PLATFORM_H
#define DEPENDENCY_ACCEPTANCE_TEST_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>

#define TEST_SCRATCH_DIR "work"
#define TEST_SNAPSHOT_MAX_BYTES (64 * 1024)

typedef enum {
	TEST_STATUS_OK = 0,
	TEST_STATUS_SKIP,
	TEST_STATUS_FAIL,
	TEST_STATUS_OVERFLOW
} TestStatus;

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
TestStatus test_platform_get_cwd(char *out, size_t cap);
TestStatus test_platform_set_cwd(const char *path);
TestStatus test_platform_get_temp_dir(char *out, size_t cap);
TestStatus test_platform_get_absolute(const char *path, char *out, size_t cap);

TestStatus test_platform_make_dirs(const char *path);
TestStatus test_platform_remove_tree(const char *path);
TestStatus test_platform_is_directory(const char *path, int *is_directory);
TestStatus test_platform_file_exists(const char *path, int *exists);
TestStatus test_platform_path_kind(const char *path, TestPathKind *kind);
TestStatus test_platform_dir_has_prefix(const char *directory,
										const char *prefix, int *found);

TestStatus test_platform_write_file(const char *path, const void *data,
									size_t size);
TestStatus test_platform_read_file(const char *path, char *out, size_t cap,
								   size_t *out_size);
TestStatus test_platform_file_equals_bytes(const char *path, const void *data,
										   size_t size, int *equal);

/*
 * Serialize a directory tree deterministically: records root absence through
 * *exists (0 absent, 1 present; out_length 0 when absent). When present,
 * entries are emitted in sorted relative-path order with entry kind, byte
 * length, and exact file bytes. Returns TEST_STATUS_OVERFLOW when the entry or
 * output capacity is exceeded.
 */
TestStatus test_platform_snapshot_tree(const char *path, char *out, size_t cap,
									   size_t *out_length, int *exists);

/*
 * Owns all config/git environment mutation with save/restore in every path.
 * name/cpu NULL disables build-config mock values; hide_git nonzero makes the
 * literal `git` executable unresolvable. test_platform_env_set_build_config
 * updates build config while git hiding stays active.
 */
TestStatus test_platform_env_begin(const char *name, const char *cpu,
								   int hide_git);
TestStatus test_platform_env_set_build_config(const char *name,
											  const char *cpu);
TestStatus test_platform_env_end(void);

int test_main(void);

#endif
