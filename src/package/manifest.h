#ifndef PACKAGE_MANIFEST_H
#define PACKAGE_MANIFEST_H

#include <stddef.h>

#include "fundamental/config/config.h"
#include "fundamental/string/string.h"
#include "package/spec.h"

/*
 * Dependency manifest module for fun.ini.
 *
 * All reads, validation, classification, and edits go through a
 * caller-initialized fundamental Config for application name "fun"; the module
 * does not resolve paths, parse INI text, or construct fun.ini paths. The
 * config library resolves {exe_dir}/fun.ini.
 *
 * The manifest is a flat key/value dialect: the eight documented project
 * settings are settings, and every other entry key is a dependency whose value
 * must parse as a dependency specification and whose name must satisfy the
 * shared package name rules plus flat INI key representability.
 *
 * All String parameters are NUL-terminated caller strings. Entry callback
 * slices are valid only during the callback.
 */

#define FUN_MANIFEST_NAME_MAX_BYTES 255
#define FUN_MANIFEST_KEY_MAX CONFIG_INI_KEY_MAX
#define FUN_MANIFEST_VALUE_MAX CONFIG_INI_VALUE_MAX
#define FUN_MANIFEST_SETTING_COUNT 8

typedef enum {
	FUN_MANIFEST_OK = 0,
	FUN_MANIFEST_ERR_NULL_ARGUMENT,
	FUN_MANIFEST_ERR_NOT_FOUND,
	FUN_MANIFEST_ERR_DUPLICATE_KEY,
	FUN_MANIFEST_ERR_MALFORMED_LINE,
	FUN_MANIFEST_ERR_EMPTY_KEY,
	FUN_MANIFEST_ERR_KEY_TOO_LONG,
	FUN_MANIFEST_ERR_VALUE_TOO_LONG,
	FUN_MANIFEST_ERR_LINE_TOO_LONG,
	FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
	FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE,
	FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
	FUN_MANIFEST_ERR_NAME_IS_SETTING,
	FUN_MANIFEST_ERR_DEPENDENCY_EXISTS,
	FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
	FUN_MANIFEST_ERR_DUPLICATE_NAME,
	FUN_MANIFEST_ERR_INVALID_SETTING_VALUE,
	FUN_MANIFEST_ERR_CONFIG_READ,
	FUN_MANIFEST_ERR_CONFIG_WRITE,
	FUN_MANIFEST_ERR_BUFFER_TOO_SMALL
} FunManifestError;

typedef struct {
	FunManifestError error; /* OK for a cleared/success diagnostic */
	size_t line; /* 1-based line; 0 when not line-specific */
	FunDepSpecError spec_error; /* OK unless error == INVALID_DEPENDENCY_SPEC */
	int has_key;
	int has_value;
	char key[FUN_MANIFEST_KEY_MAX + 1]; /* NUL-terminated when has_key */
	size_t key_length; /* full length; never a truncated copy */
	char value[FUN_MANIFEST_VALUE_MAX + 1]; /* NUL-terminated when has_value */
	size_t value_length;
} FunManifestDiagnostic;

typedef struct {
	String name;
	String version;
	String description;
	String entry;
	String output;
	String standard;
	String flags;
	String cpu;
} FunManifestSettings;

typedef struct {
	String name; /* NUL-terminated dependency name */
	String spec; /* NUL-terminated dependency specification text */
} FunManifestDependencySpec;

typedef enum {
	FUN_MANIFEST_ENTRY_SETTING = 0,
	FUN_MANIFEST_ENTRY_DEPENDENCY
} FunManifestEntryKind;

typedef struct {
	FunManifestEntryKind kind;
	size_t line; /* 1-based physical line number */
	String key; /* callback-scoped; valid only during the callback */
	String value; /* callback-scoped; valid only during the callback */
	FunDepSpec spec; /* dependency only; slices value; zeroed for settings */
} FunManifestEntry;

typedef void (*FunManifestEntryFn)(const FunManifestEntry *entry,
								   void *context);

int fun_manifest_is_setting(String key);
const char *fun_manifest_setting_key(size_t index); /* NULL past end */

/*
 * Pure validation of a requested dependency name against the shared package
 * name rules plus flat INI key representability. Performs no I/O. NULL name ->
 * NULL_ARGUMENT, invalid/unrepresentable -> INVALID_DEPENDENCY_NAME, valid ->
 * OK.
 */
FunManifestError fun_manifest_validate_name(String name);

/*
 * Validate adding a dependency exactly like fun_manifest_add_dependency
 * (existing manifest, requested name, setting conflict, duplicate, spec parse
 * and canonical rendering/storability/limits) and then probe the Config-resolved
 * manifest location read-only: missing/linked/uncaptured -> NOT_FOUND,
 * directory/other non-regular/probe error -> CONFIG_WRITE, regular file ->
 * success. Never invokes a config writer and leaves fun.ini unchanged.
 */
FunManifestError fun_manifest_precheck_add(Config *config, String name,
										   String spec,
										   FunManifestDiagnostic *diagnostic);

/*
 * Validate and enumerate the manifest in physical file order. With each ==
 * NULL this is validate-only. Missing, linked, and non-regular targets read as
 * an empty manifest. The whole manifest is validated before any entry is
 * delivered; an error in the final enumeration scan is reported after any
 * callbacks already delivered.
 */
FunManifestError fun_manifest_read(Config *config, FunManifestEntryFn each,
								   void *context,
								   FunManifestDiagnostic *diagnostic);

/* Append, replace, or remove one dependency line through the config writers. */
FunManifestError fun_manifest_add_dependency(Config *config, String name,
											 String spec,
											 FunManifestDiagnostic *diagnostic);
FunManifestError
fun_manifest_update_dependency(Config *config, String name, String spec,
							   FunManifestDiagnostic *diagnostic);
FunManifestError
fun_manifest_remove_dependency(Config *config, String name,
							   FunManifestDiagnostic *diagnostic);

/*
 * Pure renderer for the fully generated flat initial manifest. LF endings, no
 * section headers, settings in documented order, blank line, "; dependencies",
 * then one canonical dependency line per input dependency.
 */
FunManifestError
fun_manifest_render(const FunManifestSettings *settings,
					const FunManifestDependencySpec *dependencies,
					size_t dependency_count, char *output, size_t output_size,
					size_t *output_length, FunManifestDiagnostic *diagnostic);

/* Stable, non-empty, pairwise-distinct message for every result code. */
const char *fun_manifest_error_message(FunManifestError error);

/*
 * Format a diagnostic as "fun.ini:<line>: <message>" (or "fun.ini: <message>"
 * for line 0) with optional key/value/spec clauses and control-byte escaping.
 */
FunManifestError
fun_manifest_format_diagnostic(const FunManifestDiagnostic *diagnostic,
							   char *output, size_t output_size,
							   size_t *output_length);

#endif
