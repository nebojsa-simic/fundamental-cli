#include "package/dependency.h"

#include "fundamental/array/array.h"
#include "fundamental/async/async.h"
#include "fundamental/console/console.h"
#include "fundamental/error/error.h"
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"
#include "package/git_internal.h"
#include "package/github_internal.h"

/* ---------------------------------------------------------------------
 * Output helpers
 * --------------------------------------------------------------------- */

static void dependency_console_stdout(const char *line, void *context)
{
	(void)context;
	fun_console_write_line(line);
}

static void dependency_console_stderr(const char *line, void *context)
{
	(void)context;
	fun_console_error_line(line);
}

static void dependency_out(const FunDependencyOps *ops, const char *line)
{
	ops->write_stdout(line, ops->context);
}

static void dependency_err(const FunDependencyOps *ops, const char *line)
{
	ops->write_stderr(line, ops->context);
}

/*
 * Join string parts into `out`, rejecting overflow instead of truncating.
 * Returns 1 on success and 0 when the output buffer is too small.
 */
static int dependency_join_parts(char *out, size_t cap,
								 const char *const *parts, size_t count)
{
	out[0] = '\0';
	for (size_t i = 0; i < count; i++) {
		char joined[4096];
		voidResult result =
			fun_string_join(out, parts[i], joined, sizeof(joined));
		if (fun_error_is_error(result.error))
			return 0;
		result = fun_string_copy(joined, out, cap);
		if (fun_error_is_error(result.error))
			return 0;
	}
	return 1;
}

/* Emit a diagnostic formatted with the manifest formatter (never truncated). */
static int dependency_emit_diagnostic(const FunDependencyOps *ops,
									  const FunManifestDiagnostic *diagnostic)
{
	size_t required = 0;
	FunManifestError query =
		fun_manifest_format_diagnostic(diagnostic, NULL, 0, &required);
	if (query != FUN_MANIFEST_ERR_BUFFER_TOO_SMALL &&
		query != FUN_MANIFEST_OK) {
		dependency_err(ops, "Error: out of memory");
		return 1;
	}
	MemoryResult allocation = fun_memory_allocate(required + 1);
	if (fun_error_is_error(allocation.error)) {
		dependency_err(ops, "Error: out of memory");
		return 1;
	}
	Memory memory = allocation.value;
	char *buffer = (char *)memory;
	size_t length = 0;
	FunManifestError formatted = fun_manifest_format_diagnostic(
		diagnostic, buffer, required + 1, &length);
	if (formatted != FUN_MANIFEST_OK) {
		(void)fun_memory_free(&memory);
		dependency_err(ops, "Error: out of memory");
		return 1;
	}
	dependency_err(ops, buffer);
	(void)fun_memory_free(&memory);
	return 0;
}

/* Emit "Error: <name>: <reason>" on stderr. */
static int dependency_emit_name_error(const FunDependencyOps *ops,
									  const char *name, const char *reason)
{
	char line[FUN_MANIFEST_NAME_MAX_BYTES + 512];
	const char *parts[4] = { "Error: ", name, ": ", reason };
	if (!dependency_join_parts(line, sizeof(line), parts, 4)) {
		dependency_err(ops, "Error: out of memory");
		return 1;
	}
	dependency_err(ops, line);
	return 0;
}

/* Emit "Error: <reason>" on stderr. */
static int dependency_emit_plain_error(const FunDependencyOps *ops,
									   const char *reason)
{
	char line[512];
	const char *parts[2] = { "Error: ", reason };
	if (!dependency_join_parts(line, sizeof(line), parts, 2)) {
		dependency_err(ops, "Error: out of memory");
		return 1;
	}
	dependency_err(ops, line);
	return 0;
}

/* Emit "Error: <message>" with the manifest error message for a code. */
static void dependency_emit_manifest_error(const FunDependencyOps *ops,
										   FunManifestError error)
{
	(void)dependency_emit_plain_error(ops, fun_manifest_error_message(error));
}

static void dependency_emit_oom(const FunDependencyOps *ops)
{
	dependency_err(ops, "Error: out of memory");
}

static int dependency_emit_setting_error(const FunDependencyOps *ops,
										 const char *name)
{
	char line[FUN_MANIFEST_NAME_MAX_BYTES + 300];
	const char *parts[4] = {
		"Error: ",
		fun_manifest_error_message(FUN_MANIFEST_ERR_NAME_IS_SETTING),
		": ",
		name,
	};
	if (!dependency_join_parts(line, sizeof(line), parts, 4)) {
		dependency_emit_oom(ops);
		return 1;
	}
	dependency_err(ops, line);
	return 0;
}

/* ---------------------------------------------------------------------
 * Default installer adapter and ops table
 * --------------------------------------------------------------------- */

static void dependency_copy_text(char *out, size_t cap, const char *text)
{
	if (text == NULL)
		text = "";
	voidResult copied = fun_string_copy(text, out, cap);
	(void)copied;
}

static FunDependencyInstallOutcome
dependency_default_install(const FunDepSpec *spec, const char *name,
						   const char *vendor, size_t vendor_length,
						   const FunPackageOps *fs_ops, void *context)
{
	(void)context;
	FunDependencyInstallOutcome outcome = { 0 };
	outcome.status = FUN_DEPENDENCY_INSTALL_OK;
	if (spec == NULL) {
		outcome.status = FUN_DEPENDENCY_INSTALL_ERR_FILE;
		outcome.file_error = FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
		return outcome;
	}
	switch (spec->transport) {
	case FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE: {
		FunPackageGithubResult result;
		result.resolved_tag[0] = '\0';
		result.archive_sha256[0] = '\0';
		FunPackageGithubError error = fun_package_install_github_at(
			spec, name, &result, vendor, vendor_length,
			fun_package_github_default_ops(), fs_ops, NULL);
		if (error != FUN_PACKAGE_GITHUB_OK) {
			outcome.status = FUN_DEPENDENCY_INSTALL_ERR_GITHUB;
			outcome.github_error = error;
			return outcome;
		}
		dependency_copy_text(outcome.pin.resolved_tag,
							 sizeof(outcome.pin.resolved_tag),
							 result.resolved_tag);
		dependency_copy_text(outcome.pin.archive_sha256,
							 sizeof(outcome.pin.archive_sha256),
							 result.archive_sha256);
		return outcome;
	}
	case FUN_DEP_SPEC_TRANSPORT_GIT: {
		FunPackageGitResult result;
		result.resolved_commit[0] = '\0';
		FunPackageGitError error = fun_package_install_git_at(
			spec, name, &result, vendor, vendor_length,
			fun_package_git_default_ops(), fs_ops, NULL);
		if (error != FUN_PACKAGE_GIT_OK) {
			outcome.status = FUN_DEPENDENCY_INSTALL_ERR_GIT;
			outcome.git_error = error;
			return outcome;
		}
		dependency_copy_text(outcome.pin.resolved_commit,
							 sizeof(outcome.pin.resolved_commit),
							 result.resolved_commit);
		return outcome;
	}
	case FUN_DEP_SPEC_TRANSPORT_FILE: {
		FunPackageCopyError error = fun_package_install_file_at(
			spec, name, vendor, vendor_length, fs_ops);
		if (error != FUN_PACKAGE_COPY_OK) {
			outcome.status = FUN_DEPENDENCY_INSTALL_ERR_FILE;
			outcome.file_error = error;
		}
		return outcome;
	}
	}
	outcome.status = FUN_DEPENDENCY_INSTALL_ERR_FILE;
	outcome.file_error = FUN_PACKAGE_COPY_ERR_UNSUPPORTED_TRANSPORT;
	return outcome;
}

const FunDependencyOps *fun_dependency_default_ops(void)
{
	static const FunDependencyOps ops = {
		dependency_default_install,
		dependency_console_stdout,
		dependency_console_stderr,
		&fun_package_default_ops_table,
		"vendor",
		6,
		NULL,
	};
	return &ops;
}

static const FunDependencyOps *dependency_ops(const FunDependencyOps *ops)
{
	return ops != NULL ? ops : fun_dependency_default_ops();
}

static const FunPackageOps *dependency_fs_ops(const FunDependencyOps *ops)
{
	return ops->fs_ops != NULL ? ops->fs_ops : fun_package_default_ops();
}

static const char *
dependency_install_reason(const FunDependencyInstallOutcome *outcome)
{
	switch (outcome->status) {
	case FUN_DEPENDENCY_INSTALL_OK:
		return "";
	case FUN_DEPENDENCY_INSTALL_ERR_GITHUB:
		return fun_package_github_error_message(outcome->github_error);
	case FUN_DEPENDENCY_INSTALL_ERR_GIT:
		return fun_package_git_error_message(outcome->git_error);
	case FUN_DEPENDENCY_INSTALL_ERR_FILE:
		return fun_package_copy_error_message(outcome->file_error);
	}
	return "dependency installation failed";
}

/* ---------------------------------------------------------------------
 * Byte and spec helpers
 * --------------------------------------------------------------------- */

static int dependency_bytes_equal(const char *left, const char *right,
								  size_t length)
{
	if (length == 0)
		return 1;
	int32_tResult compared =
		fun_memory_compare((void *)left, (void *)right, length);
	return fun_error_is_ok(compared.error) && compared.value == 0;
}

static int dependency_is_hex(char c, int require_lowercase)
{
	if (c >= '0' && c <= '9')
		return 1;
	if (c >= 'a' && c <= 'f')
		return 1;
	if (!require_lowercase && c >= 'A' && c <= 'F')
		return 1;
	return 0;
}

static char dependency_lower_hex(char c)
{
	if (c >= 'A' && c <= 'F')
		return (char)(c - 'A' + 'a');
	return c;
}

static int dependency_render_canonical(const char *value, char *canonical,
									   size_t canonical_size,
									   size_t *canonical_length)
{
	FunDepSpec parsed;
	if (fun_dep_spec_parse((String)value, &parsed) != FUN_DEP_SPEC_OK)
		return 0;
	FunDepSpecError error = fun_dep_spec_render(
		&parsed, canonical, canonical_size, canonical_length);
	return error == FUN_DEP_SPEC_OK;
}

typedef enum {
	DEPENDENCY_PIN_OK = 0,
	DEPENDENCY_PIN_INVALID,
	DEPENDENCY_PIN_TOO_LONG
} DependencyPinStatus;

/*
 * Build the canonical pinned specification bytes:
 *   GitHub: source@<resolved_tag | lowercase 40-hex commit>#sha256=<digest>
 *   git:    source@<lowercase 40-hex resolved commit>
 *   file:   canonical input specification unchanged (digest kept if supplied)
 * Returns OK on success, INVALID when required pin data is missing/malformed,
 * or TOO_LONG when the rendered length exceeds the manifest value limit.
 */
static DependencyPinStatus dependency_build_pinned(const FunDepSpec *spec,
												   const FunDependencyPin *pin,
												   char *out, size_t out_size,
												   size_t *out_length)
{
	if (spec == NULL || pin == NULL || out == NULL || out_length == NULL)
		return DEPENDENCY_PIN_INVALID;
	FunDepSpec pinned = *spec;
	pinned.has_digest = 0;
	for (size_t i = 0; i < 64; i++)
		pinned.digest[i] = '\0';
	char ref_buffer[FUN_PACKAGE_GITHUB_TAG_MAX_BYTES + 1];

	if (spec->transport == FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE) {
		size_t ref_length = 0;
		size_t tag_length = (size_t)fun_string_length(pin->resolved_tag);
		if (tag_length > 0) {
			if (tag_length > (size_t)FUN_PACKAGE_GITHUB_TAG_MAX_BYTES)
				return DEPENDENCY_PIN_INVALID;
			for (size_t i = 0; i < tag_length; i++)
				ref_buffer[i] = pin->resolved_tag[i];
			ref_buffer[tag_length] = '\0';
			ref_length = tag_length;
		} else {
			if (spec->has_ref != 1 || spec->ref == NULL ||
				spec->ref_length != 40)
				return DEPENDENCY_PIN_INVALID;
			for (size_t i = 0; i < 40; i++) {
				if (!dependency_is_hex(spec->ref[i], 0))
					return DEPENDENCY_PIN_INVALID;
				ref_buffer[i] = dependency_lower_hex(spec->ref[i]);
			}
			ref_buffer[40] = '\0';
			ref_length = 40;
		}
		size_t digest_length = (size_t)fun_string_length(pin->archive_sha256);
		if (digest_length != 64)
			return DEPENDENCY_PIN_INVALID;
		for (size_t i = 0; i < 64; i++) {
			if (!dependency_is_hex(pin->archive_sha256[i], 1))
				return DEPENDENCY_PIN_INVALID;
			pinned.digest[i] = pin->archive_sha256[i];
		}
		pinned.has_ref = 1;
		pinned.ref = ref_buffer;
		pinned.ref_length = ref_length;
		pinned.has_digest = 1;
	} else if (spec->transport == FUN_DEP_SPEC_TRANSPORT_GIT) {
		size_t commit_length = (size_t)fun_string_length(pin->resolved_commit);
		if (commit_length != 40)
			return DEPENDENCY_PIN_INVALID;
		for (size_t i = 0; i < 40; i++) {
			if (!dependency_is_hex(pin->resolved_commit[i], 1))
				return DEPENDENCY_PIN_INVALID;
		}
		pinned.has_ref = 1;
		pinned.ref = pin->resolved_commit;
		pinned.ref_length = 40;
		pinned.has_digest = 0;
	} else if (spec->transport == FUN_DEP_SPEC_TRANSPORT_FILE) {
		pinned = *spec;
	} else {
		return DEPENDENCY_PIN_INVALID;
	}

	size_t required = 0;
	FunDepSpecError query = fun_dep_spec_render(&pinned, NULL, 0, &required);
	if (query != FUN_DEP_SPEC_ERR_BUFFER_TOO_SMALL && query != FUN_DEP_SPEC_OK)
		return DEPENDENCY_PIN_INVALID;
	if (required == 0)
		return DEPENDENCY_PIN_INVALID;
	if (required > (size_t)FUN_MANIFEST_VALUE_MAX || out_size < required + 1)
		return DEPENDENCY_PIN_TOO_LONG;
	FunDepSpecError rendered =
		fun_dep_spec_render(&pinned, out, out_size, out_length);
	if (rendered == FUN_DEP_SPEC_ERR_BUFFER_TOO_SMALL)
		return DEPENDENCY_PIN_TOO_LONG;
	return rendered == FUN_DEP_SPEC_OK ? DEPENDENCY_PIN_OK :
										 DEPENDENCY_PIN_INVALID;
}

static const char *dependency_pin_failure_reason(DependencyPinStatus status)
{
	if (status == DEPENDENCY_PIN_TOO_LONG)
		return "pinned specification exceeds the manifest value limit";
	return "invalid resolved pin";
}

/* ---------------------------------------------------------------------
 * Dynamic manifest dependency collection
 * --------------------------------------------------------------------- */

typedef struct {
	char name[FUN_MANIFEST_NAME_MAX_BYTES + 1];
	char value[FUN_MANIFEST_VALUE_MAX + 1];
} FunDependencyRecord;

DEFINE_ARRAY_TYPE(FunDependencyRecord)

typedef struct {
	FunDependencyRecordArray records;
	int out_of_memory;
} DependencyCollector;

static void dependency_collect_entry(const FunManifestEntry *entry,
									 void *context)
{
	DependencyCollector *collector = (DependencyCollector *)context;
	if (collector->out_of_memory)
		return;
	if (entry->kind != FUN_MANIFEST_ENTRY_DEPENDENCY)
		return;
	FunDependencyRecord record;
	size_t name_length = (size_t)fun_string_length(entry->key);
	size_t value_length = (size_t)fun_string_length(entry->value);
	if (name_length > (size_t)FUN_MANIFEST_NAME_MAX_BYTES ||
		value_length > (size_t)FUN_MANIFEST_VALUE_MAX) {
		collector->out_of_memory = 1;
		return;
	}
	if (name_length > 0)
		(void)fun_memory_copy((void *)entry->key, record.name, name_length);
	record.name[name_length] = '\0';
	if (value_length > 0)
		(void)fun_memory_copy((void *)entry->value, record.value, value_length);
	record.value[value_length] = '\0';
	ErrorResult pushed =
		fun_array_FunDependencyRecord_push(&collector->records, record);
	if (fun_error_is_error(pushed))
		collector->out_of_memory = 1;
}

static void dependency_collector_destroy(DependencyCollector *collector)
{
	(void)fun_array_FunDependencyRecord_destroy(&collector->records);
}

/*
 * Collect and validate the manifest dependency records. Returns 1 on success,
 * 0 after emitting the manifest diagnostic or an out-of-memory error.
 */
static int dependency_collect(const FunDependencyOps *ops, Config *config,
							  DependencyCollector *collector)
{
	collector->out_of_memory = 0;
	FunDependencyRecordArrayResult created =
		fun_array_FunDependencyRecord_create(8);
	if (fun_error_is_error(created.error)) {
		dependency_emit_oom(ops);
		return 0;
	}
	collector->records = created.value;
	FunManifestDiagnostic diagnostic;
	FunManifestError error = fun_manifest_read(config, dependency_collect_entry,
											   collector, &diagnostic);
	if (error != FUN_MANIFEST_OK) {
		dependency_collector_destroy(collector);
		(void)dependency_emit_diagnostic(ops, &diagnostic);
		return 0;
	}
	if (collector->out_of_memory) {
		dependency_collector_destroy(collector);
		dependency_emit_oom(ops);
		return 0;
	}
	return 1;
}

/* ---------------------------------------------------------------------
 * add
 * --------------------------------------------------------------------- */

int fun_dependency_add(Config *config, int argc, const char **argv,
					   const FunDependencyOps *ops)
{
	ops = dependency_ops(ops);
	if (argc != 2 || argv == NULL || argv[1] == NULL) {
		dependency_err(ops, "Error: usage: fun add <spec>");
		return 1;
	}
	const char *spec_text = argv[1];
	FunDepSpec spec;
	FunDepSpecError parse_error = fun_dep_spec_parse(spec_text, &spec);
	if (parse_error != FUN_DEP_SPEC_OK) {
		char line[512];
		const char *parts[3] = { "Error: invalid dependency specification: ",
								 fun_dep_spec_error_message(parse_error), "" };
		if (!dependency_join_parts(line, sizeof(line), parts, 3)) {
			dependency_emit_oom(ops);
			return 1;
		}
		dependency_err(ops, line);
		return 1;
	}

	char name[FUN_PACKAGE_NAME_MAX_BYTES + 1];
	size_t name_length = 0;
	FunDepSpecNameResult name_result =
		fun_dep_spec_default_name(&spec, name, sizeof(name), &name_length);
	if (name_result == FUN_DEP_SPEC_NAME_NONE) {
		dependency_err(ops, "Error: cannot derive a dependency name from this "
							"specification");
		return 1;
	}
	if (name_result == FUN_DEP_SPEC_NAME_BUFFER_TOO_SMALL) {
		dependency_err(ops, "Error: dependency name is too long");
		return 1;
	}
	if (name_result != FUN_DEP_SPEC_NAME_OK) {
		dependency_emit_oom(ops);
		return 1;
	}

	FunManifestDiagnostic diagnostic;
	FunManifestError precheck =
		fun_manifest_precheck_add(config, name, spec_text, &diagnostic);
	if (precheck != FUN_MANIFEST_OK) {
		(void)dependency_emit_diagnostic(ops, &diagnostic);
		return 1;
	}

	const FunPackageOps *fs_ops = dependency_fs_ops(ops);
	if (ops->install == NULL) {
		dependency_emit_oom(ops);
		return 1;
	}
	FunDependencyInstallOutcome outcome = ops->install(
		&spec, name, ops->vendor, ops->vendor_length, fs_ops, ops->context);
	if (outcome.status != FUN_DEPENDENCY_INSTALL_OK) {
		(void)dependency_emit_name_error(ops, name,
										 dependency_install_reason(&outcome));
		return 1;
	}

	char pinned[FUN_MANIFEST_VALUE_MAX + 1];
	size_t pinned_length = 0;
	DependencyPinStatus pin_status = dependency_build_pinned(
		&spec, &outcome.pin, pinned, sizeof(pinned), &pinned_length);
	if (pin_status != DEPENDENCY_PIN_OK) {
		(void)dependency_emit_name_error(
			ops, name, dependency_pin_failure_reason(pin_status));
		return 1;
	}
	FunPackageMarkerError marker_error = fun_package_marker_write(
		fs_ops, ops->vendor, ops->vendor_length, name, pinned, pinned_length);
	if (marker_error != FUN_PACKAGE_MARKER_OK) {
		(void)dependency_emit_name_error(
			ops, name, fun_package_marker_error_message(marker_error));
		return 1;
	}
	FunManifestError added =
		fun_manifest_add_dependency(config, name, pinned, &diagnostic);
	if (added != FUN_MANIFEST_OK) {
		(void)dependency_emit_diagnostic(ops, &diagnostic);
		return 1;
	}
	char line[FUN_MANIFEST_NAME_MAX_BYTES + FUN_MANIFEST_VALUE_MAX + 64];
	const char *parts[4] = { "Added ", name, " = ", pinned };
	if (!dependency_join_parts(line, sizeof(line), parts, 4)) {
		dependency_emit_oom(ops);
		return 1;
	}
	dependency_out(ops, line);
	return 0;
}

/* ---------------------------------------------------------------------
 * install
 * --------------------------------------------------------------------- */

int fun_dependency_install(Config *config, int argc, const char **argv,
						   const FunDependencyOps *ops)
{
	(void)argv;
	ops = dependency_ops(ops);
	if (argc != 1) {
		dependency_err(ops, "Error: usage: fun install");
		return 1;
	}
	DependencyCollector collector;
	if (!dependency_collect(ops, config, &collector))
		return 1;
	const FunPackageOps *fs_ops = dependency_fs_ops(ops);
	int failures = 0;
	size_t count = fun_array_FunDependencyRecord_size(&collector.records);
	for (size_t i = 0; i < count; i++) {
		FunDependencyRecord record =
			fun_array_FunDependencyRecord_get(&collector.records, i);
		FunDepSpec spec;
		if (fun_dep_spec_parse(record.value, &spec) != FUN_DEP_SPEC_OK) {
			(void)dependency_emit_name_error(ops, record.name,
											 "Dependency specification is "
											 "malformed");
			failures++;
			continue;
		}
		char canonical[FUN_MANIFEST_VALUE_MAX + 1];
		size_t canonical_length = 0;
		if (!dependency_render_canonical(record.value, canonical,
										 sizeof(canonical),
										 &canonical_length)) {
			(void)dependency_emit_name_error(ops, record.name,
											 "Dependency specification is "
											 "malformed");
			failures++;
			continue;
		}
		if (ops->install == NULL) {
			dependency_emit_oom(ops);
			(void)fun_array_FunDependencyRecord_destroy(&collector.records);
			return 1;
		}
		FunDependencyInstallOutcome outcome =
			ops->install(&spec, record.name, ops->vendor, ops->vendor_length,
						 fs_ops, ops->context);
		if (outcome.status != FUN_DEPENDENCY_INSTALL_OK) {
			(void)dependency_emit_name_error(
				ops, record.name, dependency_install_reason(&outcome));
			failures++;
			continue;
		}
		FunPackageMarkerError marker_error =
			fun_package_marker_write(fs_ops, ops->vendor, ops->vendor_length,
									 record.name, canonical, canonical_length);
		if (marker_error != FUN_PACKAGE_MARKER_OK) {
			(void)dependency_emit_name_error(
				ops, record.name,
				fun_package_marker_error_message(marker_error));
			failures++;
			continue;
		}
		char line[FUN_MANIFEST_NAME_MAX_BYTES + 64];
		const char *parts[2] = { "Installed ", record.name };
		if (!dependency_join_parts(line, sizeof(line), parts, 2)) {
			dependency_emit_oom(ops);
			(void)fun_array_FunDependencyRecord_destroy(&collector.records);
			return 1;
		}
		dependency_out(ops, line);
	}
	dependency_collector_destroy(&collector);
	return failures > 0 ? 1 : 0;
}

/* ---------------------------------------------------------------------
 * remove
 * --------------------------------------------------------------------- */

int fun_dependency_remove(Config *config, int argc, const char **argv,
						  const FunDependencyOps *ops)
{
	ops = dependency_ops(ops);
	if (argc != 2 || argv == NULL || argv[1] == NULL) {
		dependency_err(ops, "Error: usage: fun remove <name>");
		return 1;
	}
	const char *name = argv[1];
	FunManifestError name_error = fun_manifest_validate_name(name);
	if (name_error != FUN_MANIFEST_OK) {
		dependency_emit_manifest_error(ops, name_error);
		return 1;
	}
	DependencyCollector collector;
	if (!dependency_collect(ops, config, &collector))
		return 1;
	if (fun_manifest_is_setting(name)) {
		(void)dependency_emit_setting_error(ops, name);
		dependency_collector_destroy(&collector);
		return 1;
	}

	int line_present = 0;
	size_t count = fun_array_FunDependencyRecord_size(&collector.records);
	for (size_t i = 0; i < count; i++) {
		FunDependencyRecord record =
			fun_array_FunDependencyRecord_get(&collector.records, i);
		if (fun_string_compare(record.name, name) == 0) {
			line_present = 1;
			break;
		}
	}
	int line_removed = 0;
	if (line_present) {
		FunManifestDiagnostic diagnostic;
		FunManifestError error =
			fun_manifest_remove_dependency(config, name, &diagnostic);
		if (error != FUN_MANIFEST_OK) {
			(void)dependency_emit_diagnostic(ops, &diagnostic);
			dependency_collector_destroy(&collector);
			return 1;
		}
		line_removed = 1;
	} else {
		char warning[FUN_MANIFEST_NAME_MAX_BYTES + 128];
		const char *parts[4] = { "Warning: dependency '", name,
								 "' is not in the manifest", "" };
		if (!dependency_join_parts(warning, sizeof(warning), parts, 4)) {
			dependency_emit_oom(ops);
			dependency_collector_destroy(&collector);
			return 1;
		}
		dependency_err(ops, warning);
	}
	dependency_collector_destroy(&collector);

	const FunPackageOps *fs_ops = dependency_fs_ops(ops);
	char vendor_path[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t vendor_length = 0;
	size_t name_length = (size_t)fun_string_length(name);
	FunPackageCopyError compose =
		fun_package_compose_child(vendor_path, &vendor_length, ops->vendor,
								  ops->vendor_length, name, name_length);
	if (compose != FUN_PACKAGE_COPY_OK) {
		(void)dependency_emit_name_error(
			ops, name, fun_package_copy_error_message(compose));
		return 1;
	}
	FunPackageEntryKind kind = FUN_PACKAGE_ENTRY_MISSING;
	FunPackageCopyError probe =
		fun_package_entry_kind(fs_ops, vendor_path, vendor_length, &kind);
	int failures = 0;
	int dir_removed = 0;
	if (probe != FUN_PACKAGE_COPY_OK) {
		(void)dependency_emit_name_error(ops, name,
										 fun_package_copy_error_message(probe));
		failures = 1;
	} else if (kind == FUN_PACKAGE_ENTRY_MISSING) {
		char warning[FUN_MANIFEST_NAME_MAX_BYTES + 128];
		const char *parts[4] = { "Warning: vendor directory for '", name,
								 "' is absent", "" };
		if (!dependency_join_parts(warning, sizeof(warning), parts, 4)) {
			dependency_emit_oom(ops);
			return 1;
		}
		dependency_err(ops, warning);
	} else if (kind == FUN_PACKAGE_ENTRY_DIRECTORY) {
		FunPackageCopyError removal =
			fs_ops->remove_tree(vendor_path, vendor_length);
		if (removal != FUN_PACKAGE_COPY_OK) {
			(void)dependency_emit_name_error(
				ops, name, fun_package_copy_error_message(removal));
			failures = 1;
		} else {
			dir_removed = 1;
		}
	} else {
		char warning[FUN_MANIFEST_NAME_MAX_BYTES + 128];
		const char *parts[3] = { "Warning: vendor/", name,
								 " is not a directory and was not removed" };
		if (!dependency_join_parts(warning, sizeof(warning), parts, 3)) {
			dependency_emit_oom(ops);
			return 1;
		}
		dependency_err(ops, warning);
	}
	if (line_removed || dir_removed) {
		char line[FUN_MANIFEST_NAME_MAX_BYTES + 32];
		const char *parts[2] = { "Removed ", name };
		if (!dependency_join_parts(line, sizeof(line), parts, 2)) {
			dependency_emit_oom(ops);
			return 1;
		}
		dependency_out(ops, line);
	}
	return failures > 0 ? 1 : 0;
}

/* ---------------------------------------------------------------------
 * list
 * --------------------------------------------------------------------- */

static const char *dependency_kind_text(FunDepSpecTransport transport)
{
	switch (transport) {
	case FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE:
		return "github";
	case FUN_DEP_SPEC_TRANSPORT_GIT:
		return "git";
	case FUN_DEP_SPEC_TRANSPORT_FILE:
		return "file";
	}
	return "unknown";
}

static int dependency_build_identity(const FunDepSpec *spec, char *identity,
									 size_t identity_size)
{
	if (!spec->has_ref && !spec->has_digest) {
		voidResult copied = fun_string_copy("-", identity, identity_size);
		return fun_error_is_ok(copied.error);
	}
	identity[0] = '\0';
	if (spec->has_ref) {
		char ref[256];
		if (spec->ref == NULL || spec->ref_length > 255)
			return 0;
		if (spec->ref_length > 0)
			(void)fun_memory_copy((void *)spec->ref, ref, spec->ref_length);
		ref[spec->ref_length] = '\0';
		char part[300];
		const char *parts[2] = { "@", ref };
		if (!dependency_join_parts(part, sizeof(part), parts, 2))
			return 0;
		char joined[400];
		const char *join_parts[2] = { identity, part };
		if (!dependency_join_parts(joined, sizeof(joined), join_parts, 2))
			return 0;
		voidResult copied = fun_string_copy(joined, identity, identity_size);
		if (fun_error_is_error(copied.error))
			return 0;
	}
	if (spec->has_digest) {
		char digest[65];
		for (size_t i = 0; i < 64; i++)
			digest[i] = spec->digest[i];
		digest[64] = '\0';
		char part[128];
		const char *parts[2] = { "#sha256=", digest };
		if (!dependency_join_parts(part, sizeof(part), parts, 2))
			return 0;
		char joined[512];
		const char *join_parts[2] = { identity, part };
		if (!dependency_join_parts(joined, sizeof(joined), join_parts, 2))
			return 0;
		voidResult copied = fun_string_copy(joined, identity, identity_size);
		if (fun_error_is_error(copied.error))
			return 0;
	}
	return 1;
}

int fun_dependency_list(Config *config, int argc, const char **argv,
						const FunDependencyOps *ops)
{
	(void)argv;
	ops = dependency_ops(ops);
	if (argc != 1) {
		dependency_err(ops, "Error: usage: fun list");
		return 1;
	}
	DependencyCollector collector;
	if (!dependency_collect(ops, config, &collector))
		return 1;
	const FunPackageOps *fs_ops = dependency_fs_ops(ops);
	int failures = 0;
	size_t count = fun_array_FunDependencyRecord_size(&collector.records);
	for (size_t i = 0; i < count; i++) {
		FunDependencyRecord record =
			fun_array_FunDependencyRecord_get(&collector.records, i);
		FunDepSpec spec;
		if (fun_dep_spec_parse(record.value, &spec) != FUN_DEP_SPEC_OK) {
			(void)dependency_emit_name_error(
				ops, record.name, "Dependency specification is malformed");
			failures++;
			continue;
		}
		char canonical[FUN_MANIFEST_VALUE_MAX + 1];
		size_t canonical_length = 0;
		if (!dependency_render_canonical(record.value, canonical,
										 sizeof(canonical),
										 &canonical_length)) {
			(void)dependency_emit_name_error(
				ops, record.name, "Dependency specification is malformed");
			failures++;
			continue;
		}
		char identity[512];
		if (!dependency_build_identity(&spec, identity, sizeof(identity))) {
			dependency_emit_oom(ops);
			failures++;
			continue;
		}
		FunPackageInstallState state = FUN_PACKAGE_INSTALL_STATE_MISSING;
		FunPackageMarkerError marker_error = fun_package_marker_check(
			fs_ops, ops->vendor, ops->vendor_length, record.name, canonical,
			canonical_length, &state);
		if (marker_error != FUN_PACKAGE_MARKER_OK) {
			(void)dependency_emit_name_error(
				ops, record.name,
				fun_package_marker_error_message(marker_error));
			failures++;
			continue;
		}
		const char *state_text =
			state == FUN_PACKAGE_INSTALL_STATE_INSTALLED ? "installed" :
			state == FUN_PACKAGE_INSTALL_STATE_MISSING	 ? "missing" :
														   "mismatch";
		char row[FUN_MANIFEST_NAME_MAX_BYTES + 512];
		const char *parts[7] = {
			record.name, "\t",	   dependency_kind_text(spec.transport),
			"\t",		 identity, "\t",
			state_text
		};
		if (!dependency_join_parts(row, sizeof(row), parts, 7)) {
			dependency_emit_oom(ops);
			(void)fun_array_FunDependencyRecord_destroy(&collector.records);
			return 1;
		}
		dependency_out(ops, row);
		if (state == FUN_PACKAGE_INSTALL_STATE_MISSING) {
			char warning[2 * FUN_MANIFEST_NAME_MAX_BYTES + 128];
			const char *warn_parts[5] = {
				"Warning: dependency '", record.name,
				"' has no installed vendor directory (vendor/", record.name, ")"
			};
			if (!dependency_join_parts(warning, sizeof(warning), warn_parts,
									   5)) {
				dependency_emit_oom(ops);
				(void)fun_array_FunDependencyRecord_destroy(&collector.records);
				return 1;
			}
			dependency_err(ops, warning);
		} else if (state == FUN_PACKAGE_INSTALL_STATE_MISMATCH) {
			char warning[2 * FUN_MANIFEST_NAME_MAX_BYTES + 128];
			const char *warn_parts[3] = {
				"Warning: dependency '", record.name,
				"' installed copy does not match the manifest"
			};
			if (!dependency_join_parts(warning, sizeof(warning), warn_parts,
									   3)) {
				dependency_emit_oom(ops);
				(void)fun_array_FunDependencyRecord_destroy(&collector.records);
				return 1;
			}
			dependency_err(ops, warning);
		}
	}
	dependency_collector_destroy(&collector);
	return failures > 0 ? 1 : 0;
}

/* ---------------------------------------------------------------------
 * update
 * --------------------------------------------------------------------- */

static int dependency_update_no_args(Config *config,
									 const FunDependencyOps *ops)
{
	DependencyCollector collector;
	if (!dependency_collect(ops, config, &collector))
		return 1;
	const FunPackageOps *fs_ops = dependency_fs_ops(ops);
	int failures = 0;
	size_t count = fun_array_FunDependencyRecord_size(&collector.records);
	for (size_t i = 0; i < count; i++) {
		FunDependencyRecord record =
			fun_array_FunDependencyRecord_get(&collector.records, i);
		FunDepSpec entry_spec;
		if (fun_dep_spec_parse(record.value, &entry_spec) != FUN_DEP_SPEC_OK) {
			(void)dependency_emit_name_error(
				ops, record.name, "Dependency specification is malformed");
			failures++;
			continue;
		}
		if (entry_spec.transport == FUN_DEP_SPEC_TRANSPORT_GIT) {
			char line[FUN_MANIFEST_NAME_MAX_BYTES + 64];
			const char *parts[4] = { "Skipped ", record.name, " (git)", "" };
			if (!dependency_join_parts(line, sizeof(line), parts, 4)) {
				dependency_emit_oom(ops);
				(void)fun_array_FunDependencyRecord_destroy(&collector.records);
				return 1;
			}
			dependency_out(ops, line);
			continue;
		}
		if (entry_spec.transport == FUN_DEP_SPEC_TRANSPORT_FILE) {
			char line[FUN_MANIFEST_NAME_MAX_BYTES + 64];
			const char *parts[4] = { "Skipped ", record.name, " (file)", "" };
			if (!dependency_join_parts(line, sizeof(line), parts, 4)) {
				dependency_emit_oom(ops);
				(void)fun_array_FunDependencyRecord_destroy(&collector.records);
				return 1;
			}
			dependency_out(ops, line);
			continue;
		}
		if (ops->install == NULL) {
			dependency_emit_oom(ops);
			(void)fun_array_FunDependencyRecord_destroy(&collector.records);
			return 1;
		}
		FunDepSpec latest = entry_spec;
		latest.has_ref = 0;
		latest.ref = NULL;
		latest.ref_length = 0;
		latest.has_digest = 0;
		for (size_t d = 0; d < 64; d++)
			latest.digest[d] = '\0';
		FunDependencyInstallOutcome outcome =
			ops->install(&latest, record.name, ops->vendor, ops->vendor_length,
						 fs_ops, ops->context);
		if (outcome.status != FUN_DEPENDENCY_INSTALL_OK) {
			(void)dependency_emit_name_error(
				ops, record.name, dependency_install_reason(&outcome));
			failures++;
			continue;
		}
		char pinned[FUN_MANIFEST_VALUE_MAX + 1];
		size_t pinned_length = 0;
		DependencyPinStatus pin_status = dependency_build_pinned(
			&latest, &outcome.pin, pinned, sizeof(pinned), &pinned_length);
		if (pin_status != DEPENDENCY_PIN_OK) {
			(void)dependency_emit_name_error(
				ops, record.name, dependency_pin_failure_reason(pin_status));
			failures++;
			continue;
		}
		FunPackageMarkerError marker_error =
			fun_package_marker_write(fs_ops, ops->vendor, ops->vendor_length,
									 record.name, pinned, pinned_length);
		if (marker_error != FUN_PACKAGE_MARKER_OK) {
			(void)dependency_emit_name_error(
				ops, record.name,
				fun_package_marker_error_message(marker_error));
			failures++;
			continue;
		}
		char recorded_canonical[FUN_MANIFEST_VALUE_MAX + 1];
		size_t recorded_length = 0;
		if (!dependency_render_canonical(record.value, recorded_canonical,
										 sizeof(recorded_canonical),
										 &recorded_length)) {
			(void)dependency_emit_name_error(
				ops, record.name, "Dependency specification is malformed");
			failures++;
			continue;
		}
		if (pinned_length == recorded_length &&
			dependency_bytes_equal(pinned, recorded_canonical, pinned_length)) {
			char line[FUN_MANIFEST_NAME_MAX_BYTES + 64];
			const char *parts[2] = { "Up-to-date ", record.name };
			if (!dependency_join_parts(line, sizeof(line), parts, 2)) {
				dependency_emit_oom(ops);
				(void)fun_array_FunDependencyRecord_destroy(&collector.records);
				return 1;
			}
			dependency_out(ops, line);
			continue;
		}
		FunManifestDiagnostic diagnostic;
		FunManifestError update_error = fun_manifest_update_dependency(
			config, record.name, pinned, &diagnostic);
		if (update_error != FUN_MANIFEST_OK) {
			(void)dependency_emit_diagnostic(ops, &diagnostic);
			failures++;
			continue;
		}
		char line[FUN_MANIFEST_NAME_MAX_BYTES + FUN_MANIFEST_VALUE_MAX + 64];
		const char *parts[4] = { "Updated ", record.name, " = ", pinned };
		if (!dependency_join_parts(line, sizeof(line), parts, 4)) {
			dependency_emit_oom(ops);
			(void)fun_array_FunDependencyRecord_destroy(&collector.records);
			return 1;
		}
		dependency_out(ops, line);
	}
	dependency_collector_destroy(&collector);
	return failures > 0 ? 1 : 0;
}

static int dependency_update_named(Config *config, const char **argv,
								   const FunDependencyOps *ops)
{
	const char *name = argv[1];
	FunManifestError name_error = fun_manifest_validate_name(name);
	if (name_error != FUN_MANIFEST_OK) {
		dependency_emit_manifest_error(ops, name_error);
		return 1;
	}
	DependencyCollector collector;
	if (!dependency_collect(ops, config, &collector))
		return 1;
	if (fun_manifest_is_setting(name)) {
		(void)dependency_emit_setting_error(ops, name);
		dependency_collector_destroy(&collector);
		return 1;
	}
	FunDependencyRecord record;
	int found = 0;
	size_t count = fun_array_FunDependencyRecord_size(&collector.records);
	for (size_t i = 0; i < count; i++) {
		record = fun_array_FunDependencyRecord_get(&collector.records, i);
		if (fun_string_compare(record.name, name) == 0) {
			found = 1;
			break;
		}
	}
	dependency_collector_destroy(&collector);
	if (!found) {
		char line[FUN_MANIFEST_NAME_MAX_BYTES + 128];
		const char *parts[4] = { "Error: dependency '", name,
								 "' is not in the manifest", "" };
		if (!dependency_join_parts(line, sizeof(line), parts, 4)) {
			dependency_emit_oom(ops);
			return 1;
		}
		dependency_err(ops, line);
		return 1;
	}
	FunDepSpec recorded;
	if (fun_dep_spec_parse(record.value, &recorded) != FUN_DEP_SPEC_OK) {
		dependency_err(ops, "Error: invalid dependency specification: "
							"Dependency specification is malformed");
		return 1;
	}
	if (recorded.transport == FUN_DEP_SPEC_TRANSPORT_FILE) {
		char line[FUN_MANIFEST_NAME_MAX_BYTES + 128];
		const char *parts[4] = { "Error: cannot re-pin file dependency '", name,
								 "'", "" };
		if (!dependency_join_parts(line, sizeof(line), parts, 4)) {
			dependency_emit_oom(ops);
			return 1;
		}
		dependency_err(ops, line);
		return 1;
	}
	const char *reference = argv[2];
	if (reference == NULL)
		reference = "";
	if (fun_string_index_of(reference, "#", 0) >= 0) {
		char line[512];
		const char *parts[3] = {
			"Error: invalid dependency specification: ",
			fun_dep_spec_error_message(FUN_DEP_SPEC_ERR_INVALID_REFERENCE), ""
		};
		if (!dependency_join_parts(line, sizeof(line), parts, 3)) {
			dependency_emit_oom(ops);
			return 1;
		}
		dependency_err(ops, line);
		return 1;
	}
	size_t ref_length = (size_t)fun_string_length(reference);
	size_t source_length = recorded.source_length;
	if (source_length > (size_t)-1 - ref_length - 2) {
		dependency_emit_oom(ops);
		return 1;
	}
	size_t candidate_size = source_length + 1 + ref_length + 1;
	MemoryResult allocation = fun_memory_allocate(candidate_size);
	if (fun_error_is_error(allocation.error)) {
		dependency_emit_oom(ops);
		return 1;
	}
	Memory candidate_memory = allocation.value;
	char *candidate = (char *)candidate_memory;
	candidate[0] = '\0';
	if (source_length > 0)
		(void)fun_memory_copy((void *)recorded.source, candidate,
							  source_length);
	candidate[source_length] = '@';
	if (ref_length > 0)
		(void)fun_memory_copy((void *)reference, candidate + source_length + 1,
							  ref_length);
	candidate[source_length + 1 + ref_length] = '\0';

	FunDepSpec candidate_spec;
	FunDepSpecError parse_error =
		fun_dep_spec_parse(candidate, &candidate_spec);
	if (parse_error != FUN_DEP_SPEC_OK) {
		(void)fun_memory_free(&candidate_memory);
		char line[512];
		const char *parts[3] = { "Error: invalid dependency specification: ",
								 fun_dep_spec_error_message(parse_error), "" };
		if (!dependency_join_parts(line, sizeof(line), parts, 3)) {
			dependency_emit_oom(ops);
			return 1;
		}
		dependency_err(ops, line);
		return 1;
	}
	const FunPackageOps *fs_ops = dependency_fs_ops(ops);
	if (ops->install == NULL) {
		(void)fun_memory_free(&candidate_memory);
		dependency_emit_oom(ops);
		return 1;
	}
	FunDependencyInstallOutcome outcome =
		ops->install(&candidate_spec, name, ops->vendor, ops->vendor_length,
					 fs_ops, ops->context);
	if (outcome.status != FUN_DEPENDENCY_INSTALL_OK) {
		(void)dependency_emit_name_error(ops, name,
										 dependency_install_reason(&outcome));
		(void)fun_memory_free(&candidate_memory);
		return 1;
	}
	char pinned[FUN_MANIFEST_VALUE_MAX + 1];
	size_t pinned_length = 0;
	DependencyPinStatus pin_status = dependency_build_pinned(
		&candidate_spec, &outcome.pin, pinned, sizeof(pinned), &pinned_length);
	if (pin_status != DEPENDENCY_PIN_OK) {
		(void)dependency_emit_name_error(
			ops, name, dependency_pin_failure_reason(pin_status));
		(void)fun_memory_free(&candidate_memory);
		return 1;
	}
	FunPackageMarkerError marker_error = fun_package_marker_write(
		fs_ops, ops->vendor, ops->vendor_length, name, pinned, pinned_length);
	if (marker_error != FUN_PACKAGE_MARKER_OK) {
		(void)dependency_emit_name_error(
			ops, name, fun_package_marker_error_message(marker_error));
		(void)fun_memory_free(&candidate_memory);
		return 1;
	}
	FunManifestDiagnostic diagnostic;
	FunManifestError update_error =
		fun_manifest_update_dependency(config, name, pinned, &diagnostic);
	if (update_error != FUN_MANIFEST_OK) {
		(void)dependency_emit_diagnostic(ops, &diagnostic);
		(void)fun_memory_free(&candidate_memory);
		return 1;
	}
	char line[FUN_MANIFEST_NAME_MAX_BYTES + FUN_MANIFEST_VALUE_MAX + 64];
	const char *parts[4] = { "Updated ", name, " = ", pinned };
	if (!dependency_join_parts(line, sizeof(line), parts, 4)) {
		dependency_emit_oom(ops);
		(void)fun_memory_free(&candidate_memory);
		return 1;
	}
	dependency_out(ops, line);
	(void)fun_memory_free(&candidate_memory);
	return 0;
}

int fun_dependency_update(Config *config, int argc, const char **argv,
						  const FunDependencyOps *ops)
{
	ops = dependency_ops(ops);
	if (argc == 1)
		return dependency_update_no_args(config, ops);
	if (argc == 3 && argv != NULL && argv[1] != NULL && argv[2] != NULL)
		return dependency_update_named(config, argv, ops);
	dependency_err(ops, "Error: usage: fun update [<name> <reference>]");
	return 1;
}

/* ---------------------------------------------------------------------
 * init settings and dependency stage
 * --------------------------------------------------------------------- */

void fun_dependency_init_settings(const char *cpu,
								  FunManifestSettings *settings)
{
	if (settings == NULL)
		return;
	settings->name = "my-project";
	settings->version = "0.1.0";
	settings->description = "My fundamental CLI app";
	settings->entry = "src/main.c";
	settings->output = "app.exe";
	settings->standard = "-nostdlib";
	settings->flags = "-fno-builtin -fno-exceptions";
	settings->cpu = (cpu != NULL && cpu[0] != '\0') ? cpu : "avx512";
}

static int dependency_write_manifest(const char *path, const char *data,
									 size_t length)
{
	FileHandle handle = { 0 };
	AsyncResult open = fun_file_open(
		&handle, (String)path,
		(FunFileFlags)(FUN_FILE_WRITE | FUN_FILE_TRUNCATE), FILE_MODE_AUTO);
	fun_async_await(&open, -1);
	if (open.status != ASYNC_COMPLETED)
		return 0;
	if (length > 0) {
		AsyncResult write = fun_file_write_at(&handle, 0, data, length);
		fun_async_await(&write, -1);
		if (write.status != ASYNC_COMPLETED) {
			if (handle.is_open) {
				AsyncResult close = fun_file_close(&handle);
				fun_async_await(&close, -1);
			}
			return 0;
		}
	}
	AsyncResult close = fun_file_close(&handle);
	fun_async_await(&close, -1);
	return close.status == ASYNC_COMPLETED ? 1 : 0;
}

int fun_dependency_init_project(Config *config, const FunDependencyOps *ops,
								const FunManifestSettings *settings)
{
	ops = dependency_ops(ops);
	if (config == NULL || !config->ini_path_valid ||
		config->ini_path_buf[0] == '\0') {
		dependency_err(ops, "Error: cannot resolve fun.ini path");
		return 1;
	}
	const char *spec_text = "github://nebojsa-simic/fundamental@latest";
	FunDepSpec spec;
	FunDepSpecError parse_error = fun_dep_spec_parse(spec_text, &spec);
	if (parse_error != FUN_DEP_SPEC_OK) {
		(void)dependency_emit_name_error(
			ops, "fundamental", fun_dep_spec_error_message(parse_error));
		return 1;
	}
	const FunPackageOps *fs_ops = dependency_fs_ops(ops);
	if (ops->install == NULL) {
		dependency_emit_oom(ops);
		return 1;
	}
	FunDependencyInstallOutcome outcome =
		ops->install(&spec, "fundamental", ops->vendor, ops->vendor_length,
					 fs_ops, ops->context);
	if (outcome.status != FUN_DEPENDENCY_INSTALL_OK) {
		(void)dependency_emit_name_error(ops, "fundamental",
										 dependency_install_reason(&outcome));
		return 1;
	}
	char pinned[FUN_MANIFEST_VALUE_MAX + 1];
	size_t pinned_length = 0;
	DependencyPinStatus pin_status = dependency_build_pinned(
		&spec, &outcome.pin, pinned, sizeof(pinned), &pinned_length);
	if (pin_status != DEPENDENCY_PIN_OK) {
		(void)dependency_emit_name_error(
			ops, "fundamental", dependency_pin_failure_reason(pin_status));
		return 1;
	}
	FunPackageMarkerError marker_error =
		fun_package_marker_write(fs_ops, ops->vendor, ops->vendor_length,
								 "fundamental", pinned, pinned_length);
	if (marker_error != FUN_PACKAGE_MARKER_OK) {
		(void)dependency_emit_name_error(
			ops, "fundamental", fun_package_marker_error_message(marker_error));
		return 1;
	}
	FunManifestDependencySpec dependency;
	dependency.name = "fundamental";
	dependency.spec = pinned;
	FunManifestDiagnostic diagnostic;
	size_t required = 0;
	FunManifestError render_error = fun_manifest_render(
		settings, &dependency, 1, NULL, 0, &required, &diagnostic);
	Memory rendered_memory = NULL;
	char *rendered = NULL;
	if (render_error == FUN_MANIFEST_ERR_BUFFER_TOO_SMALL) {
		MemoryResult allocation = fun_memory_allocate(required + 1);
		if (fun_error_is_error(allocation.error)) {
			dependency_emit_oom(ops);
			return 1;
		}
		rendered_memory = allocation.value;
		rendered = (char *)rendered_memory;
		render_error = fun_manifest_render(settings, &dependency, 1, rendered,
										   required + 1, &required,
										   &diagnostic);
	}
	if (render_error != FUN_MANIFEST_OK) {
		if (rendered_memory != NULL)
			(void)fun_memory_free(&rendered_memory);
		dependency_emit_manifest_error(ops, render_error);
		return 1;
	}
	if (!dependency_write_manifest(config->ini_path_buf, rendered, required)) {
		(void)fun_memory_free(&rendered_memory);
		dependency_err(ops, "Error: failed to write fun.ini");
		return 1;
	}
	(void)fun_memory_free(&rendered_memory);
	char line[FUN_PACKAGE_GITHUB_TAG_MAX_BYTES + 128];
	const char *parts[2] = { "Installed fundamental ",
							 outcome.pin.resolved_tag };
	if (!dependency_join_parts(line, sizeof(line), parts, 2)) {
		dependency_emit_oom(ops);
		return 1;
	}
	dependency_out(ops, line);
	return 0;
}
