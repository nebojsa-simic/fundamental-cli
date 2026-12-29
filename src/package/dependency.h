#ifndef PACKAGE_DEPENDENCY_H
#define PACKAGE_DEPENDENCY_H

#include <stddef.h>

#include "fundamental/config/config.h"
#include "package/copy_internal.h"
#include "package/git.h"
#include "package/github.h"
#include "package/manifest.h"
#include "package/marker.h"

/*
 * Shared CLI dependency command orchestration: add, install, remove, list,
 * update, and the dependency stage of init. All output goes through the
 * supplied FunDependencyOps sinks and installer callback so tests can inject
 * deterministic pins and failures without network or git.
 */

typedef void (*FunDependencyWriteFn)(const char *line, void *context);

typedef struct {
	char resolved_tag[FUN_PACKAGE_GITHUB_TAG_MAX_BYTES + 1];
	char archive_sha256[65];
	char resolved_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1];
} FunDependencyPin;

typedef enum {
	FUN_DEPENDENCY_INSTALL_OK = 0,
	FUN_DEPENDENCY_INSTALL_ERR_GITHUB,
	FUN_DEPENDENCY_INSTALL_ERR_GIT,
	FUN_DEPENDENCY_INSTALL_ERR_FILE
} FunDependencyInstallStatus;

typedef struct {
	FunDependencyInstallStatus status;
	FunPackageGithubError github_error;
	FunPackageGitError git_error;
	FunPackageCopyError file_error;
	FunDependencyPin pin;
} FunDependencyInstallOutcome;

typedef struct {
	FunDependencyInstallOutcome (*install)(const FunDepSpec *spec,
										   const char *name, const char *vendor,
										   size_t vendor_length,
										   const FunPackageOps *fs_ops,
										   void *context);
	FunDependencyWriteFn write_stdout; /* complete line, without newline */
	FunDependencyWriteFn write_stderr; /* complete line, without newline */
	const FunPackageOps *fs_ops;
	const char *vendor;
	size_t vendor_length;
	void *context;
} FunDependencyOps;

const FunDependencyOps *fun_dependency_default_ops(void);

int fun_dependency_add(Config *config, int argc, const char **argv,
					   const FunDependencyOps *ops);
int fun_dependency_install(Config *config, int argc, const char **argv,
						   const FunDependencyOps *ops);
int fun_dependency_remove(Config *config, int argc, const char **argv,
						  const FunDependencyOps *ops);
int fun_dependency_list(Config *config, int argc, const char **argv,
						const FunDependencyOps *ops);
int fun_dependency_update(Config *config, int argc, const char **argv,
						  const FunDependencyOps *ops);

void fun_dependency_init_settings(const char *cpu,
								  FunManifestSettings *settings);
int fun_dependency_init_project(Config *config, const FunDependencyOps *ops,
								const FunManifestSettings *settings);

#endif
