#ifndef PACKAGE_GIT_INTERNAL_H
#define PACKAGE_GIT_INTERNAL_H

#include <stddef.h>

#include "package/copy_internal.h"
#include "package/git.h"

/*
 * Internal seams for the git transport installer.
 *
 * Production uses fun_package_git_default_ops() whose run invokes the literal
 * executable `git` through fun_process_spawn (no shell) and
 * fun_package_default_ops() for filesystem operations. Tests replace run with
 * a deterministic fake that records argv exactly and returns scripted
 * process-level outcomes, and may override package copy ops to inject file
 * faults.
 */

typedef struct FunPackageGitOps {
	/*
	 * Run literal `git` with args[0] == "git" and args[1..] verbatim.
	 * Returns OK when the process completed (exit_code is valid and may be
	 * non-zero), GIT_NOT_FOUND when the executable is absent, IO for a
	 * spawn/await failure (including platform command-line limits), or
	 * OUT_OF_MEMORY for allocation failure. Output pointers may be NULL and
	 * capacities may be 0 when a caller does not need that stream.
	 */
	FunPackageGitError (*run)(const char *const *args, char *stdout_data,
							  size_t stdout_capacity, size_t *stdout_length,
							  char *stderr_data, size_t stderr_capacity,
							  size_t *stderr_length, int *exit_code);
} FunPackageGitOps;

typedef struct {
	size_t archive_max_bytes;
} FunPackageGitLimits;

const FunPackageGitOps *fun_package_git_default_ops(void);
FunPackageGitLimits fun_package_git_default_limits(void);

/*
 * Install using explicit vendor root, git runner ops, filesystem ops, and
 * limits. A NULL limits pointer selects the default limits.
 */
FunPackageGitError fun_package_install_git_at(
	const FunDepSpec *spec, const char *name, FunPackageGitResult *result,
	const char *vendor, size_t vendor_length, const FunPackageGitOps *git_ops,
	const FunPackageOps *fs_ops, const FunPackageGitLimits *limits);

#endif
