#ifndef LIBRARY_FILESYSTEM_PATH_TEST_HOOKS_H
#define LIBRARY_FILESYSTEM_PATH_TEST_HOOKS_H

#ifdef FUNDAMENTAL_TEST_PATH_HOOKS

/*
 * Test-only Windows path hooks. Only declared and compiled when
 * FUNDAMENTAL_TEST_PATH_HOOKS is defined by the Windows filesystem and archive
 * test build scripts; production builds contain no hook symbols.
 */

/* Inject a synthetic current root ("C:" or "\\server\\share"). */
void fun_test_path_set_current_root(const char *root);

/* Force current-root lookup failure (nonzero) or clear it (zero). */
void fun_test_path_set_current_root_failure(int enabled);

/* Clear any injected current root and failure override. */
void fun_test_path_reset_hooks(void);

#endif /* FUNDAMENTAL_TEST_PATH_HOOKS */

#endif /* LIBRARY_FILESYSTEM_PATH_TEST_HOOKS_H */
