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

#endif
