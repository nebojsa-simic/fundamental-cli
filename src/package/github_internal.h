#ifndef PACKAGE_GITHUB_INTERNAL_H
#define PACKAGE_GITHUB_INTERNAL_H

#include <stddef.h>

#include "package/copy_internal.h"
#include "package/github.h"

/*
 * Internal seams for the GitHub release-archive installer.
 *
 * Production uses fun_package_github_default_ops() whose http_get wraps the
 * vendored fundamental DNS/HTTP/TLS stack and fun_package_default_ops() for
 * file operations. Tests replace http_get with a deterministic fake and
 * may override package copy ops to inject file faults.
 */

typedef struct FunPackageGithubOps {
	/*
	 * Fetch an HTTPS GET response into `body` (capacity bytes). Returns OK
	 * when a complete HTTP response was received (any status code), NETWORK
	 * on DNS/TLS/HTTP/timeout failure (retryable), OUT_OF_MEMORY on
	 * allocation failure, or NULL_ARGUMENT for invalid pointers.
	 */
	FunPackageGithubError (*http_get)(const char *host, const char *path,
									  unsigned char *body, size_t capacity,
									  size_t *body_length, int *status_code,
									  int *truncated);
} FunPackageGithubOps;

typedef struct {
	size_t compressed_max_bytes;
	size_t decompressed_max_bytes;
	size_t metadata_max_bytes;
	int max_attempts;
} FunPackageGithubLimits;

const FunPackageGithubOps *fun_package_github_default_ops(void);
FunPackageGithubLimits fun_package_github_default_limits(void);

/*
 * Install using explicit vendor root, transport ops, copy ops, and
 * limits. A NULL limits pointer selects the default limits.
 */
FunPackageGithubError fun_package_install_github_at(
	const FunDepSpec *spec, const char *name, FunPackageGithubResult *result,
	const char *vendor, size_t vendor_length,
	const FunPackageGithubOps *github_ops, const FunPackageOps *fs_ops,
	const FunPackageGithubLimits *limits);

#endif
