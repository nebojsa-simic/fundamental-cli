#ifndef LIBRARY_FILESYSTEM_FILE_CREATE_TEST_HOOKS_H
#define LIBRARY_FILESYSTEM_FILE_CREATE_TEST_HOOKS_H

#ifdef FUNDAMENTAL_TEST_FILE_CREATE_SEAMS

/*
 * Test-only Linux file-create hook. Only declared and compiled when
 * FUNDAMENTAL_TEST_FILE_CREATE_SEAMS is defined by the Linux filesystem test
 * build script; production builds contain no hook symbols.
 */

/* Force platform close failure (nonzero) or clear it (zero). */
void fun_test_file_create_set_close_failure(int enabled);

#endif /* FUNDAMENTAL_TEST_FILE_CREATE_SEAMS */

#endif /* LIBRARY_FILESYSTEM_FILE_CREATE_TEST_HOOKS_H */
