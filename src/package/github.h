#ifndef PACKAGE_GITHUB_H
#define PACKAGE_GITHUB_H

#include <stddef.h>

#include "package/spec.h"

/*
 * GitHub release-archive dependency installer.
 *
 * Installs github://<owner>/<repo>@<ref>[#sha256=<64 hex>] into
 * vendor/<name> using GitHub release archives over HTTPS through the vendored
 * fundamental DNS/HTTP/TLS stack. No VCS tool or child task is launched.
 * Shared module: no platform branches; platform-specific file work is
 * reached through the package copy ops table.
 */

#define FUN_PACKAGE_GITHUB_COMPRESSED_MAX_BYTES (64u * 1024u * 1024u)
#define FUN_PACKAGE_GITHUB_DECOMPRESSED_MAX_BYTES (256u * 1024u * 1024u)
#define FUN_PACKAGE_GITHUB_METADATA_MAX_BYTES (256u * 1024u)
#define FUN_PACKAGE_GITHUB_MAX_ATTEMPTS 6
#define FUN_PACKAGE_GITHUB_TIMEOUT_MS 30000
#define FUN_PACKAGE_GITHUB_TAG_MAX_BYTES 255

typedef enum {
	FUN_PACKAGE_GITHUB_OK = 0,
	FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT,
	FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC,
	FUN_PACKAGE_GITHUB_ERR_UNSUPPORTED_TRANSPORT,
	FUN_PACKAGE_GITHUB_ERR_INVALID_NAME,
	FUN_PACKAGE_GITHUB_ERR_INVALID_PATH,
	FUN_PACKAGE_GITHUB_ERR_PATH_TOO_LONG,
	FUN_PACKAGE_GITHUB_ERR_INVALID_DESTINATION,
	FUN_PACKAGE_GITHUB_ERR_BUFFER_TOO_SMALL,
	FUN_PACKAGE_GITHUB_ERR_NETWORK,
	FUN_PACKAGE_GITHUB_ERR_RELEASE_METADATA,
	FUN_PACKAGE_GITHUB_ERR_DOWNLOAD,
	FUN_PACKAGE_GITHUB_ERR_ARCHIVE_TOO_LARGE,
	FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH,
	FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID,
	FUN_PACKAGE_GITHUB_ERR_IO,
	FUN_PACKAGE_GITHUB_ERR_OUT_OF_MEMORY,
	FUN_PACKAGE_GITHUB_ERR_ROLLBACK_FAILED
} FunPackageGithubError;

typedef struct {
	char resolved_tag[FUN_PACKAGE_GITHUB_TAG_MAX_BYTES + 1];
	char archive_sha256[65]; /* lowercase 64 hex on success; empty on failure */
} FunPackageGithubResult;

/*
 * Install a GitHub release-archive dependency into vendor/<name>. `result` is
 * mandatory; on entry and on failure both resolved_tag and archive_sha256 are
 * cleared. resolved_tag is empty for commit-hash references; archive_sha256
 * reports the lowercase SHA-256 digest of the downloaded compressed archive on
 * success whether or not the specification supplied a digest.
 */
FunPackageGithubError
fun_package_install_github(const FunDepSpec *spec, const char *name,
						   FunPackageGithubResult *result);

/*
 * Return a stable, non-empty, human-readable message for every result code
 * (including success). Messages are pairwise distinct.
 */
const char *fun_package_github_error_message(FunPackageGithubError error);

/*
 * Format a dependency-named diagnostic into `output`:
 *   - NULL name or NULL output -> NULL_ARGUMENT (nothing written);
 *   - output_size == 0 or buffer smaller than message plus NUL ->
 *     BUFFER_TOO_SMALL (nothing written, never truncated);
 *   - otherwise writes a NUL-terminated message naming the dependency,
 *     escaping ASCII control bytes < 0x20 and 0x7F as \xNN (uppercase hex)
 *     and emitting valid UTF-8 bytes >= 0x80 verbatim.
 */
FunPackageGithubError
fun_package_github_format_error(FunPackageGithubError error, const char *name,
								char *output, size_t output_size);

#endif
