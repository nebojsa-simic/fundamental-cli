#ifndef PACKAGE_COPY_INTERNAL_H
#define PACKAGE_COPY_INTERNAL_H

#include <stddef.h>

#include "package/copy.h"
#include "package/spec.h"

/*
 * Internal arch contract and injectable ops table for package copy.
 *
 * Shared code (src/package/copy.c) contains no platform branches; it calls the
 * FunPackageOps table unconditionally. Production uses fun_package_default_ops()
 * whose function pointers wrap the fun_package_arch_* implementations selected
 * by the build script. Tests copy the default table and override one entry to
 * inject controlled failures.
 */

typedef enum {
	FUN_PACKAGE_ENTRY_MISSING = 0,
	FUN_PACKAGE_ENTRY_REGULAR_FILE,
	FUN_PACKAGE_ENTRY_DIRECTORY,
	FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE,
	FUN_PACKAGE_ENTRY_OTHER
} FunPackageEntryKind;

typedef enum {
	FUN_PACKAGE_MARKER_READ_OK = 0, /* regular file, bytes read <= capacity */
	FUN_PACKAGE_MARKER_READ_MISSING, /* path absent */
	FUN_PACKAGE_MARKER_READ_TOO_LARGE, /* regular file size > capacity */
	FUN_PACKAGE_MARKER_READ_UNREADABLE /* link/reparse/non-regular/open/read error */
} FunPackageMarkerReadStatus;

/*
 * Directory listing callback. `name` is raw UTF-8/raw byte name (not
 * NUL-terminated); it may be invalid UTF-8 on Linux and is validated by the
 * shared traversal before use. Return 0 to continue listing, non-zero to stop.
 * Name pointers are not retained after the callback returns.
 */
typedef int (*FunPackageListCallback)(const char *name, size_t name_length,
									  FunPackageEntryKind kind, void *context);

typedef struct FunPackageOps {
	FunPackageCopyError (*validate_path)(const char *path, size_t length);
	FunPackageCopyError (*entry_kind)(const char *path, size_t length,
									  FunPackageEntryKind *out);
	FunPackageCopyError (*source_kind)(const char *path, size_t length,
									   FunPackageEntryKind *out);
	FunPackageCopyError (*list_directory)(const char *path, size_t length,
										  FunPackageListCallback callback,
										  void *context);
	FunPackageCopyError (*create_directory)(const char *path, size_t length);
	FunPackageCopyError (*remove_empty_directory)(const char *path,
												  size_t length);
	FunPackageCopyError (*copy_file)(const char *source, size_t source_length,
									 const char *destination,
									 size_t destination_length);
	FunPackageCopyError (*remove_tree)(const char *path, size_t length);
	FunPackageCopyError (*rename_path)(const char *from, size_t from_length,
									   const char *to, size_t to_length);
	FunPackageCopyError (*same_directory)(const char *a, size_t a_length,
										  const char *b, size_t b_length,
										  int *same);
	FunPackageCopyError (*write_marker_file)(const char *path,
											 size_t path_length,
											 const char *bytes,
											 size_t bytes_length);
	FunPackageCopyError (*read_marker_file)(const char *path,
											size_t path_length, char *buffer,
											size_t capacity, size_t *length,
											FunPackageMarkerReadStatus *status);
} FunPackageOps;

/* Backend contract implemented by exactly one arch/package/<platform>/copy.c. */
FunPackageCopyError fun_package_arch_validate_path(const char *path,
												   size_t length);
FunPackageCopyError fun_package_arch_entry_kind(const char *path, size_t length,
												FunPackageEntryKind *out);
FunPackageCopyError fun_package_arch_source_kind(const char *path,
												 size_t length,
												 FunPackageEntryKind *out);
FunPackageCopyError
fun_package_arch_list_directory(const char *path, size_t length,
								FunPackageListCallback callback, void *context);
FunPackageCopyError fun_package_arch_create_directory(const char *path,
													  size_t length);
FunPackageCopyError fun_package_arch_remove_empty_directory(const char *path,
															size_t length);
FunPackageCopyError fun_package_arch_copy_file(const char *source,
											   size_t source_length,
											   const char *destination,
											   size_t destination_length);
FunPackageCopyError fun_package_arch_remove_tree(const char *path,
												 size_t length);
FunPackageCopyError fun_package_arch_rename(const char *from,
											size_t from_length, const char *to,
											size_t to_length);
FunPackageCopyError fun_package_arch_same_directory(const char *a,
													size_t a_length,
													const char *b,
													size_t b_length, int *same);
FunPackageCopyError fun_package_arch_write_marker_file(const char *path,
													   size_t path_length,
													   const char *bytes,
													   size_t bytes_length);
FunPackageCopyError
fun_package_arch_read_marker_file(const char *path, size_t path_length,
								  char *buffer, size_t capacity, size_t *length,
								  FunPackageMarkerReadStatus *status);

extern const FunPackageOps fun_package_default_ops_table;
const FunPackageOps *fun_package_default_ops(void);

FunPackageCopyError fun_package_copy_tree_with_ops(const FunPackageOps *ops,
												   const char *source,
												   size_t source_length,
												   const char *destination,
												   size_t destination_length);

FunPackageCopyError fun_package_install_file_at(const FunDepSpec *spec,
												const char *name,
												const char *vendor,
												size_t vendor_length,
												const FunPackageOps *ops);

FunPackageCopyError
fun_package_swap_staged(const FunPackageOps *ops, const char *vendor,
						size_t vendor_length, const char *name,
						const char *staging, size_t staging_length);

/* ─── Shared validation, path composition, and staged-install helpers ─── */

/*
 * Validate a dependency name with the shared rules (UTF-8, 1..255 bytes,
 * safe path component on both platforms, Windows reserved names rejected,
 * and the reserved `.fun-` prefix rejected ASCII case-insensitively).
 */
FunPackageCopyError fun_package_validate_name(const char *name,
											  size_t *out_length);

/* Validate a length-delimited raw path: basic checks plus ops->validate_path. */
FunPackageCopyError fun_package_validate_path(const FunPackageOps *ops,
											  const char *path, size_t length);

/* Compose `<parent>/<child>` into `out` (NUL-terminated). */
FunPackageCopyError fun_package_compose_child(char *out, size_t *out_length,
											  const char *parent,
											  size_t parent_length,
											  const char *child,
											  size_t child_length);

/* Compute the 16-hex-digit FNV-1a hash used for staging/backup names. */
void fun_package_name_hash_hex(const char *name, size_t name_length,
							   char out[16]);

/*
 * Write `<directory>/VERSION` containing `version` bytes followed by one LF.
 * Version bytes must be 1..255 bytes excluding NUL, CR, and LF; all other
 * bytes (including UTF-8 and reserved reference characters) are written
 * verbatim without encoding or truncation.
 */
FunPackageCopyError fun_package_write_version_file(const FunPackageOps *ops,
												   const char *directory,
												   size_t directory_length,
												   const char *version,
												   size_t version_length);

/* Compose `<vendor>/<prefix><hash_hex>-<index>` into `out`. */
FunPackageCopyError
fun_package_compose_candidate(char *out, size_t *out_length, const char *vendor,
							  size_t vendor_length, const char *prefix,
							  size_t prefix_length, const char hash_hex[16],
							  unsigned index);

/*
 * Validate vendor path, vendor/<name> destination, and all 64 staging and
 * backup candidate paths. On success writes the composed destination and the
 * name hash used for staging/backup candidates.
 */
FunPackageCopyError fun_package_validate_install_paths(
	const FunPackageOps *ops, const char *vendor, size_t vendor_length,
	const char *name, char *destination_out, size_t *destination_length_out,
	char hash_hex_out[16]);

/*
 * Check that vendor (if present) and destination (if present) are real
 * directories. Returns DESTINATION_INVALID for any other kind. On success
 * stores the observed vendor kind in *vendor_kind_out when non-NULL.
 */
FunPackageCopyError fun_package_check_vendor_destination(
	const FunPackageOps *ops, const char *vendor, size_t vendor_length,
	const char *destination, size_t destination_length,
	FunPackageEntryKind *vendor_kind_out);

/*
 * Ensure vendor exists as a real directory given its already-checked kind,
 * creating it exclusively when missing. Sets *vendor_created_out to 1 only
 * when this call created it. Rechecks a DESTINATION_EXISTS creation race and
 * maps non-directory/error results to IO.
 */
FunPackageCopyError fun_package_ensure_vendor(const FunPackageOps *ops,
											  const char *vendor,
											  size_t vendor_length,
											  FunPackageEntryKind vendor_kind,
											  int *vendor_created_out);

/*
 * Populator invoked for a validated, missing staging candidate. Returns OK
 * when the candidate is populated, DESTINATION_EXISTS to retry the next
 * candidate, or any other error to stop selection.
 */
typedef FunPackageCopyError (*FunPackageCandidatePopulator)(
	const FunPackageOps *ops, const char *candidate, size_t candidate_length,
	void *context);

/*
 * Enumerate `.fun-stage-<hash>-<n>` candidates (0..63), skipping non-missing
 * entries and dispatching each missing candidate to `populate`, retrying on
 * DESTINATION_EXISTS. Returns any other error as-is; exhaustion returns IO.
 * Writes the accepted candidate path/length only on success.
 */
FunPackageCopyError fun_package_select_staging_candidate(
	const FunPackageOps *ops, const char *vendor, size_t vendor_length,
	const char hash_hex[16], FunPackageCandidatePopulator populate,
	void *context, char *staging_path, size_t *staging_length);

/*
 * Select a free `.fun-stage-<hash>-<n>` candidate (0..63) and create its
 * directory exclusively. Exhaustion or creation failure returns IO.
 */
FunPackageCopyError
fun_package_create_staging(const FunPackageOps *ops, const char *vendor,
						   size_t vendor_length, const char hash_hex[16],
						   char *staging_path, size_t *staging_length);

/* Clean up a vendor directory created by the installer when empty. */
FunPackageCopyError fun_package_cleanup_vendor(const FunPackageOps *ops,
											   int vendor_created,
											   const char *vendor,
											   size_t vendor_length,
											   FunPackageCopyError result);

/* Reparse/symlink-aware package ops wrappers. */
FunPackageCopyError fun_package_entry_kind(const FunPackageOps *ops,
										   const char *path, size_t length,
										   FunPackageEntryKind *out);
FunPackageCopyError fun_package_list_directory(const FunPackageOps *ops,
											   const char *path, size_t length,
											   FunPackageListCallback callback,
											   void *context);

#endif
