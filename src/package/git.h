#ifndef PACKAGE_GIT_H
#define PACKAGE_GIT_H

#include <stddef.h>

#include "package/spec.h"

/*
 * Git transport dependency installer.
 *
 * Installs dependencies whose specification uses the git transport
 * (https://, http://, ssh://, git://, git+file://) into vendor/<name> using
 * the literal `git` executable through the vendored fundamental process-spawn
 * API (no shell), then exports the verified commit through `git archive` and
 * extracts only repository-relative arch/, include/, and src/ entries with
 * the vendored fundamental tar extractor.
 *
 * Shared module: no platform branches; platform-specific file work is
 * reached through the package copy ops table. The project working directory
 * is never changed: temporary repositories are addressed with
 * --git-dir=<work>/.git. On Linux the executable is resolved via PATH; on
 * Windows CreateProcessA searches the current/project directory before PATH
 * (documented residual).
 */

#define FUN_PACKAGE_GIT_ARCHIVE_MAX_BYTES (256u * 1024u * 1024u)
#define FUN_PACKAGE_GIT_COMMIT_MAX_BYTES 40
#define FUN_PACKAGE_GIT_REF_MAX_BYTES 255

typedef enum {
	FUN_PACKAGE_GIT_OK = 0,
	FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT,
	FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
	FUN_PACKAGE_GIT_ERR_UNSUPPORTED_TRANSPORT,
	FUN_PACKAGE_GIT_ERR_INVALID_NAME,
	FUN_PACKAGE_GIT_ERR_INVALID_PATH,
	FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG,
	FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION,
	FUN_PACKAGE_GIT_ERR_BUFFER_TOO_SMALL,
	FUN_PACKAGE_GIT_ERR_GIT_NOT_FOUND,
	FUN_PACKAGE_GIT_ERR_REFERENCE,
	FUN_PACKAGE_GIT_ERR_FETCH,
	FUN_PACKAGE_GIT_ERR_ARCHIVE,
	FUN_PACKAGE_GIT_ERR_ARCHIVE_TOO_LARGE,
	FUN_PACKAGE_GIT_ERR_ARCHIVE_INVALID,
	FUN_PACKAGE_GIT_ERR_IO,
	FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY,
	FUN_PACKAGE_GIT_ERR_ROLLBACK_FAILED
} FunPackageGitError;

typedef struct {
	/* Lowercase 40-hex commit, NUL-terminated; empty on failure. */
	char resolved_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1];
} FunPackageGitResult;

/*
 * Install a git dependency into vendor/<name>. `result` is mandatory; on
 * failure its resolved_commit is cleared. Digests are ignored without
 * verification and no digest is recorded.
 */
FunPackageGitError fun_package_install_git(const FunDepSpec *spec,
										   const char *name,
										   FunPackageGitResult *result);

/*
 * Return a stable, non-empty, human-readable message for every result code
 * (including success). Messages are pairwise distinct.
 */
const char *fun_package_git_error_message(FunPackageGitError error);

/*
 * Format a dependency-named diagnostic into `output`:
 *   - NULL name or NULL output -> NULL_ARGUMENT (nothing written);
 *   - output_size == 0 or buffer smaller than message plus NUL ->
 *     BUFFER_TOO_SMALL (nothing written, never truncated);
 *   - otherwise writes a NUL-terminated message naming the dependency,
 *     escaping ASCII control bytes < 0x20 and 0x7F as \xNN (uppercase hex)
 *     and emitting valid UTF-8 bytes >= 0x80 verbatim.
 */
FunPackageGitError fun_package_git_format_error(FunPackageGitError error,
												const char *name, char *output,
												size_t output_size);

#endif
