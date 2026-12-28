#ifndef PACKAGE_COPY_H
#define PACKAGE_COPY_H

#include <stddef.h>

#include "package/spec.h"

/*
 * Raw-path recursive directory copy and staged file:// dependency installer.
 *
 * Shared module: platform-specific path handling lives in arch/package/<os>
 * backends and is reached through the internal ops table. This header exposes
 * only the public result enum, limits, and entry points.
 *
 * Path limits:
 *   - FUN_PACKAGE_PATH_MAX_BYTES is the buffer capacity (4096); the maximum
 *     accepted path content is 4095 bytes. Raw/composed paths of 4096 bytes or
 *     more fail with FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG without truncation.
 *   - Any single path component longer than FUN_PACKAGE_NAME_MAX_BYTES (255
 *     UTF-8 bytes) fails with FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG on both
 *     platforms.
 *   - Dependency names are NUL-terminated strings of 1..255 bytes; NUL
 *     terminates the name and is not a name byte.
 */

#define FUN_PACKAGE_PATH_MAX_BYTES 4096
#define FUN_PACKAGE_NAME_MAX_BYTES 255
#define FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS 64

typedef enum {
	FUN_PACKAGE_COPY_OK = 0,
	FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT,
	FUN_PACKAGE_COPY_ERR_INVALID_PATH,
	FUN_PACKAGE_COPY_ERR_INVALID_NAME,
	FUN_PACKAGE_COPY_ERR_INVALID_SPEC,
	FUN_PACKAGE_COPY_ERR_UNSUPPORTED_TRANSPORT,
	FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND,
	FUN_PACKAGE_COPY_ERR_SOURCE_NOT_DIRECTORY,
	FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
	FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY,
	FUN_PACKAGE_COPY_ERR_SOURCE_OVERLAP,
	FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
	FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
	FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
	FUN_PACKAGE_COPY_ERR_IO,
	FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY,
	FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED
} FunPackageCopyError;

/*
 * Copy an existing real source directory to a destination path that must not
 * exist. Raw paths are length-delimited byte slices. Rejects symlinks and
 * reparse points anywhere in the source path or tree, removes a partially
 * created destination on failure, and never touches a manifest.
 */
FunPackageCopyError fun_package_copy_tree(const char *source,
										  size_t source_length,
										  const char *destination,
										  size_t destination_length);

/*
 * Install a file:// dependency specification into vendor/<name> by copying
 * into a bounded staging directory and swapping it into place. Digest fields
 * are ignored in this slice.
 */
FunPackageCopyError fun_package_install_file(const FunDepSpec *spec,
											 const char *name);

/*
 * Return a stable, non-empty, human-readable message for every result code
 * (including success). Messages are pairwise distinct.
 */
const char *fun_package_copy_error_message(FunPackageCopyError error);

#endif
