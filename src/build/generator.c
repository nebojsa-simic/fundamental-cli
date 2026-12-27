#include "build/build.h"
#include "build/generator.h"
#include "fundamental/config/config.h"
#include "fundamental/file/file.h"
#include "fundamental/filesystem/filesystem.h"
#include "fundamental/tsv/tsv.h"
#include "fundamental/async/async.h"
#include "fundamental/console/console.h"
#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"
#include "fundamental/process/process.h"

#define MAX_DIR_LISTING 4096
#define MAX_PATH_STORAGE 16384

/* Static storage for path strings discovered during source scanning.
 * Pointers in SourceScanResult.sources[] point into this buffer. */
static char path_storage[MAX_PATH_STORAGE];
static size_t path_storage_pos = 0;

/* Static buffer for validation error messages returned to callers. */
static char validation_error_buffer[512];

static void normalize_scanned_path(char *path)
{
	char separator = fun_path_separator();
	if (separator == '/' || path == NULL)
		return;
	for (size_t i = 0; path[i] != '\0'; i++) {
		if (path[i] == separator)
			path[i] = '/';
	}
}

/* --------------------------------------------------------------------------
 * fun.ini reader — extracts 'name' field value
 * Returns BUILD_INI_NAME_OK on success, BUILD_INI_NAME_ABSENT if fun.ini is
 * absent/field missing/empty, or BUILD_INI_NAME_TOO_LONG if the name does not
 * fit the output buffer.
 * -------------------------------------------------------------------------- */
int build_ini_read_name(char *output, size_t output_size)
{
	Config cfg;
	if (fun_error_is_error(fun_async_await_result(
			fun_config_init(&cfg, (String) "fun", 0, NULL), -1)))
		return BUILD_INI_NAME_ABSENT;

	StringResult name = fun_config_get_string(&cfg, (String) "name");
	int status = BUILD_INI_NAME_ABSENT;
	if (fun_error_is_ok(name.error) && fun_string_length(name.value) > 0) {
		voidResult copy_result =
			fun_string_copy(name.value, output, output_size);
		status = fun_error_is_ok(copy_result.error) ? BUILD_INI_NAME_OK :
													  BUILD_INI_NAME_TOO_LONG;
	}

	fun_config_destroy(&cfg);
	return status;
}

/* --------------------------------------------------------------------------
 * Real recursive directory scanner - filters by platform
 * Uses fun_filesystem_list_directory for actual OS traversal.
 * Discovered .c paths are stored in path_storage[]; sources[] holds pointers.
 * Only includes files from arch/ that contain the platform string in path.
 * -------------------------------------------------------------------------- */
static int file_has_foreign_os_suffix(const char *name, String platform_str)
{
	static const char *suffixes[] = { "_windows", "_linux", "_darwin" };
	for (size_t i = 0; i < 3; i++) {
		StringPosition pos =
			fun_string_index_of((String)name, (String)suffixes[i], 0);
		if (pos < 0)
			continue;
		/* platform_str is "<os>-<arch>"; match if it starts with the OS name */
		StringPosition m =
			fun_string_index_of(platform_str, (String)(suffixes[i] + 1), 0);
		if (m != 0)
			return 1;
	}
	return 0;
}

/* ISA-specific compiler and link flags for the math kernel tiers. */
static const char *ISA_FLAG_AVX2 = "-mavx2 -mfma";
static const char *ISA_FLAG_AVX512 =
	"-mavx512f -mavx512bw -mavx512dq -mavx512vl -mfma";

BuildCpuTarget build_cpu_target_parse(String value)
{
	if (fun_string_compare(value, (String) "scalar") == 0)
		return BUILD_CPU_SCALAR;
	if (fun_string_compare(value, (String) "avx2") == 0)
		return BUILD_CPU_AVX2;
	if (fun_string_compare(value, (String) "avx512") == 0)
		return BUILD_CPU_AVX512;
	return BUILD_CPU_INVALID;
}

static String cpu_link_flags(BuildCpuTarget cpu)
{
	if (cpu == BUILD_CPU_AVX2)
		return (String)ISA_FLAG_AVX2;
	if (cpu == BUILD_CPU_AVX512)
		return (String)ISA_FLAG_AVX512;
	return (String) "";
}

/* Classification of a file inside an ISA-variant directory. */
typedef enum { ISA_SKIP, ISA_REGULAR, ISA_FLAGGED } IsaClass;

static IsaClass isa_classify(const char *isa_dir, const char *file,
							 BuildCpuTarget cpu, const char **flags)
{
	*flags = NULL;
	if (fun_string_compare((String)isa_dir, (String) "scalar") == 0) {
		if (cpu == BUILD_CPU_SCALAR)
			return ISA_REGULAR;
		return ISA_SKIP;
	}
	if (fun_string_compare((String)isa_dir, (String) "avx2") == 0) {
		if (cpu == BUILD_CPU_AVX2) {
			*flags = ISA_FLAG_AVX2;
			return ISA_FLAGGED;
		}
		if (cpu == BUILD_CPU_AVX512 &&
			fun_string_compare((String)file, (String) "vector_mxfp4.c") != 0) {
			*flags = ISA_FLAG_AVX2;
			return ISA_FLAGGED;
		}
		return ISA_SKIP;
	}
	if (fun_string_compare((String)isa_dir, (String) "avx512") == 0) {
		if (cpu == BUILD_CPU_AVX512) {
			*flags = ISA_FLAG_AVX512;
			return ISA_FLAGGED;
		}
		return ISA_SKIP;
	}
	return ISA_SKIP;
}

/* Build a readable object name like "build/math_avx2_vector.o". */
static void isa_obj_name(const char *isa_dir, const char *file, char *out,
						 size_t out_size)
{
	const char *prefix = "build/math_";
	size_t pos = 0;
	while (prefix[pos] && pos + 1 < out_size) {
		out[pos] = prefix[pos];
		pos++;
	}
	size_t i = 0;
	while (isa_dir[i] && pos + 1 < out_size) {
		out[pos++] = isa_dir[i++];
	}
	if (pos + 1 < out_size)
		out[pos++] = '_';
	StringLength flen = fun_string_length((String)file);
	size_t base = (flen > 2) ? (size_t)(flen - 2) : (size_t)flen;
	for (i = 0; i < base && pos + 1 < out_size; i++)
		out[pos++] = file[i];
	const char *suffix = ".o";
	i = 0;
	while (suffix[i] && pos + 1 < out_size) {
		out[pos++] = suffix[i++];
	}
	out[pos] = '\0';
}

/* Copy a string into path_storage; returns its stored pointer or "" on
 * overflow. */
static String scan_store(const char *s)
{
	StringLength len = fun_string_length((String)s);
	if (path_storage_pos + len + 1 > MAX_PATH_STORAGE)
		return (String) "";
	fun_string_copy((String)s, path_storage + path_storage_pos,
					MAX_PATH_STORAGE - path_storage_pos);
	String out = (String)(path_storage + path_storage_pos);
	path_storage_pos += len + 1;
	return out;
}

static void scan_add_isa_file(SourceScanResult *result, const char *isa_dir,
							  const char *file, const char *path,
							  BuildCpuTarget cpu)
{
	const char *flags = NULL;
	IsaClass cls = isa_classify(isa_dir, file, cpu, &flags);
	if (cls == ISA_SKIP)
		return;

	if (cls == ISA_REGULAR) {
		if (result->count >= MAX_SOURCE_FILES)
			return;
		String stored = scan_store(path);
		if (fun_string_length(stored) == 0)
			return;
		result->sources[result->count] = stored;
		result->count++;
		return;
	}

	if (result->isa_count >= MAX_ISA_SOURCES)
		return;

	char obj_buf[256];
	isa_obj_name(isa_dir, file, obj_buf, sizeof(obj_buf));

	String stored_path = scan_store(path);
	String stored_obj = scan_store(obj_buf);
	if (fun_string_length(stored_path) == 0 ||
		fun_string_length(stored_obj) == 0)
		return;

	result->isa_sources[result->isa_count].path = stored_path;
	result->isa_sources[result->isa_count].flags = (String)flags;
	result->isa_sources[result->isa_count].obj = stored_obj;
	result->isa_count++;
}

static void scan_directory_recursive(Path dir_path, SourceScanResult *result,
									 int depth, String platform_str,
									 int filter_platform, String isa_dir,
									 BuildCpuTarget cpu)
{
	if (depth > 8)
		return;
	if (result->count >= MAX_SOURCE_FILES)
		return;

	MemoryResult listing_mem = fun_memory_allocate(MAX_DIR_LISTING);
	if (fun_error_is_error(listing_mem.error))
		return;

	fun_memory_fill(listing_mem.value, MAX_DIR_LISTING, 0);

	ErrorResult list_err =
		fun_filesystem_list_directory(dir_path, listing_mem.value);
	if (fun_error_is_error(list_err)) {
		fun_memory_free(&listing_mem.value);
		return;
	}

	char *listing = (char *)listing_mem.value;

	FunTsvState tsv;
	fun_tsv_init(&tsv, listing);
	FunTsvRow row;

	while (fun_tsv_next(&tsv, &row).value && result->count < MAX_SOURCE_FILES) {
		if (row.count < 2)
			continue;

		const char *type = row.fields[0]; /* "D" or "F" */
		const char *entry = row.fields[1];

		/* Skip hidden entries (starting with '.') */
		if (entry[0] == '.')
			continue;

		StringLength entry_len = fun_string_length((String)entry);

		if (entry_len == 0)
			continue;

		/* Build path to child */
		const char *entry_comps[2] = { entry, NULL };
		Path entry_path = { entry_comps, 1, false, 2 };
		const char *child_comps[FUN_PATH_MAX_COMPONENTS + 1];
		Path child_path = { child_comps, 0, false,
							FUN_PATH_MAX_COMPONENTS + 1 };
		ErrorResult join_err = fun_path_join(dir_path, entry_path, &child_path);
		if (fun_error_is_error(join_err))
			continue;

		if (type[0] == 'F') {
			/* .c file? */
			if (entry_len > 2 && entry[entry_len - 2] == '.' &&
				entry[entry_len - 1] == 'c') {
				char full_str[512];
				ErrorResult ts_err =
					fun_path_to_string(child_path, full_str, sizeof(full_str));
				if (fun_error_is_ok(ts_err)) {
					normalize_scanned_path(full_str);
					if (isa_dir) {
						scan_add_isa_file(result, isa_dir, entry, full_str,
										  cpu);
					} else {
						StringLength full_len =
							fun_string_length((String)full_str);
						if (path_storage_pos + full_len + 1 <=
							MAX_PATH_STORAGE) {
							int include = 1;
							if (filter_platform) {
								StringPosition pos = fun_string_index_of(
									(String)full_str, platform_str, 0);
								if (pos < 0)
									include = 0;
							}
							if (include && file_has_foreign_os_suffix(
											   entry, platform_str)) {
								include = 0;
							}
							if (include) {
								fun_string_copy((String)full_str,
												path_storage + path_storage_pos,
												MAX_PATH_STORAGE -
													path_storage_pos);
								result->sources[result->count] =
									(String)(path_storage + path_storage_pos);
								result->count++;
								path_storage_pos += full_len + 1;
							}
						}
					}
				}
			}
		} else if (type[0] == 'D') {
			String child_isa_dir = NULL;
			if (filter_platform &&
				(fun_string_compare((String)entry, (String) "scalar") == 0 ||
				 fun_string_compare((String)entry, (String) "avx2") == 0 ||
				 fun_string_compare((String)entry, (String) "avx512") == 0)) {
				child_isa_dir = (String)entry;
			}
			/* Recurse into subdirectory */
			scan_directory_recursive(child_path, result, depth + 1,
									 platform_str, filter_platform,
									 child_isa_dir, cpu);
		}
	}

	fun_memory_free(&listing_mem.value);
}

/* --------------------------------------------------------------------------
 * Public: scan project (src/ + arch/) and vendor (vendor/fundamental/src/ +
 * arch/) for all .c source files. arch/ trees are platform-filtered.
 * -------------------------------------------------------------------------- */
SourceScanResult build_scan_sources(void)
{
	SourceScanResult result;
	result.count = 0;
	result.isa_count = 0;
	result.link_flags = (String) "";
	result.error_message = (String) "";

	/* Reset path storage for this scan */
	path_storage_pos = 0;

	BuildConfig config = build_config_load();
	BuildCpuTarget cpu = build_cpu_target_parse(config.cpu);
	if (cpu == BUILD_CPU_INVALID) {
		result.error_message =
			(String) "Invalid cpu config value (expected scalar, avx2, or avx512)";
		return result;
	}
	result.link_flags = cpu_link_flags(cpu);

	String platform_str = build_platform_to_string(build_platform_get());

	/* Project src/ directory (no platform filtering) */
	const char *src_comp[] = { "src" };
	Path src_path = { src_comp, 1, false, 1 };
	scan_directory_recursive(src_path, &result, 0, platform_str, 0, NULL, cpu);

	/* Project arch/ directory (filter by platform string) */
	const char *arch_comp[] = { "arch" };
	Path arch_path = { arch_comp, 1, false, 1 };
	scan_directory_recursive(arch_path, &result, 0, platform_str, 1, NULL, cpu);

	/* Vendor src/ directory (no platform filtering) */
	const char *vs_comp[] = { "vendor", "fundamental", "src" };
	Path vs_path = { vs_comp, 3, false, 3 };
	scan_directory_recursive(vs_path, &result, 0, platform_str, 0, NULL, cpu);

	/* Vendor arch/ directory (filter by platform string) */
	const char *va_comp[] = { "vendor", "fundamental", "arch" };
	Path va_path = { va_comp, 3, false, 3 };
	scan_directory_recursive(va_path, &result, 0, platform_str, 1, NULL, cpu);

	return result;
}

/* --------------------------------------------------------------------------
 * Validation of interpolated project names and scanned source/object paths
 * -------------------------------------------------------------------------- */
static int name_char_allowed(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		   (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
}

static int project_name_allowed(const char *name)
{
	if (name == NULL || name[0] == '\0')
		return 0;
	for (size_t i = 0; name[i] != '\0'; i++) {
		if (!name_char_allowed(name[i]))
			return 0;
	}
	return 1;
}

static int relative_path_allowed(const char *path)
{
	if (path == NULL || path[0] == '\0' || path[0] == '/')
		return 0;
	for (size_t i = 0; path[i] != '\0'; i++) {
		char c = path[i];
		if (!name_char_allowed(c) && c != '/')
			return 0;
	}
	return 1;
}

static void set_validation_error(const char *prefix, const char *value)
{
	static const char hex_digits[] = "0123456789ABCDEF";
	size_t limit = sizeof(validation_error_buffer) - 1;
	size_t pos = 0;
	while (pos < limit && prefix != NULL && prefix[pos] != '\0') {
		validation_error_buffer[pos] = prefix[pos];
		pos++;
	}
	if (value != NULL) {
		for (size_t i = 0; value[i] != '\0'; i++) {
			unsigned char byte = (unsigned char)value[i];
			if (byte >= 0x20 && byte <= 0x7E) {
				if (pos >= limit)
					break;
				validation_error_buffer[pos++] = (char)byte;
			} else {
				if (pos + 4 > limit)
					break;
				validation_error_buffer[pos++] = '\\';
				validation_error_buffer[pos++] = 'x';
				validation_error_buffer[pos++] = hex_digits[(byte >> 4) & 0x0F];
				validation_error_buffer[pos++] = hex_digits[byte & 0x0F];
			}
		}
	}
	validation_error_buffer[pos] = '\0';
}

int build_validate_generation(const char *name, SourceScanResult scan_result,
							  String *error_message)
{
	if (!project_name_allowed(name)) {
		set_validation_error(
			"Invalid project name (allowed: A-Z a-z 0-9 . _ -): ", name);
		if (error_message != NULL)
			*error_message = (String)validation_error_buffer;
		return 0;
	}

	for (size_t i = 0; i < scan_result.count; i++) {
		const char *path = scan_result.sources[i];
		if (!relative_path_allowed(path)) {
			set_validation_error("Invalid source path (allowed: "
								 "A-Z a-z 0-9 . _ - /): ",
								 path);
			if (error_message != NULL)
				*error_message = (String)validation_error_buffer;
			return 0;
		}
	}

	for (size_t i = 0; i < scan_result.isa_count; i++) {
		const char *path = scan_result.isa_sources[i].path;
		if (!relative_path_allowed(path)) {
			set_validation_error("Invalid ISA source path (allowed: "
								 "A-Z a-z 0-9 . _ - /): ",
								 path);
			if (error_message != NULL)
				*error_message = (String)validation_error_buffer;
			return 0;
		}
		const char *obj = scan_result.isa_sources[i].obj;
		if (!relative_path_allowed(obj)) {
			set_validation_error("Invalid ISA object path (allowed: "
								 "A-Z a-z 0-9 . _ - /): ",
								 obj);
			if (error_message != NULL)
				*error_message = (String)validation_error_buffer;
			return 0;
		}
	}

	if (error_message != NULL)
		*error_message = (String) "";
	return 1;
}

/* --------------------------------------------------------------------------
 * Build space-separated source file list for GCC command
 * -------------------------------------------------------------------------- */
int build_sources_string(SourceScanResult scan_result, char *buffer,
						 size_t buffer_size)
{
	if (buffer == NULL || buffer_size == 0)
		return 0;

	size_t needed = 1;
	for (size_t i = 0; i < scan_result.count; i++) {
		const char *source = scan_result.sources[i];
		if (source == NULL)
			return 0;
		size_t len = 0;
		while (source[len] != '\0')
			len++;
		if (len >= buffer_size)
			return 0;
		if (needed > buffer_size - len - 1)
			return 0;
		needed += len + 1;
	}

	size_t pos = 0;
	for (size_t i = 0; i < scan_result.count; i++) {
		const char *source = scan_result.sources[i];
		while (*source != '\0')
			buffer[pos++] = *source++;
		buffer[pos++] = ' ';
	}
	buffer[pos] = '\0';
	return 1;
}

/* --------------------------------------------------------------------------
 * Append a string to the buffer, reserving room for the NUL terminator.
 * -------------------------------------------------------------------------- */
int build_append(char **ptr, const char *s, char *buf_end)
{
	if (ptr == NULL || *ptr == NULL || s == NULL || buf_end == NULL)
		return 0;

	char *current = *ptr;
	if (current > buf_end)
		return 0;

	size_t remaining = (size_t)(buf_end - current);
	size_t len = 0;
	while (s[len] != '\0')
		len++;
	if (len >= remaining)
		return 0;

	for (size_t i = 0; i <= len; i++)
		current[i] = s[i];
	*ptr = current + len;
	return 1;
}

/* --------------------------------------------------------------------------
 * Delete a file if it exists, so the subsequent write truncates cleanly.
 * -------------------------------------------------------------------------- */
static void build_delete_file_if_exists(const char *path)
{
	Path _del_path = { (const char *[]){ path }, 1, false, 1 };
	boolResult exists = fun_file_exists(_del_path);
	if (fun_error_is_error(exists.error) || !exists.value)
		return;

	char out_buf[64], err_buf[64];
	ProcessResult proc = { .stdout_data = out_buf,
						   .stdout_capacity = sizeof(out_buf),
						   .stderr_data = err_buf,
						   .stderr_capacity = sizeof(err_buf) };
	AsyncResult r;
	Platform platform = build_platform_get();
	if (platform.os == PLATFORM_OS_WINDOWS) {
		const char *args[] = { "cmd.exe", "/c", "del", "/f", "/q", path, NULL };
		r = fun_process_spawn("cmd.exe", args, NULL, &proc);
	} else {
		const char *args[] = { "rm", "-f", path, NULL };
		r = fun_process_spawn("rm", args, NULL, &proc);
	}
	fun_async_await(&r, -1);
	fun_process_free(&proc);
}

/* --------------------------------------------------------------------------
 * Write script buffer to file
 * -------------------------------------------------------------------------- */
BuildGenerationResult build_write_script(const char *script_path,
										 const char *content)
{
	BuildGenerationResult result;
	result.script_path = (String)script_path;

	build_delete_file_if_exists(script_path);

	StringLength total_len = fun_string_length((String)content);
	MemoryResult mem_result = fun_memory_allocate(total_len + 1);
	if (fun_error_is_error(mem_result.error)) {
		result.status = BUILD_GENERATED_ERROR;
		result.error_message = (String) "Failed to allocate memory";
		return result;
	}
	fun_string_copy((String)content, (char *)mem_result.value, total_len + 1);

	AsyncResult write_result =
		fun_write_memory_to_file((Write){ .file_path = (String)script_path,
										  .input = mem_result.value,
										  .bytes_to_write = total_len });
	fun_async_await(&write_result, -1);

	voidResult free_result = fun_memory_free(&mem_result.value);
	(void)free_result;

	if (write_result.status == ASYNC_COMPLETED) {
		result.status = BUILD_GENERATED_SUCCESS;
		result.error_message = (String) "";
	} else {
		result.status = BUILD_GENERATED_ERROR;
		result.error_message = (String) "Failed to write file";
	}

	return result;
}

/* --------------------------------------------------------------------------
 * Generate build script for current platform
 * -------------------------------------------------------------------------- */
BuildGenerationResult build_generate_current(void)
{
	SourceScanResult scan_result = build_scan_sources();

	if (fun_string_length(scan_result.error_message) > 0) {
		BuildGenerationResult error_result;
		fun_memory_fill(&error_result, sizeof(error_result), 0);
		error_result.status = BUILD_GENERATED_ERROR;
		error_result.error_message = scan_result.error_message;
		return error_result;
	}

	if (scan_result.count == 0) {
		BuildGenerationResult error_result;
		fun_memory_fill(&error_result, sizeof(error_result), 0);
		error_result.status = BUILD_GENERATED_ERROR;
		error_result.error_message = (String) "No source files found";
		return error_result;
	}

	return build_generate_for_platform(scan_result);
}
