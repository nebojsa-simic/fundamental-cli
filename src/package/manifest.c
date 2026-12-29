#include "package/manifest.h"

#include "package/copy_internal.h"
#include "fundamental/error/error.h"
#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"

#ifdef FUN_INI_TEST_SEAMS
void fun_manifest_test_between_passes(void);
#endif

static const char *const g_manifest_setting_keys[FUN_MANIFEST_SETTING_COUNT] = {
	"name",	  "version",  "description", "entry",
	"output", "standard", "flags",		 "cpu",
};

static const char g_manifest_comment_line[] = "; dependencies\n";

/* ---------------------------------------------------------------------
 * Diagnostics
 * --------------------------------------------------------------------- */

static void manifest_diag_clear(FunManifestDiagnostic *diagnostic)
{
	if (diagnostic == NULL)
		return;
	*diagnostic = (FunManifestDiagnostic){ 0 };
}

static FunManifestError
manifest_diag_fail_plain(FunManifestDiagnostic *diagnostic,
						 FunManifestError error)
{
	if (diagnostic != NULL) {
		manifest_diag_clear(diagnostic);
		diagnostic->error = error;
	}
	return error;
}

static void manifest_diag_set_key(FunManifestDiagnostic *diagnostic,
								  const char *key, size_t length)
{
	if (diagnostic == NULL)
		return;
	diagnostic->has_key = 0;
	diagnostic->key_length = 0;
	diagnostic->key[0] = '\0';
	if (key == NULL)
		return;
	diagnostic->key_length = length;
	if (length <= (size_t)FUN_MANIFEST_KEY_MAX) {
		if (length > 0)
			(void)fun_memory_copy((void *)key, diagnostic->key, length);
		diagnostic->key[length] = '\0';
		diagnostic->has_key = 1;
	}
}

static void manifest_diag_set_value(FunManifestDiagnostic *diagnostic,
									const char *value, size_t length)
{
	if (diagnostic == NULL)
		return;
	diagnostic->has_value = 0;
	diagnostic->value_length = 0;
	diagnostic->value[0] = '\0';
	if (value == NULL)
		return;
	diagnostic->value_length = length;
	if (length <= (size_t)FUN_MANIFEST_VALUE_MAX) {
		if (length > 0)
			(void)fun_memory_copy((void *)value, diagnostic->value, length);
		diagnostic->value[length] = '\0';
		diagnostic->has_value = 1;
	}
}

static void manifest_diag_set_value_overlong(FunManifestDiagnostic *diagnostic,
											 size_t length)
{
	if (diagnostic == NULL)
		return;
	diagnostic->has_value = 0;
	diagnostic->value_length = length;
	diagnostic->value[0] = '\0';
}

static FunManifestError
manifest_diag_fail_name(FunManifestDiagnostic *diagnostic,
						FunManifestError error, size_t line, const char *name,
						size_t name_length)
{
	if (diagnostic != NULL) {
		manifest_diag_clear(diagnostic);
		diagnostic->error = error;
		diagnostic->line = line;
		diagnostic->spec_error = FUN_DEP_SPEC_OK;
		manifest_diag_set_key(diagnostic, name, name_length);
		manifest_diag_set_value(diagnostic, NULL, 0);
	}
	return error;
}

/* ---------------------------------------------------------------------
 * Settings and messages
 * --------------------------------------------------------------------- */

const char *fun_manifest_setting_key(size_t index)
{
	if (index >= (size_t)FUN_MANIFEST_SETTING_COUNT)
		return NULL;
	return g_manifest_setting_keys[index];
}

int fun_manifest_is_setting(String key)
{
	if (key == NULL)
		return 0;
	for (size_t i = 0; i < (size_t)FUN_MANIFEST_SETTING_COUNT; i++) {
		if (fun_string_compare(key, g_manifest_setting_keys[i]) == 0)
			return 1;
	}
	return 0;
}

const char *fun_manifest_error_message(FunManifestError error)
{
	switch (error) {
	case FUN_MANIFEST_OK:
		return "Manifest operation succeeded";
	case FUN_MANIFEST_ERR_NULL_ARGUMENT:
		return "Manifest argument is null";
	case FUN_MANIFEST_ERR_NOT_FOUND:
		return "Manifest file fun.ini was not found";
	case FUN_MANIFEST_ERR_DUPLICATE_KEY:
		return "Manifest contains a duplicate key";
	case FUN_MANIFEST_ERR_MALFORMED_LINE:
		return "Manifest contains a malformed line";
	case FUN_MANIFEST_ERR_EMPTY_KEY:
		return "Manifest contains a line with an empty key";
	case FUN_MANIFEST_ERR_KEY_TOO_LONG:
		return "Manifest key exceeds the configured limit";
	case FUN_MANIFEST_ERR_VALUE_TOO_LONG:
		return "Manifest value exceeds the configured limit";
	case FUN_MANIFEST_ERR_LINE_TOO_LONG:
		return "Manifest line exceeds the configured limit";
	case FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC:
		return "Manifest dependency value is not a valid dependency specification";
	case FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE:
		return "Manifest dependency value cannot be stored in fun.ini";
	case FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME:
		return "Manifest dependency name is invalid";
	case FUN_MANIFEST_ERR_NAME_IS_SETTING:
		return "Dependency name conflicts with a known project setting";
	case FUN_MANIFEST_ERR_DEPENDENCY_EXISTS:
		return "Dependency already exists in the manifest";
	case FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND:
		return "Dependency does not exist in the manifest";
	case FUN_MANIFEST_ERR_DUPLICATE_NAME:
		return "Manifest input contains a duplicate dependency name";
	case FUN_MANIFEST_ERR_INVALID_SETTING_VALUE:
		return "Manifest setting value cannot be stored in fun.ini";
	case FUN_MANIFEST_ERR_CONFIG_READ:
		return "Manifest read failed in the configuration library";
	case FUN_MANIFEST_ERR_CONFIG_WRITE:
		return "Manifest write failed in the configuration library";
	case FUN_MANIFEST_ERR_BUFFER_TOO_SMALL:
		return "Manifest output buffer is too small";
	}
	return "Unknown manifest error";
}

/* ---------------------------------------------------------------------
 * Shared name, setting-value, and dependency-spec validation
 * --------------------------------------------------------------------- */

static int manifest_is_blank_byte(char c)
{
	return c == ' ' || c == '\t';
}

/* Shared package name rules plus flat INI key representability. */
static int manifest_validate_name(const char *name, size_t *out_length)
{
	if (name == NULL)
		return 0;
	size_t length = 0;
	if (fun_package_validate_name(name, &length) != FUN_PACKAGE_COPY_OK)
		return 0;
	if (length == 0 || length > (size_t)FUN_MANIFEST_NAME_MAX_BYTES)
		return 0;
	if (name[0] == ';' || name[0] == '#')
		return 0;
	if (manifest_is_blank_byte(name[0]) ||
		manifest_is_blank_byte(name[length - 1]))
		return 0;
	for (size_t i = 0; i < length; i++) {
		char c = name[i];
		if (c == '=' || c == '\r' || c == '\n')
			return 0;
	}
	if (out_length != NULL)
		*out_length = length;
	return 1;
}

/* Config dialect value representability (empty values are representable). */
static int manifest_value_representable(const char *value, size_t length)
{
	if (length == 0)
		return 1;
	if (manifest_is_blank_byte(value[0]) ||
		manifest_is_blank_byte(value[length - 1]))
		return 0;
	for (size_t i = 0; i < length; i++) {
		if (value[i] == '\r' || value[i] == '\n')
			return 0;
	}
	return 1;
}

static FunManifestError
manifest_prepare_spec(const char *name, size_t name_length, const char *spec,
					  size_t spec_length, size_t line, char *canonical,
					  size_t canonical_size, size_t *canonical_length,
					  FunManifestDiagnostic *diagnostic)
{
	FunDepSpec parsed;
	FunDepSpecError parse_error = fun_dep_spec_parse(spec, &parsed);
	if (parse_error != FUN_DEP_SPEC_OK) {
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
			diagnostic->line = line;
			diagnostic->spec_error = parse_error;
			manifest_diag_set_key(diagnostic, name, name_length);
			manifest_diag_set_value(diagnostic, spec, spec_length);
		}
		return FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
	}

	size_t required = 0;
	FunDepSpecError query = fun_dep_spec_render(&parsed, NULL, 0, &required);
	if (query != FUN_DEP_SPEC_ERR_BUFFER_TOO_SMALL &&
		query != FUN_DEP_SPEC_OK) {
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
			diagnostic->line = line;
			diagnostic->spec_error = query;
			manifest_diag_set_key(diagnostic, name, name_length);
			manifest_diag_set_value(diagnostic, spec, spec_length);
		}
		return FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
	}

	if (required > (size_t)FUN_MANIFEST_VALUE_MAX) {
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_VALUE_TOO_LONG;
			diagnostic->line = line;
			diagnostic->spec_error = FUN_DEP_SPEC_OK;
			manifest_diag_set_key(diagnostic, name, name_length);
			manifest_diag_set_value_overlong(diagnostic, required);
		}
		return FUN_MANIFEST_ERR_VALUE_TOO_LONG;
	}

	if (canonical_size < required + 1) {
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_VALUE_TOO_LONG;
			diagnostic->line = line;
			diagnostic->spec_error = FUN_DEP_SPEC_OK;
			manifest_diag_set_key(diagnostic, name, name_length);
			manifest_diag_set_value_overlong(diagnostic, required);
		}
		return FUN_MANIFEST_ERR_VALUE_TOO_LONG;
	}

	size_t rendered = 0;
	FunDepSpecError render_error =
		fun_dep_spec_render(&parsed, canonical, canonical_size, &rendered);
	if (render_error != FUN_DEP_SPEC_OK) {
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
			diagnostic->line = line;
			diagnostic->spec_error = render_error;
			manifest_diag_set_key(diagnostic, name, name_length);
			manifest_diag_set_value(diagnostic, spec, spec_length);
		}
		return FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
	}

	if (!manifest_value_representable(canonical, rendered)) {
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE;
			diagnostic->line = line;
			diagnostic->spec_error = FUN_DEP_SPEC_OK;
			manifest_diag_set_key(diagnostic, name, name_length);
			manifest_diag_set_value(diagnostic, canonical, rendered);
		}
		return FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE;
	}

	if (canonical_length != NULL)
		*canonical_length = rendered;
	return FUN_MANIFEST_OK;
}

static FunManifestError
manifest_validate_setting_value(const char *key, const char *value, size_t line,
								FunManifestDiagnostic *diagnostic)
{
	size_t length = (size_t)fun_string_length(value);
	if (!manifest_value_representable(value, length)) {
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_INVALID_SETTING_VALUE;
			diagnostic->line = line;
			diagnostic->spec_error = FUN_DEP_SPEC_OK;
			manifest_diag_set_key(diagnostic, key,
								  (size_t)fun_string_length(key));
			manifest_diag_set_value(diagnostic, value, length);
		}
		return FUN_MANIFEST_ERR_INVALID_SETTING_VALUE;
	}
	if (length > (size_t)FUN_MANIFEST_VALUE_MAX) {
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_VALUE_TOO_LONG;
			diagnostic->line = line;
			diagnostic->spec_error = FUN_DEP_SPEC_OK;
			manifest_diag_set_key(diagnostic, key,
								  (size_t)fun_string_length(key));
			manifest_diag_set_value_overlong(diagnostic, length);
		}
		return FUN_MANIFEST_ERR_VALUE_TOO_LONG;
	}
	return FUN_MANIFEST_OK;
}

/* ---------------------------------------------------------------------
 * Structural validation and classification
 * --------------------------------------------------------------------- */

static FunManifestError manifest_map_issue_kind(FunConfigIniIssueKind kind)
{
	switch (kind) {
	case FUN_CONFIG_INI_ISSUE_DUPLICATE_KEY:
		return FUN_MANIFEST_ERR_DUPLICATE_KEY;
	case FUN_CONFIG_INI_ISSUE_MALFORMED_LINE:
		return FUN_MANIFEST_ERR_MALFORMED_LINE;
	case FUN_CONFIG_INI_ISSUE_EMPTY_KEY:
		return FUN_MANIFEST_ERR_EMPTY_KEY;
	case FUN_CONFIG_INI_ISSUE_KEY_TOO_LONG:
		return FUN_MANIFEST_ERR_KEY_TOO_LONG;
	case FUN_CONFIG_INI_ISSUE_VALUE_TOO_LONG:
		return FUN_MANIFEST_ERR_VALUE_TOO_LONG;
	case FUN_CONFIG_INI_ISSUE_LINE_TOO_LONG:
		return FUN_MANIFEST_ERR_LINE_TOO_LONG;
	}
	return FUN_MANIFEST_ERR_MALFORMED_LINE;
}

static FunManifestError
manifest_map_ignored_reason(FunConfigIniIgnoredReason reason)
{
	switch (reason) {
	case FUN_CONFIG_INI_IGNORED_MALFORMED:
		return FUN_MANIFEST_ERR_MALFORMED_LINE;
	case FUN_CONFIG_INI_IGNORED_EMPTY_KEY:
		return FUN_MANIFEST_ERR_EMPTY_KEY;
	case FUN_CONFIG_INI_IGNORED_KEY_TOO_LONG:
		return FUN_MANIFEST_ERR_KEY_TOO_LONG;
	case FUN_CONFIG_INI_IGNORED_VALUE_TOO_LONG:
		return FUN_MANIFEST_ERR_VALUE_TOO_LONG;
	case FUN_CONFIG_INI_IGNORED_LINE_TOO_LONG:
		return FUN_MANIFEST_ERR_LINE_TOO_LONG;
	case FUN_CONFIG_INI_IGNORED_BLANK:
	case FUN_CONFIG_INI_IGNORED_COMMENT:
	default:
		return FUN_MANIFEST_OK;
	}
}

typedef struct {
	FunManifestDiagnostic *diagnostic;
	int found;
	FunManifestError error;
} ManifestStructuralCtx;

static bool manifest_validate_issue(const FunConfigIniIssue *issue,
									void *context)
{
	ManifestStructuralCtx *ctx = (ManifestStructuralCtx *)context;
	FunManifestError mapped = manifest_map_issue_kind(issue->kind);
	ctx->found = 1;
	ctx->error = mapped;
	FunManifestDiagnostic *diagnostic = ctx->diagnostic;
	if (diagnostic != NULL) {
		diagnostic->error = mapped;
		diagnostic->line = issue->line;
		diagnostic->spec_error = FUN_DEP_SPEC_OK;
		if (issue->kind == FUN_CONFIG_INI_ISSUE_DUPLICATE_KEY &&
			issue->key != NULL) {
			manifest_diag_set_key(diagnostic, issue->key,
								  (size_t)fun_string_length(issue->key));
			manifest_diag_set_value(diagnostic, NULL, 0);
		} else {
			manifest_diag_set_key(diagnostic, NULL, 0);
			manifest_diag_set_value(diagnostic, NULL, 0);
		}
	}
	return false;
}

static FunManifestError
manifest_validate_structure(Config *config, FunManifestDiagnostic *diagnostic)
{
	ManifestStructuralCtx ctx;
	ctx.diagnostic = diagnostic;
	ctx.found = 0;
	ctx.error = FUN_MANIFEST_OK;
	size_tResult result =
		fun_config_validate_ini(config, manifest_validate_issue, &ctx);
	if (fun_error_is_error(result.error))
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_CONFIG_READ);
	if (ctx.found)
		return ctx.error;
	return FUN_MANIFEST_OK;
}

typedef struct {
	FunManifestDiagnostic *diagnostic;
	const char *requested_name;
	int requested_found;
	int found;
	FunManifestError error;
} ManifestClassifyCtx;

static bool manifest_classify_line(const FunConfigIniLine *line, void *context)
{
	ManifestClassifyCtx *ctx = (ManifestClassifyCtx *)context;
	FunManifestDiagnostic *diagnostic = ctx->diagnostic;
	if (line->kind == FUN_CONFIG_INI_RECORD_IGNORED) {
		FunManifestError mapped = manifest_map_ignored_reason(line->reason);
		if (mapped == FUN_MANIFEST_OK)
			return true;
		ctx->found = 1;
		ctx->error = mapped;
		if (diagnostic != NULL) {
			diagnostic->error = mapped;
			diagnostic->line = line->line;
			diagnostic->spec_error = FUN_DEP_SPEC_OK;
			manifest_diag_set_key(diagnostic, NULL, 0);
			manifest_diag_set_value(diagnostic, NULL, 0);
		}
		return false;
	}
	if (line->duplicate) {
		ctx->found = 1;
		ctx->error = FUN_MANIFEST_ERR_DUPLICATE_KEY;
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_DUPLICATE_KEY;
			diagnostic->line = line->line;
			diagnostic->spec_error = FUN_DEP_SPEC_OK;
			manifest_diag_set_key(diagnostic, line->key,
								  (size_t)fun_string_length(line->key));
			manifest_diag_set_value(diagnostic, NULL, 0);
		}
		return false;
	}
	if (fun_manifest_is_setting(line->key))
		return true;
	if (ctx->requested_name != NULL &&
		fun_string_compare(line->key, ctx->requested_name) == 0)
		ctx->requested_found = 1;

	size_t key_length = 0;
	if (!manifest_validate_name(line->key, &key_length)) {
		ctx->found = 1;
		ctx->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME;
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME;
			diagnostic->line = line->line;
			diagnostic->spec_error = FUN_DEP_SPEC_OK;
			manifest_diag_set_key(diagnostic, line->key,
								  (size_t)fun_string_length(line->key));
			manifest_diag_set_value(diagnostic, line->value,
									(size_t)fun_string_length(line->value));
		}
		return false;
	}

	FunDepSpec spec;
	FunDepSpecError spec_error = fun_dep_spec_parse(line->value, &spec);
	if (spec_error != FUN_DEP_SPEC_OK) {
		ctx->found = 1;
		ctx->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
			diagnostic->line = line->line;
			diagnostic->spec_error = spec_error;
			manifest_diag_set_key(diagnostic, line->key, key_length);
			manifest_diag_set_value(diagnostic, line->value,
									(size_t)fun_string_length(line->value));
		}
		return false;
	}
	return true;
}

static FunManifestError
manifest_validate_existing(Config *config, const char *requested_name,
						   int *requested_found,
						   FunManifestDiagnostic *diagnostic)
{
	if (requested_found != NULL)
		*requested_found = 0;
	FunManifestError error = manifest_validate_structure(config, diagnostic);
	if (error != FUN_MANIFEST_OK)
		return error;
#ifdef FUN_INI_TEST_SEAMS
	fun_manifest_test_between_passes();
#endif
	ManifestClassifyCtx ctx;
	ctx.diagnostic = diagnostic;
	ctx.requested_name = requested_name;
	ctx.requested_found = 0;
	ctx.found = 0;
	ctx.error = FUN_MANIFEST_OK;
	size_tResult result =
		fun_config_for_each_ini_line(config, manifest_classify_line, &ctx);
	if (fun_error_is_error(result.error))
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_CONFIG_READ);
	if (ctx.found)
		return ctx.error;
	if (requested_found != NULL)
		*requested_found = ctx.requested_found;
	return FUN_MANIFEST_OK;
}

/* ---------------------------------------------------------------------
 * Read enumeration
 * --------------------------------------------------------------------- */

typedef struct {
	FunManifestEntryFn each;
	void *context;
	FunManifestDiagnostic *diagnostic;
	int failed;
	FunManifestError error;
} ManifestEnumCtx;

static bool manifest_enumerate_line(const FunConfigIniLine *line, void *context)
{
	ManifestEnumCtx *ctx = (ManifestEnumCtx *)context;
	FunManifestDiagnostic *diagnostic = ctx->diagnostic;
	if (line->kind == FUN_CONFIG_INI_RECORD_IGNORED) {
		FunManifestError mapped = manifest_map_ignored_reason(line->reason);
		if (mapped == FUN_MANIFEST_OK)
			return true;
		ctx->failed = 1;
		ctx->error = mapped;
		if (diagnostic != NULL) {
			diagnostic->error = mapped;
			diagnostic->line = line->line;
			diagnostic->spec_error = FUN_DEP_SPEC_OK;
			manifest_diag_set_key(diagnostic, NULL, 0);
			manifest_diag_set_value(diagnostic, NULL, 0);
		}
		return false;
	}
	if (line->duplicate) {
		ctx->failed = 1;
		ctx->error = FUN_MANIFEST_ERR_DUPLICATE_KEY;
		if (diagnostic != NULL) {
			diagnostic->error = FUN_MANIFEST_ERR_DUPLICATE_KEY;
			diagnostic->line = line->line;
			diagnostic->spec_error = FUN_DEP_SPEC_OK;
			manifest_diag_set_key(diagnostic, line->key,
								  (size_t)fun_string_length(line->key));
			manifest_diag_set_value(diagnostic, NULL, 0);
		}
		return false;
	}

	FunManifestEntry entry;
	entry.kind = FUN_MANIFEST_ENTRY_SETTING;
	entry.line = line->line;
	entry.key = line->key;
	entry.value = line->value;
	entry.spec = (FunDepSpec){ 0 };

	if (!fun_manifest_is_setting(line->key)) {
		size_t key_length = 0;
		if (!manifest_validate_name(line->key, &key_length)) {
			ctx->failed = 1;
			ctx->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME;
			if (diagnostic != NULL) {
				diagnostic->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME;
				diagnostic->line = line->line;
				diagnostic->spec_error = FUN_DEP_SPEC_OK;
				manifest_diag_set_key(diagnostic, line->key,
									  (size_t)fun_string_length(line->key));
				manifest_diag_set_value(diagnostic, line->value,
										(size_t)fun_string_length(line->value));
			}
			return false;
		}
		FunDepSpec spec;
		FunDepSpecError spec_error = fun_dep_spec_parse(line->value, &spec);
		if (spec_error != FUN_DEP_SPEC_OK) {
			ctx->failed = 1;
			ctx->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
			if (diagnostic != NULL) {
				diagnostic->error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
				diagnostic->line = line->line;
				diagnostic->spec_error = spec_error;
				manifest_diag_set_key(diagnostic, line->key, key_length);
				manifest_diag_set_value(diagnostic, line->value,
										(size_t)fun_string_length(line->value));
			}
			return false;
		}
		entry.kind = FUN_MANIFEST_ENTRY_DEPENDENCY;
		entry.spec = spec;
	}
	ctx->each(&entry, ctx->context);
	return true;
}

FunManifestError fun_manifest_read(Config *config, FunManifestEntryFn each,
								   void *context,
								   FunManifestDiagnostic *diagnostic)
{
	manifest_diag_clear(diagnostic);
	if (config == NULL)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_NULL_ARGUMENT);
	FunManifestError error =
		manifest_validate_existing(config, NULL, NULL, diagnostic);
	if (error != FUN_MANIFEST_OK)
		return error;
	if (each == NULL)
		return FUN_MANIFEST_OK;

	ManifestEnumCtx ctx;
	ctx.each = each;
	ctx.context = context;
	ctx.diagnostic = diagnostic;
	ctx.failed = 0;
	ctx.error = FUN_MANIFEST_OK;
	size_tResult result =
		fun_config_for_each_ini_line(config, manifest_enumerate_line, &ctx);
	if (fun_error_is_error(result.error))
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_CONFIG_READ);
	if (ctx.failed)
		return ctx.error;
	return FUN_MANIFEST_OK;
}

FunManifestError fun_manifest_validate_name(String name)
{
	if (name == NULL)
		return FUN_MANIFEST_ERR_NULL_ARGUMENT;
	size_t length = 0;
	if (!manifest_validate_name(name, &length))
		return FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME;
	return FUN_MANIFEST_OK;
}

static FunManifestError
manifest_validate_add_request(Config *config, String name, String spec,
							  FunManifestDiagnostic *diagnostic,
							  char *canonical, size_t canonical_size)
{
	int exists = 0;
	FunManifestError error =
		manifest_validate_existing(config, name, &exists, diagnostic);
	if (error != FUN_MANIFEST_OK)
		return error;

	size_t name_length = (size_t)fun_string_length(name);
	size_t valid_length = 0;
	if (!manifest_validate_name(name, &valid_length))
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
									   0, name, name_length);
	if (fun_manifest_is_setting(name))
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_NAME_IS_SETTING, 0,
									   name, valid_length);

	if (exists)
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_DEPENDENCY_EXISTS, 0,
									   name, valid_length);

	size_t canonical_length = 0;
	size_t spec_length = (size_t)fun_string_length(spec);
	return manifest_prepare_spec(name, valid_length, spec, spec_length, 0,
								 canonical, canonical_size, &canonical_length,
								 diagnostic);
}

FunManifestError fun_manifest_precheck_add(Config *config, String name,
										   String spec,
										   FunManifestDiagnostic *diagnostic)
{
	manifest_diag_clear(diagnostic);
	if (config == NULL || name == NULL || spec == NULL)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_NULL_ARGUMENT);

	char canonical[FUN_MANIFEST_VALUE_MAX + 1];
	FunManifestError error = manifest_validate_add_request(
		config, name, spec, diagnostic, canonical, sizeof(canonical));
	if (error != FUN_MANIFEST_OK)
		return error;

	if (!config->ini_path_valid || config->ini_path_buf[0] == '\0')
		return manifest_diag_fail_plain(diagnostic, FUN_MANIFEST_ERR_NOT_FOUND);
	size_t path_length = (size_t)fun_string_length(config->ini_path_buf);
	FunPackageEntryKind kind = FUN_PACKAGE_ENTRY_MISSING;
	FunPackageCopyError probe = fun_package_entry_kind(
		fun_package_default_ops(), config->ini_path_buf, path_length, &kind);
	if (probe != FUN_PACKAGE_COPY_OK)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_CONFIG_WRITE);
	if (kind == FUN_PACKAGE_ENTRY_MISSING ||
		kind == FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE)
		return manifest_diag_fail_plain(diagnostic, FUN_MANIFEST_ERR_NOT_FOUND);
	if (kind == FUN_PACKAGE_ENTRY_REGULAR_FILE)
		return FUN_MANIFEST_OK;
	return manifest_diag_fail_plain(diagnostic, FUN_MANIFEST_ERR_CONFIG_WRITE);
}

/* ---------------------------------------------------------------------
 * One-line edits
 * --------------------------------------------------------------------- */

static FunManifestError
manifest_map_write_error(ErrorResult error, FunManifestDiagnostic *diagnostic)
{
	if (fun_error_is_ok(error))
		return FUN_MANIFEST_OK;
	if (error.code == ERROR_CODE_CONFIG_INI_NOT_FOUND)
		return manifest_diag_fail_plain(diagnostic, FUN_MANIFEST_ERR_NOT_FOUND);
	return manifest_diag_fail_plain(diagnostic, FUN_MANIFEST_ERR_CONFIG_WRITE);
}

FunManifestError fun_manifest_add_dependency(Config *config, String name,
											 String spec,
											 FunManifestDiagnostic *diagnostic)
{
	manifest_diag_clear(diagnostic);
	if (config == NULL || name == NULL || spec == NULL)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_NULL_ARGUMENT);

	char canonical[FUN_MANIFEST_VALUE_MAX + 1];
	FunManifestError error = manifest_validate_add_request(
		config, name, spec, diagnostic, canonical, sizeof(canonical));
	if (error != FUN_MANIFEST_OK)
		return error;

	boolResult result = fun_config_set_ini(config, name, canonical);
	if (fun_error_is_error(result.error))
		return manifest_map_write_error(result.error, diagnostic);
	return FUN_MANIFEST_OK;
}

FunManifestError
fun_manifest_update_dependency(Config *config, String name, String spec,
							   FunManifestDiagnostic *diagnostic)
{
	manifest_diag_clear(diagnostic);
	if (config == NULL || name == NULL || spec == NULL)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_NULL_ARGUMENT);

	int exists = 0;
	FunManifestError error =
		manifest_validate_existing(config, name, &exists, diagnostic);
	if (error != FUN_MANIFEST_OK)
		return error;

	size_t name_length = (size_t)fun_string_length(name);
	size_t valid_length = 0;
	if (!manifest_validate_name(name, &valid_length))
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
									   0, name, name_length);
	if (fun_manifest_is_setting(name))
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_NAME_IS_SETTING, 0,
									   name, valid_length);

	if (!exists)
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0,
									   name, valid_length);

	char canonical[FUN_MANIFEST_VALUE_MAX + 1];
	size_t canonical_length = 0;
	size_t spec_length = (size_t)fun_string_length(spec);
	error = manifest_prepare_spec(name, valid_length, spec, spec_length, 0,
								  canonical, sizeof(canonical),
								  &canonical_length, diagnostic);
	if (error != FUN_MANIFEST_OK)
		return error;

	boolResult result = fun_config_set_ini(config, name, canonical);
	if (fun_error_is_error(result.error))
		return manifest_map_write_error(result.error, diagnostic);
	if (!result.value)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_CONFIG_WRITE);
	return FUN_MANIFEST_OK;
}

FunManifestError
fun_manifest_remove_dependency(Config *config, String name,
							   FunManifestDiagnostic *diagnostic)
{
	manifest_diag_clear(diagnostic);
	if (config == NULL || name == NULL)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_NULL_ARGUMENT);

	int exists = 0;
	FunManifestError error =
		manifest_validate_existing(config, name, &exists, diagnostic);
	if (error != FUN_MANIFEST_OK)
		return error;

	size_t name_length = (size_t)fun_string_length(name);
	size_t valid_length = 0;
	if (!manifest_validate_name(name, &valid_length))
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
									   0, name, name_length);
	if (fun_manifest_is_setting(name))
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_NAME_IS_SETTING, 0,
									   name, valid_length);

	if (!exists)
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0,
									   name, valid_length);

	boolResult result = fun_config_remove_ini(config, name);
	if (fun_error_is_error(result.error))
		return manifest_map_write_error(result.error, diagnostic);
	if (!result.value)
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0,
									   name, valid_length);
	return FUN_MANIFEST_OK;
}

/* ---------------------------------------------------------------------
 * Pure initial-template renderer
 * --------------------------------------------------------------------- */

static FunManifestError
manifest_render_validate_setting(const char *key, const char *value,
								 size_t index,
								 FunManifestDiagnostic *diagnostic)
{
	return manifest_validate_setting_value(key, value, index + 1, diagnostic);
}

static FunManifestError manifest_render_validate_dependency(
	const FunManifestDependencySpec *dependencies, size_t index,
	char *canonical, size_t canonical_size, size_t *canonical_length,
	FunManifestDiagnostic *diagnostic)
{
	const FunManifestDependencySpec *dependency = &dependencies[index];
	size_t line = 11 + index;
	size_t name_length = (size_t)fun_string_length(dependency->name);
	size_t valid_length = 0;
	if (!manifest_validate_name(dependency->name, &valid_length))
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
									   line, dependency->name, name_length);
	if (fun_manifest_is_setting(dependency->name))
		return manifest_diag_fail_name(diagnostic,
									   FUN_MANIFEST_ERR_NAME_IS_SETTING, line,
									   dependency->name, valid_length);
	for (size_t j = 0; j < index; j++) {
		if (fun_string_compare(dependency->name, dependencies[j].name) == 0)
			return manifest_diag_fail_name(diagnostic,
										   FUN_MANIFEST_ERR_DUPLICATE_NAME,
										   line, dependency->name,
										   valid_length);
	}
	size_t spec_length = (size_t)fun_string_length(dependency->spec);
	return manifest_prepare_spec(dependency->name, valid_length,
								 dependency->spec, spec_length, line, canonical,
								 canonical_size, canonical_length, diagnostic);
}

typedef struct {
	char *output;
	int write;
	size_t position;
} ManifestEmitter;

static void manifest_emit_bytes(ManifestEmitter *emitter, const char *bytes,
								size_t length)
{
	if (length == 0)
		return;
	if (emitter->write)
		(void)fun_memory_copy((void *)bytes,
							  emitter->output + emitter->position, length);
	emitter->position += length;
}

static void manifest_emit_char(ManifestEmitter *emitter, char c)
{
	manifest_emit_bytes(emitter, &c, 1);
}

static void manifest_emit_literal(ManifestEmitter *emitter, String literal)
{
	manifest_emit_bytes(emitter, literal, (size_t)fun_string_length(literal));
}

static void manifest_emit_quoted_setting_value(ManifestEmitter *emitter,
											   String value, size_t length)
{
	int wrap = length >= 2 && value[0] == '"' && value[length - 1] == '"';
	if (wrap)
		manifest_emit_char(emitter, '"');
	manifest_emit_bytes(emitter, value, length);
	if (wrap)
		manifest_emit_char(emitter, '"');
}

static void manifest_render_emit(ManifestEmitter *emitter,
								 const FunManifestSettings *settings,
								 const FunManifestDependencySpec *dependencies,
								 size_t dependency_count)
{
	String values[FUN_MANIFEST_SETTING_COUNT];
	values[0] = settings->name;
	values[1] = settings->version;
	values[2] = settings->description;
	values[3] = settings->entry;
	values[4] = settings->output;
	values[5] = settings->standard;
	values[6] = settings->flags;
	values[7] = settings->cpu;

	for (size_t i = 0; i < (size_t)FUN_MANIFEST_SETTING_COUNT; i++) {
		String key = g_manifest_setting_keys[i];
		size_t length = (size_t)fun_string_length(values[i]);
		manifest_emit_literal(emitter, key);
		manifest_emit_literal(emitter, " = ");
		manifest_emit_quoted_setting_value(emitter, values[i], length);
		manifest_emit_char(emitter, '\n');
	}
	manifest_emit_char(emitter, '\n');
	manifest_emit_literal(emitter, g_manifest_comment_line);

	char canonical[FUN_MANIFEST_VALUE_MAX + 1];
	for (size_t i = 0; i < dependency_count; i++) {
		FunDepSpec parsed;
		(void)fun_dep_spec_parse(dependencies[i].spec, &parsed);
		size_t canonical_length = 0;
		(void)fun_dep_spec_render(&parsed, canonical, sizeof(canonical),
								  &canonical_length);
		manifest_emit_literal(emitter, dependencies[i].name);
		manifest_emit_literal(emitter, " = ");
		manifest_emit_bytes(emitter, canonical, canonical_length);
		manifest_emit_char(emitter, '\n');
	}
}

FunManifestError
fun_manifest_render(const FunManifestSettings *settings,
					const FunManifestDependencySpec *dependencies,
					size_t dependency_count, char *output, size_t output_size,
					size_t *output_length, FunManifestDiagnostic *diagnostic)
{
	manifest_diag_clear(diagnostic);
	if (output_length == NULL)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_NULL_ARGUMENT);
	*output_length = 0;

	if (settings == NULL)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_NULL_ARGUMENT);
	if (settings->name == NULL || settings->version == NULL ||
		settings->description == NULL || settings->entry == NULL ||
		settings->output == NULL || settings->standard == NULL ||
		settings->flags == NULL || settings->cpu == NULL)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_NULL_ARGUMENT);
	if (dependency_count > 0 && dependencies == NULL)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_NULL_ARGUMENT);
	if (dependencies != NULL) {
		for (size_t i = 0; i < dependency_count; i++) {
			if (dependencies[i].name == NULL || dependencies[i].spec == NULL)
				return manifest_diag_fail_plain(diagnostic,
												FUN_MANIFEST_ERR_NULL_ARGUMENT);
		}
	}
	if (output == NULL && output_size > 0)
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_NULL_ARGUMENT);

	String values[FUN_MANIFEST_SETTING_COUNT];
	values[0] = settings->name;
	values[1] = settings->version;
	values[2] = settings->description;
	values[3] = settings->entry;
	values[4] = settings->output;
	values[5] = settings->standard;
	values[6] = settings->flags;
	values[7] = settings->cpu;
	for (size_t i = 0; i < (size_t)FUN_MANIFEST_SETTING_COUNT; i++) {
		FunManifestError error = manifest_render_validate_setting(
			g_manifest_setting_keys[i], values[i], i, diagnostic);
		if (error != FUN_MANIFEST_OK)
			return error;
	}

	char canonical[FUN_MANIFEST_VALUE_MAX + 1];
	for (size_t i = 0; i < dependency_count; i++) {
		size_t canonical_length = 0;
		FunManifestError error = manifest_render_validate_dependency(
			dependencies, i, canonical, sizeof(canonical), &canonical_length,
			diagnostic);
		if (error != FUN_MANIFEST_OK)
			return error;
	}

	ManifestEmitter measure;
	measure.output = NULL;
	measure.write = 0;
	measure.position = 0;
	manifest_render_emit(&measure, settings, dependencies, dependency_count);
	size_t required = measure.position;

	if (output == NULL && output_size == 0) {
		*output_length = required;
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_BUFFER_TOO_SMALL);
	}
	if (output_size < required + 1) {
		*output_length = required;
		return manifest_diag_fail_plain(diagnostic,
										FUN_MANIFEST_ERR_BUFFER_TOO_SMALL);
	}

	ManifestEmitter emit;
	emit.output = output;
	emit.write = 1;
	emit.position = 0;
	manifest_render_emit(&emit, settings, dependencies, dependency_count);
	output[emit.position] = '\0';
	*output_length = emit.position;
	return FUN_MANIFEST_OK;
}

/* ---------------------------------------------------------------------
 * Diagnostic formatting
 * --------------------------------------------------------------------- */

static void manifest_emit_escaped(ManifestEmitter *emitter, const char *bytes,
								  size_t length)
{
	static const char hex[] = "0123456789ABCDEF";
	for (size_t i = 0; i < length; i++) {
		unsigned char c = (unsigned char)bytes[i];
		if (c < 0x20 || c == 0x7F) {
			manifest_emit_literal(emitter, "\\x");
			manifest_emit_char(emitter, hex[c >> 4]);
			manifest_emit_char(emitter, hex[c & 0x0F]);
		} else {
			manifest_emit_char(emitter, (char)c);
		}
	}
}

static void manifest_format_emit(ManifestEmitter *emitter,
								 const FunManifestDiagnostic *diagnostic)
{
	manifest_emit_literal(emitter, "fun.ini");
	if (diagnostic->line > 0) {
		char digits[32];
		voidResult converted = fun_string_from_int((int64_t)diagnostic->line,
												   10, digits, sizeof(digits));
		manifest_emit_char(emitter, ':');
		if (fun_error_is_ok(converted.error))
			manifest_emit_literal(emitter, digits);
	}
	manifest_emit_literal(emitter, ": ");
	manifest_emit_literal(emitter,
						  fun_manifest_error_message(diagnostic->error));
	if (diagnostic->has_key) {
		manifest_emit_literal(emitter, ": key '");
		manifest_emit_escaped(emitter, diagnostic->key, diagnostic->key_length);
		manifest_emit_char(emitter, '\'');
	}
	if (diagnostic->has_value) {
		manifest_emit_literal(emitter, ": value '");
		manifest_emit_escaped(emitter, diagnostic->value,
							  diagnostic->value_length);
		manifest_emit_char(emitter, '\'');
	}
	if (diagnostic->error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
		diagnostic->spec_error != FUN_DEP_SPEC_OK) {
		manifest_emit_literal(emitter, ": ");
		manifest_emit_literal(
			emitter, fun_dep_spec_error_message(diagnostic->spec_error));
	}
}

FunManifestError
fun_manifest_format_diagnostic(const FunManifestDiagnostic *diagnostic,
							   char *output, size_t output_size,
							   size_t *output_length)
{
	if (output_length == NULL)
		return FUN_MANIFEST_ERR_NULL_ARGUMENT;
	*output_length = 0;
	if (diagnostic == NULL)
		return FUN_MANIFEST_ERR_NULL_ARGUMENT;
	if (output == NULL && output_size > 0)
		return FUN_MANIFEST_ERR_NULL_ARGUMENT;

	ManifestEmitter measure;
	measure.output = NULL;
	measure.write = 0;
	measure.position = 0;
	manifest_format_emit(&measure, diagnostic);
	size_t required = measure.position;

	if (output == NULL && output_size == 0) {
		*output_length = required;
		return FUN_MANIFEST_ERR_BUFFER_TOO_SMALL;
	}
	if (output_size < required + 1) {
		*output_length = required;
		return FUN_MANIFEST_ERR_BUFFER_TOO_SMALL;
	}

	ManifestEmitter emit;
	emit.output = output;
	emit.write = 1;
	emit.position = 0;
	manifest_format_emit(&emit, diagnostic);
	output[emit.position] = '\0';
	*output_length = emit.position;
	return FUN_MANIFEST_OK;
}
