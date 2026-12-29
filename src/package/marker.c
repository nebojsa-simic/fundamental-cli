#include "package/marker.h"

#include <stdint.h>

#include "fundamental/error/error.h"
#include "fundamental/memory/memory.h"

static FunPackageMarkerError marker_map_copy_error(FunPackageCopyError error)
{
	switch (error) {
	case FUN_PACKAGE_COPY_OK:
		return FUN_PACKAGE_MARKER_OK;
	case FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT:
		return FUN_PACKAGE_MARKER_ERR_NULL_ARGUMENT;
	case FUN_PACKAGE_COPY_ERR_INVALID_NAME:
		return FUN_PACKAGE_MARKER_ERR_INVALID_NAME;
	case FUN_PACKAGE_COPY_ERR_INVALID_PATH:
		return FUN_PACKAGE_MARKER_ERR_INVALID_PATH;
	case FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG:
		return FUN_PACKAGE_MARKER_ERR_PATH_TOO_LONG;
	case FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY:
		return FUN_PACKAGE_MARKER_ERR_OUT_OF_MEMORY;
	default:
		return FUN_PACKAGE_MARKER_ERR_IO;
	}
}

typedef struct {
	char destination[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t destination_length;
	char marker[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t marker_length;
} MarkerPaths;

static FunPackageMarkerError
marker_prepare_paths(const FunPackageOps *fs_ops, const char *vendor,
					 size_t vendor_length, const char *name, MarkerPaths *paths)
{
	size_t name_length = 0;
	FunPackageCopyError error = fun_package_validate_name(name, &name_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return marker_map_copy_error(error);
	error = fun_package_validate_path(fs_ops, vendor, vendor_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return marker_map_copy_error(error);
	error = fun_package_compose_child(paths->destination,
									  &paths->destination_length, vendor,
									  vendor_length, name, name_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return marker_map_copy_error(error);
	error = fun_package_validate_path(fs_ops, paths->destination,
									  paths->destination_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return marker_map_copy_error(error);
	size_t filename_length = 0;
	while (FUN_PACKAGE_MARKER_FILENAME[filename_length] != '\0')
		filename_length++;
	error =
		fun_package_compose_child(paths->marker, &paths->marker_length,
								  paths->destination, paths->destination_length,
								  FUN_PACKAGE_MARKER_FILENAME, filename_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return marker_map_copy_error(error);
	error =
		fun_package_validate_path(fs_ops, paths->marker, paths->marker_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return marker_map_copy_error(error);
	return FUN_PACKAGE_MARKER_OK;
}

static FunPackageMarkerError marker_validate_spec(size_t spec_length)
{
	if (spec_length == 0 || spec_length > (size_t)FUN_PACKAGE_MARKER_MAX_BYTES)
		return FUN_PACKAGE_MARKER_ERR_INVALID_SPEC;
	return FUN_PACKAGE_MARKER_OK;
}

FunPackageMarkerError
fun_package_marker_write(const FunPackageOps *fs_ops, const char *vendor,
						 size_t vendor_length, const char *name,
						 const char *canonical_spec, size_t spec_length)
{
	if (fs_ops == NULL || vendor == NULL || name == NULL ||
		canonical_spec == NULL)
		return FUN_PACKAGE_MARKER_ERR_NULL_ARGUMENT;
	FunPackageMarkerError error = marker_validate_spec(spec_length);
	if (error != FUN_PACKAGE_MARKER_OK)
		return error;

	MarkerPaths paths;
	error = marker_prepare_paths(fs_ops, vendor, vendor_length, name, &paths);
	if (error != FUN_PACKAGE_MARKER_OK)
		return error;

	FunPackageEntryKind kind = FUN_PACKAGE_ENTRY_MISSING;
	FunPackageCopyError probe = fun_package_entry_kind(
		fs_ops, paths.destination, paths.destination_length, &kind);
	if (probe != FUN_PACKAGE_COPY_OK)
		return FUN_PACKAGE_MARKER_ERR_IO;
	if (kind != FUN_PACKAGE_ENTRY_DIRECTORY)
		return FUN_PACKAGE_MARKER_ERR_NOT_INSTALLED;
	if (fs_ops->write_marker_file == NULL)
		return FUN_PACKAGE_MARKER_ERR_IO;
	FunPackageCopyError written = fs_ops->write_marker_file(
		paths.marker, paths.marker_length, canonical_spec, spec_length);
	return marker_map_copy_error(written);
}

FunPackageMarkerError
fun_package_marker_check(const FunPackageOps *fs_ops, const char *vendor,
						 size_t vendor_length, const char *name,
						 const char *canonical_spec, size_t spec_length,
						 FunPackageInstallState *state)
{
	if (fs_ops == NULL || vendor == NULL || name == NULL ||
		canonical_spec == NULL || state == NULL)
		return FUN_PACKAGE_MARKER_ERR_NULL_ARGUMENT;
	FunPackageMarkerError error = marker_validate_spec(spec_length);
	if (error != FUN_PACKAGE_MARKER_OK)
		return error;

	MarkerPaths paths;
	error = marker_prepare_paths(fs_ops, vendor, vendor_length, name, &paths);
	if (error != FUN_PACKAGE_MARKER_OK)
		return error;

	FunPackageEntryKind kind = FUN_PACKAGE_ENTRY_MISSING;
	FunPackageCopyError probe = fun_package_entry_kind(
		fs_ops, paths.destination, paths.destination_length, &kind);
	if (probe != FUN_PACKAGE_COPY_OK)
		return FUN_PACKAGE_MARKER_ERR_IO;
	if (kind != FUN_PACKAGE_ENTRY_DIRECTORY) {
		*state = FUN_PACKAGE_INSTALL_STATE_MISSING;
		return FUN_PACKAGE_MARKER_OK;
	}
	if (fs_ops->read_marker_file == NULL)
		return FUN_PACKAGE_MARKER_ERR_IO;
	char buffer[FUN_PACKAGE_MARKER_MAX_BYTES];
	size_t length = 0;
	FunPackageMarkerReadStatus read_status = FUN_PACKAGE_MARKER_READ_UNREADABLE;
	FunPackageCopyError read =
		fs_ops->read_marker_file(paths.marker, paths.marker_length, buffer,
								 sizeof(buffer), &length, &read_status);
	if (read != FUN_PACKAGE_COPY_OK)
		return marker_map_copy_error(read);
	if (read_status != FUN_PACKAGE_MARKER_READ_OK || length != spec_length) {
		*state = FUN_PACKAGE_INSTALL_STATE_MISMATCH;
		return FUN_PACKAGE_MARKER_OK;
	}
	int32_tResult compared =
		fun_memory_compare((void *)buffer, (void *)canonical_spec, spec_length);
	if (fun_error_is_error(compared.error))
		return FUN_PACKAGE_MARKER_ERR_IO;
	*state = compared.value == 0 ? FUN_PACKAGE_INSTALL_STATE_INSTALLED :
								   FUN_PACKAGE_INSTALL_STATE_MISMATCH;
	return FUN_PACKAGE_MARKER_OK;
}

const char *fun_package_marker_error_message(FunPackageMarkerError error)
{
	switch (error) {
	case FUN_PACKAGE_MARKER_OK:
		return "Package marker operation succeeded";
	case FUN_PACKAGE_MARKER_ERR_NULL_ARGUMENT:
		return "Package marker argument is null";
	case FUN_PACKAGE_MARKER_ERR_INVALID_NAME:
		return "Package marker dependency name is invalid";
	case FUN_PACKAGE_MARKER_ERR_INVALID_SPEC:
		return "Package marker specification length is invalid";
	case FUN_PACKAGE_MARKER_ERR_INVALID_PATH:
		return "Package marker path is invalid";
	case FUN_PACKAGE_MARKER_ERR_PATH_TOO_LONG:
		return "Package marker path exceeds the size limit";
	case FUN_PACKAGE_MARKER_ERR_NOT_INSTALLED:
		return "Package destination is not an installed directory";
	case FUN_PACKAGE_MARKER_ERR_IO:
		return "Package marker file operation failed";
	case FUN_PACKAGE_MARKER_ERR_OUT_OF_MEMORY:
		return "Package marker memory allocation failed";
	}
	return "Unknown package marker error";
}
