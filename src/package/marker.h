#ifndef PACKAGE_MARKER_H
#define PACKAGE_MARKER_H

#include <stddef.h>

#include "package/copy_internal.h"

/*
 * Installed-state marker for a dependency vendor directory.
 *
 * The marker is a regular file named `.fun-installed` directly inside
 * `<vendor>/<name>` containing exactly the canonical rendered dependency
 * specification bytes (1..2048 bytes, no trailing newline or NUL). It is never
 * parsed: state is derived by byte comparison with the canonical specification.
 */

#define FUN_PACKAGE_MARKER_FILENAME ".fun-installed"
#define FUN_PACKAGE_MARKER_MAX_BYTES 2048 /* == CONFIG_INI_VALUE_MAX */

typedef enum {
	FUN_PACKAGE_MARKER_OK = 0,
	FUN_PACKAGE_MARKER_ERR_NULL_ARGUMENT,
	FUN_PACKAGE_MARKER_ERR_INVALID_NAME,
	FUN_PACKAGE_MARKER_ERR_INVALID_SPEC,
	FUN_PACKAGE_MARKER_ERR_INVALID_PATH,
	FUN_PACKAGE_MARKER_ERR_PATH_TOO_LONG,
	FUN_PACKAGE_MARKER_ERR_NOT_INSTALLED,
	FUN_PACKAGE_MARKER_ERR_IO,
	FUN_PACKAGE_MARKER_ERR_OUT_OF_MEMORY
} FunPackageMarkerError;

typedef enum {
	FUN_PACKAGE_INSTALL_STATE_INSTALLED = 0,
	FUN_PACKAGE_INSTALL_STATE_MISSING,
	FUN_PACKAGE_INSTALL_STATE_MISMATCH
} FunPackageInstallState;

/*
 * Write the marker for dependency `name` under `vendor`, truncating any
 * existing content. Requires `<vendor>/<name>` to be a real directory (missing,
 * non-directory, symlink, or reparse destination returns NOT_INSTALLED without
 * creating anything).
 */
FunPackageMarkerError
fun_package_marker_write(const FunPackageOps *fs_ops, const char *vendor,
						 size_t vendor_length, const char *name,
						 const char *canonical_spec, size_t spec_length);

/*
 * Compare the marker for dependency `name` under `vendor` against the exact
 * canonical specification bytes. Returns OK for all three states (stored in
 * *state); validation and memory errors return the corresponding error.
 */
FunPackageMarkerError
fun_package_marker_check(const FunPackageOps *fs_ops, const char *vendor,
						 size_t vendor_length, const char *name,
						 const char *canonical_spec, size_t spec_length,
						 FunPackageInstallState *state);

/* Stable, non-empty, human-readable message for every result code. */
const char *fun_package_marker_error_message(FunPackageMarkerError error);

#endif
