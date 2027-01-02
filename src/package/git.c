#include "package/git_internal.h"

#include <stdint.h>

#include "fundamental/archive/archive.h"
#include "fundamental/async/async.h"
#include "fundamental/error/error.h"
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"
#include "fundamental/process/process.h"
#include "fundamental/string/string.h"
#include "package/spec_internal.h"

/* ─── Local helpers using fundamental primitives ─────────────────── */

static void git_free_memory(void *pointer)
{
	if (pointer == NULL)
		return;
	Memory memory = pointer;
	fun_memory_free(&memory);
}

static int git_bounded_equal(const char *left, const char *right, size_t length)
{
	int32_tResult compared =
		fun_memory_compare((void *)left, (void *)right, length);
	return !fun_error_is_error(compared.error) && compared.value == 0;
}

static size_t git_text_length(const char *text)
{
	return (size_t)fun_string_length(text);
}

static int git_is_hex_digit(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
		   (c >= 'A' && c <= 'F');
}

static char git_ascii_lower(char c)
{
	if (c >= 'A' && c <= 'Z')
		return (char)(c - 'A' + 'a');
	return c;
}

static int git_all_ascii(const char *data, size_t length)
{
	for (size_t i = 0; i < length; i++) {
		if ((unsigned char)data[i] >= 0x80)
			return 0;
	}
	return 1;
}

static int git_join_two(char *out, size_t capacity, const char *left,
						const char *right)
{
	voidResult joined = fun_string_join(left, right, out, capacity);
	return !fun_error_is_error(joined.error);
}

static int git_join_three(char *out, size_t capacity, const char *first,
						  const char *second, const char *third)
{
	voidResult joined = fun_string_join(first, second, out, capacity);
	if (fun_error_is_error(joined.error))
		return 0;
	joined = fun_string_join(out, third, out, capacity);
	return !fun_error_is_error(joined.error);
}

/* ─── Error mapping ──────────────────────────────────────────────── */

static FunPackageGitError git_map_copy_error(FunPackageCopyError error)
{
	switch (error) {
	case FUN_PACKAGE_COPY_OK:
		return FUN_PACKAGE_GIT_OK;
	case FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT:
		return FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT;
	case FUN_PACKAGE_COPY_ERR_INVALID_NAME:
		return FUN_PACKAGE_GIT_ERR_INVALID_NAME;
	case FUN_PACKAGE_COPY_ERR_INVALID_PATH:
		return FUN_PACKAGE_GIT_ERR_INVALID_PATH;
	case FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG:
		return FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG;
	case FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID:
		return FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION;
	case FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY:
		return FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY;
	case FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED:
		return FUN_PACKAGE_GIT_ERR_ROLLBACK_FAILED;
	default:
		return FUN_PACKAGE_GIT_ERR_IO;
	}
}

/* ─── Pure direct specification validation ───────────────────────── */

typedef struct {
	int is_file_scheme;
	const char *payload;
	size_t payload_length;
} GitSpecInfo;

static FunPackageGitError git_validate_spec(const FunDepSpec *spec,
											GitSpecInfo *info)
{
	if (spec->transport != FUN_DEP_SPEC_TRANSPORT_GIT)
		return FUN_PACKAGE_GIT_ERR_UNSUPPORTED_TRANSPORT;
	const char *prefix = NULL;
	size_t prefix_length = 0;
	int is_file = 0;
	switch (spec->scheme) {
	case FUN_DEP_SPEC_SCHEME_HTTPS:
		prefix = "https://";
		prefix_length = 8;
		break;
	case FUN_DEP_SPEC_SCHEME_HTTP:
		prefix = "http://";
		prefix_length = 7;
		break;
	case FUN_DEP_SPEC_SCHEME_SSH:
		prefix = "ssh://";
		prefix_length = 6;
		break;
	case FUN_DEP_SPEC_SCHEME_GIT:
		prefix = "git://";
		prefix_length = 6;
		break;
	case FUN_DEP_SPEC_SCHEME_GIT_FILE:
		prefix = "git+file://";
		prefix_length = 11;
		is_file = 1;
		break;
	default:
		return FUN_PACKAGE_GIT_ERR_UNSUPPORTED_TRANSPORT;
	}
	if (spec->source == NULL || spec->source_length < prefix_length)
		return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
	if (!git_bounded_equal(spec->source, prefix, prefix_length))
		return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
	const char *payload = spec->source + prefix_length;
	size_t payload_length = spec->source_length - prefix_length;
	if (payload_length == 0)
		return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
	if (!is_file) {
		for (size_t i = 0; i < payload_length; i++) {
			if (payload[i] == '\0')
				return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
		}
	}
	if (spec->has_ref != 0 && spec->has_ref != 1)
		return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
	if (spec->has_ref == 1) {
		if (spec->ref == NULL || spec->ref_length == 0 ||
			spec->ref_length > FUN_PACKAGE_GIT_REF_MAX_BYTES)
			return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
		if (!fun_dep_spec_reference_format_valid(spec->ref, spec->ref_length))
			return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
		if (!git_all_ascii(spec->ref, spec->ref_length))
			return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
	} else if (spec->ref_length != 0) {
		return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
	}
	if (spec->has_digest != 0 && spec->has_digest != 1)
		return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
	if (spec->has_digest == 1) {
		for (size_t i = 0; i < 64; i++) {
			char c = spec->digest[i];
			if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
				return FUN_PACKAGE_GIT_ERR_INVALID_SPEC;
		}
	}
	info->is_file_scheme = is_file;
	info->payload = payload;
	info->payload_length = payload_length;
	return FUN_PACKAGE_GIT_OK;
}

/* ─── Default process runner ─────────────────────────────────────── */

static FunPackageGitError
git_default_run(const char *const *args, char *stdout_data,
				size_t stdout_capacity, size_t *stdout_length,
				char *stderr_data, size_t stderr_capacity,
				size_t *stderr_length, int *exit_code)
{
	if (args == NULL || args[0] == NULL || exit_code == NULL)
		return FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT;
	ProcessResult proc;
	proc._handle = NULL;
	proc.stdout_data = stdout_data;
	proc.stdout_capacity = stdout_capacity;
	proc.stdout_length = 0;
	proc.stderr_data = stderr_data;
	proc.stderr_capacity = stderr_capacity;
	proc.stderr_length = 0;
	proc.exit_code = 0;
	/*
	 * Literal `git`, no shell, cwd unchanged. Linux resolves via PATH;
	 * Windows CreateProcessA searches the current/project directory before
	 * PATH (documented residual in spec/design; no workaround here).
	 * ProcessSpawnOptions.environment is unimplemented so
	 * GIT_TERMINAL_PROMPT cannot be set (documented out-of-scope risk).
	 */
	AsyncResult spawned =
		fun_process_spawn("git", (const char **)args, NULL, &proc);
	fun_async_await(&spawned, -1);
	if (fun_error_is_error(spawned.error)) {
		uint16_t code = spawned.error.code;
		FunPackageGitError error = FUN_PACKAGE_GIT_ERR_IO;
		if (code == ERROR_CODE_PROCESS_NOT_FOUND)
			error = FUN_PACKAGE_GIT_ERR_GIT_NOT_FOUND;
		else if (code == ERROR_CODE_MEMORY_ALLOCATION_FAILED)
			error = FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY;
		(void)fun_process_free(&proc);
		return error;
	}
	if (spawned.status != ASYNC_COMPLETED) {
		(void)fun_process_free(&proc);
		return FUN_PACKAGE_GIT_ERR_IO;
	}
	if (stdout_length != NULL) {
		size_t length = proc.stdout_length;
		if (length > stdout_capacity)
			length = stdout_capacity;
		*stdout_length = length;
	}
	if (stderr_length != NULL) {
		size_t length = proc.stderr_length;
		if (length > stderr_capacity)
			length = stderr_capacity;
		*stderr_length = length;
	}
	*exit_code = proc.exit_code;
	(void)fun_process_free(&proc);
	return FUN_PACKAGE_GIT_OK;
}

static const FunPackageGitOps g_default_git_ops = {
	git_default_run,
};

const FunPackageGitOps *fun_package_git_default_ops(void)
{
	return &g_default_git_ops;
}

FunPackageGitLimits fun_package_git_default_limits(void)
{
	FunPackageGitLimits limits;
	limits.archive_max_bytes = FUN_PACKAGE_GIT_ARCHIVE_MAX_BYTES;
	return limits;
}

/* ─── Command invocation and phase mapping ───────────────────────── */

#define GIT_CAPTURE_CAPACITY 4096
#define GIT_REF_PATTERN_MAX (FUN_PACKAGE_GIT_REF_MAX_BYTES + 32)
#define GIT_OPTION_ARG_MAX (FUN_PACKAGE_PATH_MAX_BYTES + 32)

static FunPackageGitError
git_run_phase(const FunPackageGitOps *ops, const char *const *args,
			  FunPackageGitError phase_error, char *stdout_data,
			  size_t stdout_capacity, size_t *stdout_length, int *exit_code)
{
	char stderr_data[GIT_CAPTURE_CAPACITY];
	size_t stderr_length = 0;
	*stdout_length = 0;
	*exit_code = 0;
	FunPackageGitError run =
		ops->run(args, stdout_data, stdout_capacity, stdout_length, stderr_data,
				 sizeof(stderr_data), &stderr_length, exit_code);
	if (run == FUN_PACKAGE_GIT_ERR_GIT_NOT_FOUND ||
		run == FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY)
		return run;
	if (run != FUN_PACKAGE_GIT_OK)
		return phase_error;
	if (*exit_code != 0)
		return phase_error;
	return FUN_PACKAGE_GIT_OK;
}

/* ─── Reference resolution (read-only, no filesystem writes) ─────── */

/*
 * Strict single-line ls-remote parser: exactly 40 hex digits, TAB, the exact
 * expected refname, and one LF. CR, extra lines, missing LF, or a different
 * refname are malformed. The commit is normalized to lowercase.
 */
static int
git_parse_ls_remote_line(const char *data, size_t length,
						 const char *expected_ref,
						 char commit_out[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1])
{
	size_t expected_length = git_text_length(expected_ref);
	if (length != 40 + 1 + expected_length + 1)
		return 0;
	for (size_t i = 0; i < 40; i++) {
		if (!git_is_hex_digit(data[i]))
			return 0;
	}
	if (data[40] != '\t')
		return 0;
	if (!git_bounded_equal(data + 41, expected_ref, expected_length))
		return 0;
	if (data[length - 1] != '\n')
		return 0;
	for (size_t i = 0; i < 40; i++)
		commit_out[i] = git_ascii_lower(data[i]);
	commit_out[40] = '\0';
	return 1;
}

static FunPackageGitError
git_run_ls_remote(const FunPackageGitOps *ops, const char *source_arg,
				  const char *pattern, const char *expected_ref, int *found,
				  char commit_out[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1])
{
	char stdout_data[GIT_CAPTURE_CAPACITY];
	size_t stdout_length = 0;
	int exit_code = 0;
	const char *args[] = { "git",	   "ls-remote", "--quiet", "--",
						   source_arg, pattern,		NULL };
	FunPackageGitError run =
		git_run_phase(ops, args, FUN_PACKAGE_GIT_ERR_REFERENCE, stdout_data,
					  sizeof(stdout_data), &stdout_length, &exit_code);
	if (run != FUN_PACKAGE_GIT_OK)
		return run;
	(void)exit_code;
	if (stdout_length == 0) {
		*found = 0;
		return FUN_PACKAGE_GIT_OK;
	}
	if (stdout_length > sizeof(stdout_data))
		return FUN_PACKAGE_GIT_ERR_REFERENCE;
	if (!git_parse_ls_remote_line(stdout_data, stdout_length, expected_ref,
								  commit_out))
		return FUN_PACKAGE_GIT_ERR_REFERENCE;
	*found = 1;
	return FUN_PACKAGE_GIT_OK;
}

static FunPackageGitError
git_resolve_commit(const FunPackageGitOps *ops, const FunDepSpec *spec,
				   const char *source_arg, const char *ref_arg,
				   char resolved[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1],
				   char *selector, size_t selector_capacity)
{
	resolved[0] = '\0';
	if (spec->has_ref == 1 && spec->ref_length == 40) {
		int all_hex = 1;
		for (size_t i = 0; i < 40; i++) {
			if (!git_is_hex_digit(ref_arg[i])) {
				all_hex = 0;
				break;
			}
		}
		if (all_hex) {
			for (size_t i = 0; i < 40; i++)
				resolved[i] = git_ascii_lower(ref_arg[i]);
			resolved[40] = '\0';
			if (!git_join_two(selector, selector_capacity, resolved, ""))
				return FUN_PACKAGE_GIT_ERR_REFERENCE;
			return FUN_PACKAGE_GIT_OK;
		}
	}
	if (spec->has_ref == 0) {
		int found = 0;
		FunPackageGitError error = git_run_ls_remote(ops, source_arg, "HEAD",
													 "HEAD", &found, resolved);
		if (error != FUN_PACKAGE_GIT_OK)
			return error;
		if (!found)
			return FUN_PACKAGE_GIT_ERR_REFERENCE;
		if (!git_join_two(selector, selector_capacity, "HEAD", ""))
			return FUN_PACKAGE_GIT_ERR_REFERENCE;
		return FUN_PACKAGE_GIT_OK;
	}
	char tag_pattern[GIT_REF_PATTERN_MAX];
	if (!git_join_two(tag_pattern, sizeof(tag_pattern), "refs/tags/", ref_arg))
		return FUN_PACKAGE_GIT_ERR_REFERENCE;
	char tag_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1];
	int tag_found = 0;
	FunPackageGitError error = git_run_ls_remote(
		ops, source_arg, tag_pattern, tag_pattern, &tag_found, tag_commit);
	if (error != FUN_PACKAGE_GIT_OK)
		return error;
	if (tag_found) {
		char peel_pattern[GIT_REF_PATTERN_MAX];
		if (!git_join_two(peel_pattern, sizeof(peel_pattern), tag_pattern,
						  "^{}"))
			return FUN_PACKAGE_GIT_ERR_REFERENCE;
		char peel_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1];
		int peel_found = 0;
		error = git_run_ls_remote(ops, source_arg, peel_pattern, peel_pattern,
								  &peel_found, peel_commit);
		if (error != FUN_PACKAGE_GIT_OK)
			return error;
		if (peel_found) {
			if (fun_error_is_error(
					fun_string_copy(peel_commit, resolved, 41).error))
				return FUN_PACKAGE_GIT_ERR_REFERENCE;
		} else {
			if (fun_error_is_error(
					fun_string_copy(tag_commit, resolved, 41).error))
				return FUN_PACKAGE_GIT_ERR_REFERENCE;
		}
		if (fun_error_is_error(
				fun_string_copy(tag_pattern, selector, selector_capacity).error))
			return FUN_PACKAGE_GIT_ERR_REFERENCE;
		return FUN_PACKAGE_GIT_OK;
	}
	char branch_pattern[GIT_REF_PATTERN_MAX];
	if (!git_join_two(branch_pattern, sizeof(branch_pattern), "refs/heads/",
					  ref_arg))
		return FUN_PACKAGE_GIT_ERR_REFERENCE;
	int branch_found = 0;
	error = git_run_ls_remote(ops, source_arg, branch_pattern, branch_pattern,
							  &branch_found, resolved);
	if (error != FUN_PACKAGE_GIT_OK)
		return error;
	if (!branch_found)
		return FUN_PACKAGE_GIT_ERR_REFERENCE;
	if (fun_error_is_error(
			fun_string_copy(branch_pattern, selector, selector_capacity).error))
		return FUN_PACKAGE_GIT_ERR_REFERENCE;
	return FUN_PACKAGE_GIT_OK;
}

/* ─── Archive reading, filtering, and extraction ─────────────────── */

static FunPackageGitError git_close_handle(FileHandle *handle)
{
	ErrorResult close_result =
		fun_async_await_result(fun_file_close(handle), -1);
	return fun_error_is_error(close_result) ? FUN_PACKAGE_GIT_ERR_IO :
											  FUN_PACKAGE_GIT_OK;
}

static FunPackageGitError git_read_archive(const char *export_path,
										   const FunPackageGitLimits *limits,
										   unsigned char **data_out,
										   size_t *length_out)
{
	FileHandle handle = { 0 };
	ErrorResult opened = fun_async_await_result(
		fun_file_open(&handle, export_path,
					  (FunFileFlags)(FUN_FILE_READ | FUN_FILE_REQUIRE_EXISTING),
					  FILE_MODE_AUTO),
		-1);
	if (fun_error_is_error(opened)) {
		return FUN_PACKAGE_GIT_ERR_IO;
	}
	uint64_t size = 0;
	ErrorResult size_result =
		fun_async_await_result(fun_file_size_of(&handle, &size), -1);
	if (fun_error_is_error(size_result)) {
		(void)git_close_handle(&handle);
		return FUN_PACKAGE_GIT_ERR_IO;
	}
	if (size > (uint64_t)limits->archive_max_bytes) {
		FunPackageGitError close_error = git_close_handle(&handle);
		if (close_error != FUN_PACKAGE_GIT_OK)
			return close_error;
		return FUN_PACKAGE_GIT_ERR_ARCHIVE_TOO_LARGE;
	}
	if (size == 0) {
		FunPackageGitError close_error = git_close_handle(&handle);
		if (close_error != FUN_PACKAGE_GIT_OK)
			return close_error;
		return FUN_PACKAGE_GIT_ERR_ARCHIVE_INVALID;
	}
	MemoryResult allocation = fun_memory_allocate((size_t)size);
	if (fun_error_is_error(allocation.error)) {
		(void)git_close_handle(&handle);
		return FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY;
	}
	Memory buffer = allocation.value;
	size_t total = 0;
	ErrorResult read_result = fun_async_await_result(
		fun_file_read_whole(&handle, buffer, &total), -1);
	if (fun_error_is_error(read_result) || total != (size_t)size) {
		fun_memory_free(&buffer);
		(void)git_close_handle(&handle);
		return FUN_PACKAGE_GIT_ERR_IO;
	}
	FunPackageGitError close_error = git_close_handle(&handle);
	if (close_error != FUN_PACKAGE_GIT_OK) {
		fun_memory_free(&buffer);
		return close_error;
	}
	*data_out = (unsigned char *)buffer;
	*length_out = total;
	return FUN_PACKAGE_GIT_OK;
}

static int git_path_has_prefix(StringWithLength path, const char *prefix)
{
	size_t prefix_length = git_text_length(prefix);
	if (path.length < prefix_length)
		return 0;
	return git_bounded_equal(path.data, prefix, prefix_length);
}

static bool git_archive_filter(StringWithLength path, void *context)
{
	(void)context;
	return git_path_has_prefix(path, "arch/") ||
		   git_path_has_prefix(path, "include/") ||
		   git_path_has_prefix(path, "src/");
}

/* ─── Staged cleanup helpers ─────────────────────────────────────── */

static FunPackageGitError
git_cleanup_staged(const FunPackageOps *fs_ops, int vendor_created,
				   const char *vendor, size_t vendor_length,
				   const char *staging, size_t staging_length,
				   FunPackageGitError error)
{
	if (staging != NULL) {
		FunPackageCopyError removal =
			fs_ops->remove_tree(staging, staging_length);
		if (removal != FUN_PACKAGE_COPY_OK &&
			error != FUN_PACKAGE_GIT_ERR_ROLLBACK_FAILED)
			error = FUN_PACKAGE_GIT_ERR_IO;
	}
	if (vendor_created) {
		FunPackageCopyError cleanup = fun_package_cleanup_vendor(
			fs_ops, 1, vendor, vendor_length, FUN_PACKAGE_COPY_OK);
		if (cleanup != FUN_PACKAGE_COPY_OK &&
			error != FUN_PACKAGE_GIT_ERR_ROLLBACK_FAILED)
			error = FUN_PACKAGE_GIT_ERR_IO;
	}
	return error;
}

/* ─── Installer ──────────────────────────────────────────────────── */

static FunPackageGitError
git_validate_max_temp_child(const FunPackageOps *fs_ops, const char *vendor,
							size_t vendor_length, const char hash_hex[16])
{
	char staging_max[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t staging_max_length = 0;
	FunPackageCopyError error = fun_package_compose_candidate(
		staging_max, &staging_max_length, vendor, vendor_length, ".fun-stage-",
		11, hash_hex, 63);
	if (error != FUN_PACKAGE_COPY_OK)
		return git_map_copy_error(error);
	char work_max[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t work_max_length = 0;
	error = fun_package_compose_child(work_max, &work_max_length, staging_max,
									  staging_max_length, ".fun-git", 8);
	if (error != FUN_PACKAGE_COPY_OK)
		return git_map_copy_error(error);
	char child_max[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t child_max_length = 0;
	error = fun_package_compose_child(child_max, &child_max_length, work_max,
									  work_max_length, "export.tar", 10);
	if (error != FUN_PACKAGE_COPY_OK)
		return git_map_copy_error(error);
	return git_map_copy_error(
		fun_package_validate_path(fs_ops, child_max, child_max_length));
}

FunPackageGitError fun_package_install_git_at(
	const FunDepSpec *spec, const char *name, FunPackageGitResult *result,
	const char *vendor, size_t vendor_length, const FunPackageGitOps *git_ops,
	const FunPackageOps *fs_ops, const FunPackageGitLimits *limits)
{
	if (result != NULL)
		result->resolved_commit[0] = '\0';
	if (git_ops == NULL || git_ops->run == NULL || fs_ops == NULL ||
		vendor == NULL || spec == NULL || name == NULL || result == NULL)
		return FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT;

	FunPackageGitLimits default_limits = fun_package_git_default_limits();
	if (limits == NULL)
		limits = &default_limits;

	GitSpecInfo info;
	FunPackageGitError error = git_validate_spec(spec, &info);
	if (error != FUN_PACKAGE_GIT_OK)
		return error;

	size_t name_length = 0;
	FunPackageCopyError copy_error =
		fun_package_validate_name(name, &name_length);
	if (copy_error != FUN_PACKAGE_COPY_OK)
		return git_map_copy_error(copy_error);

	/*
	 * One path-validation stage: module ASCII/leading-dash checks first
	 * (INVALID_PATH), then shared length >= 4096 (PATH_TOO_LONG) before
	 * platform syntax (INVALID_PATH).
	 */
	if (info.is_file_scheme) {
		if (!git_all_ascii(info.payload, info.payload_length))
			return FUN_PACKAGE_GIT_ERR_INVALID_PATH;
		if (info.payload[0] == '-')
			return FUN_PACKAGE_GIT_ERR_INVALID_PATH;
		error = git_map_copy_error(fun_package_validate_path(
			fs_ops, info.payload, info.payload_length));
		if (error != FUN_PACKAGE_GIT_OK)
			return error;
	} else {
		if (!git_all_ascii(spec->source, spec->source_length))
			return FUN_PACKAGE_GIT_ERR_INVALID_PATH;
		if (spec->source_length >= FUN_PACKAGE_PATH_MAX_BYTES)
			return FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG;
	}

	if (!git_all_ascii(vendor, vendor_length))
		return FUN_PACKAGE_GIT_ERR_INVALID_PATH;

	char destination[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t destination_length = 0;
	char hash_hex[16];
	copy_error = fun_package_validate_install_paths(
		fs_ops, vendor, vendor_length, name, destination, &destination_length,
		hash_hex);
	if (copy_error != FUN_PACKAGE_COPY_OK)
		return git_map_copy_error(copy_error);

	error =
		git_validate_max_temp_child(fs_ops, vendor, vendor_length, hash_hex);
	if (error != FUN_PACKAGE_GIT_OK)
		return error;

	size_t source_arg_length = info.is_file_scheme ? info.payload_length :
													 spec->source_length;
	const char *source_origin = info.is_file_scheme ? info.payload :
													  spec->source;
	if (source_arg_length >= FUN_PACKAGE_PATH_MAX_BYTES)
		return FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG;
	char source_arg[FUN_PACKAGE_PATH_MAX_BYTES];
	(void)fun_memory_copy((void *)source_origin, source_arg, source_arg_length);
	source_arg[source_arg_length] = '\0';

	char ref_arg[FUN_PACKAGE_GIT_REF_MAX_BYTES + 1];
	ref_arg[0] = '\0';
	if (spec->has_ref == 1) {
		(void)fun_memory_copy((void *)spec->ref, ref_arg, spec->ref_length);
		ref_arg[spec->ref_length] = '\0';
	}

	FunPackageEntryKind vendor_kind = FUN_PACKAGE_ENTRY_MISSING;
	copy_error = fun_package_check_vendor_destination(
		fs_ops, vendor, vendor_length, destination, destination_length,
		&vendor_kind);
	if (copy_error != FUN_PACKAGE_COPY_OK)
		return git_map_copy_error(copy_error);

	char resolved_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1];
	char selector[GIT_REF_PATTERN_MAX];
	resolved_commit[0] = '\0';
	selector[0] = '\0';
	error = git_resolve_commit(git_ops, spec, source_arg, ref_arg,
							   resolved_commit, selector, sizeof(selector));
	if (error != FUN_PACKAGE_GIT_OK)
		return error;

	int vendor_created = 0;
	copy_error = fun_package_ensure_vendor(fs_ops, vendor, vendor_length,
										   vendor_kind, &vendor_created);
	if (copy_error != FUN_PACKAGE_COPY_OK)
		return git_map_copy_error(copy_error);

	char staging[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t staging_length = 0;
	copy_error = fun_package_create_staging(fs_ops, vendor, vendor_length,
											hash_hex, staging, &staging_length);
	if (copy_error != FUN_PACKAGE_COPY_OK) {
		FunPackageGitError mapped = git_map_copy_error(copy_error);
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  NULL, 0, mapped);
	}

	char work[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t work_length = 0;
	copy_error = fun_package_compose_child(work, &work_length, staging,
										   staging_length, ".fun-git", 8);
	if (copy_error != FUN_PACKAGE_COPY_OK)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  git_map_copy_error(copy_error));

	char export_path[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t export_length = 0;
	copy_error = fun_package_compose_child(export_path, &export_length, work,
										   work_length, "export.tar", 10);
	if (copy_error != FUN_PACKAGE_COPY_OK)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  git_map_copy_error(copy_error));

	error = git_map_copy_error(
		fun_package_validate_path(fs_ops, work, work_length));
	if (error != FUN_PACKAGE_GIT_OK)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length, error);
	error = git_map_copy_error(
		fun_package_validate_path(fs_ops, export_path, export_length));
	if (error != FUN_PACKAGE_GIT_OK)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length, error);

	copy_error = fs_ops->create_directory(work, work_length);
	if (copy_error != FUN_PACKAGE_COPY_OK) {
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  git_map_copy_error(copy_error));
	}

	char git_dir_arg[GIT_OPTION_ARG_MAX];
	if (!git_join_three(git_dir_arg, sizeof(git_dir_arg), "--git-dir=", work,
						"/.git"))
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  FUN_PACKAGE_GIT_ERR_IO);
	char output_arg[GIT_OPTION_ARG_MAX];
	if (!git_join_two(output_arg, sizeof(output_arg), "--output=", export_path))
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  FUN_PACKAGE_GIT_ERR_IO);

	char stdout_data[GIT_CAPTURE_CAPACITY];
	size_t stdout_length = 0;
	int exit_code = 0;

	const char *init_args[] = { "git", "init", "--quiet", "--", work, NULL };
	error = git_run_phase(git_ops, init_args, FUN_PACKAGE_GIT_ERR_ARCHIVE,
						  stdout_data, sizeof(stdout_data), &stdout_length,
						  &exit_code);
	if (error != FUN_PACKAGE_GIT_OK)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length, error);

	const char *fetch_args[] = { "git",		git_dir_arg, "fetch", "--quiet",
								 "--depth", "1",		 "--",	  source_arg,
								 selector,	NULL };
	error = git_run_phase(git_ops, fetch_args, FUN_PACKAGE_GIT_ERR_FETCH,
						  stdout_data, sizeof(stdout_data), &stdout_length,
						  &exit_code);
	if (error != FUN_PACKAGE_GIT_OK)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length, error);

	const char *rev_args[] = { "git",	   git_dir_arg, "rev-parse",
							   "--verify", "--quiet",	"FETCH_HEAD^{commit}",
							   NULL };
	error = git_run_phase(git_ops, rev_args, FUN_PACKAGE_GIT_ERR_FETCH,
						  stdout_data, sizeof(stdout_data), &stdout_length,
						  &exit_code);
	if (error != FUN_PACKAGE_GIT_OK)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length, error);
	int rev_valid = stdout_length == 41 && stdout_data[40] == '\n';
	char rev_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1];
	rev_commit[0] = '\0';
	if (rev_valid) {
		for (size_t i = 0; i < 40; i++) {
			if (!git_is_hex_digit(stdout_data[i])) {
				rev_valid = 0;
				break;
			}
			rev_commit[i] = git_ascii_lower(stdout_data[i]);
		}
		rev_commit[40] = '\0';
	}
	if (!rev_valid || fun_string_compare(rev_commit, resolved_commit) != 0)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  FUN_PACKAGE_GIT_ERR_FETCH);

	const char *archive_args[] = { "git",	   git_dir_arg,
								   "-c",	   "core.autocrlf=false",
								   "archive",  "--format=tar",
								   output_arg, "FETCH_HEAD",
								   NULL };
	error = git_run_phase(git_ops, archive_args, FUN_PACKAGE_GIT_ERR_ARCHIVE,
						  stdout_data, sizeof(stdout_data), &stdout_length,
						  &exit_code);
	if (error != FUN_PACKAGE_GIT_OK)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length, error);

	unsigned char *tar_data = NULL;
	size_t tar_length = 0;
	error = git_read_archive(export_path, limits, &tar_data, &tar_length);
	if (error != FUN_PACKAGE_GIT_OK)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length, error);

	FunArchiveTarReader reader;
	ErrorResult tar_init = fun_archive_tar_init(&reader, tar_data, tar_length);
	if (fun_error_is_error(tar_init)) {
		git_free_memory(tar_data);
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  FUN_PACKAGE_GIT_ERR_ARCHIVE_INVALID);
	}
	FunArchiveReader archive_reader = fun_archive_tar_reader(&reader);
	FunArchiveExtractOptions options = {
		.target_directory = staging[0] != '\0' ? staging : NULL,
		.map_path = NULL,
		.map_context = NULL,
		.filter = git_archive_filter,
		.filter_context = NULL,
	};
	FunArchiveStats stats = { 0 };
	ErrorResult extracted =
		fun_archive_extract(&archive_reader, &options, &stats);
	git_free_memory(tar_data);
	if (fun_error_is_error(extracted)) {
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  FUN_PACKAGE_GIT_ERR_ARCHIVE_INVALID);
	}

	FunPackageCopyError work_removal = fs_ops->remove_tree(work, work_length);
	if (work_removal != FUN_PACKAGE_COPY_OK) {
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  FUN_PACKAGE_GIT_ERR_IO);
	}

	copy_error = fun_package_write_version_file(
		fs_ops, staging, staging_length, resolved_commit,
		(size_t)FUN_PACKAGE_GIT_COMMIT_MAX_BYTES);
	if (copy_error != FUN_PACKAGE_COPY_OK) {
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  FUN_PACKAGE_GIT_ERR_IO);
	}

	FunPackageEntryKind revalidation = FUN_PACKAGE_ENTRY_MISSING;
	copy_error = fun_package_entry_kind(fs_ops, destination, destination_length,
										&revalidation);
	if (copy_error != FUN_PACKAGE_COPY_OK)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  git_map_copy_error(copy_error));
	if (revalidation != FUN_PACKAGE_ENTRY_MISSING &&
		revalidation != FUN_PACKAGE_ENTRY_DIRECTORY)
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  staging, staging_length,
								  FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION);

	FunPackageCopyError swap_error = fun_package_swap_staged(
		fs_ops, vendor, vendor_length, name, staging, staging_length);
	if (swap_error != FUN_PACKAGE_COPY_OK) {
		FunPackageCopyError removal =
			fs_ops->remove_tree(staging, staging_length);
		if (swap_error != FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED &&
			removal != FUN_PACKAGE_COPY_OK)
			swap_error = FUN_PACKAGE_COPY_ERR_IO;
		FunPackageGitError mapped = git_map_copy_error(swap_error);
		return git_cleanup_staged(fs_ops, vendor_created, vendor, vendor_length,
								  NULL, 0, mapped);
	}

	if (fun_error_is_error(fun_string_copy(resolved_commit,
										   result->resolved_commit,
										   sizeof(result->resolved_commit))
							   .error))
		return FUN_PACKAGE_GIT_ERR_IO;
	return FUN_PACKAGE_GIT_OK;
}

FunPackageGitError fun_package_install_git(const FunDepSpec *spec,
										   const char *name,
										   FunPackageGitResult *result)
{
	return fun_package_install_git_at(spec, name, result, "vendor", 6,
									  fun_package_git_default_ops(),
									  fun_package_default_ops(), NULL);
}

/* ─── Error messages and diagnostics ─────────────────────────────── */

const char *fun_package_git_error_message(FunPackageGitError error)
{
	switch (error) {
	case FUN_PACKAGE_GIT_OK:
		return "Git dependency install succeeded";
	case FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT:
		return "Git dependency argument is null";
	case FUN_PACKAGE_GIT_ERR_INVALID_SPEC:
		return "Git dependency specification is malformed";
	case FUN_PACKAGE_GIT_ERR_UNSUPPORTED_TRANSPORT:
		return "Dependency transport is not git";
	case FUN_PACKAGE_GIT_ERR_INVALID_NAME:
		return "Git dependency name is invalid";
	case FUN_PACKAGE_GIT_ERR_INVALID_PATH:
		return "Git dependency path is invalid";
	case FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG:
		return "Git dependency path exceeds the size limit";
	case FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION:
		return "Git dependency destination is not a valid directory";
	case FUN_PACKAGE_GIT_ERR_BUFFER_TOO_SMALL:
		return "Git dependency output buffer is too small";
	case FUN_PACKAGE_GIT_ERR_GIT_NOT_FOUND:
		return "Git executable was not found";
	case FUN_PACKAGE_GIT_ERR_REFERENCE:
		return "Git dependency reference could not be resolved";
	case FUN_PACKAGE_GIT_ERR_FETCH:
		return "Git dependency fetch failed";
	case FUN_PACKAGE_GIT_ERR_ARCHIVE:
		return "Git dependency archive export failed";
	case FUN_PACKAGE_GIT_ERR_ARCHIVE_TOO_LARGE:
		return "Git dependency archive exceeds the size limit";
	case FUN_PACKAGE_GIT_ERR_ARCHIVE_INVALID:
		return "Git dependency archive is invalid";
	case FUN_PACKAGE_GIT_ERR_IO:
		return "Git dependency file operation failed";
	case FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY:
		return "Git dependency memory allocation failed";
	case FUN_PACKAGE_GIT_ERR_ROLLBACK_FAILED:
		return "Git dependency rollback failed after swapping destination";
	}
	return "Unknown git dependency error";
}

FunPackageGitError fun_package_git_format_error(FunPackageGitError error,
												const char *name, char *output,
												size_t output_size)
{
	if (name == NULL || output == NULL)
		return FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT;
	if (output_size == 0)
		return FUN_PACKAGE_GIT_ERR_BUFFER_TOO_SMALL;
	const char *message = fun_package_git_error_message(error);
	size_t message_length = git_text_length(message);
	size_t required = message_length + 2; /* ": " */
	for (size_t i = 0; name[i] != '\0'; i++) {
		unsigned char byte = (unsigned char)name[i];
		if (byte < 0x20 || byte == 0x7F)
			required += 4;
		else
			required += 1;
	}
	if (output_size < required + 1)
		return FUN_PACKAGE_GIT_ERR_BUFFER_TOO_SMALL;
	static const char hex_digits[] = "0123456789ABCDEF";
	(void)fun_string_copy(message, output, output_size);
	size_t position = message_length;
	output[position++] = ':';
	output[position++] = ' ';
	for (size_t i = 0; name[i] != '\0'; i++) {
		unsigned char byte = (unsigned char)name[i];
		if (byte < 0x20 || byte == 0x7F) {
			output[position++] = '\\';
			output[position++] = 'x';
			output[position++] = hex_digits[(byte >> 4) & 0x0F];
			output[position++] = hex_digits[byte & 0x0F];
		} else {
			output[position++] = (char)byte;
		}
	}
	output[position] = '\0';
	return FUN_PACKAGE_GIT_OK;
}
