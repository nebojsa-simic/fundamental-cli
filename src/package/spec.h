#ifndef PACKAGE_SPEC_H
#define PACKAGE_SPEC_H

#include <stddef.h>

#include "fundamental/string/string.h"

/*
 * Dependency specification module for fun.ini dependency values.
 *
 * Pure module: it performs no I/O, allocation, path existence checks, git
 * operations, or digest verification. Every result depends only on the input
 * bytes, so behavior is identical on Windows and Linux.
 *
 * Input lifetime:
 *   fun_dep_spec_parse stores slices into the caller's `input` buffer: both
 *   `source` and `ref` point inside `input`. The caller must keep the input
 *   buffer alive and unchanged while the FunDepSpec is in use. The digest is
 *   copied into the fixed-size digest field.
 *
 * Terminology:
 *   - Full source slice: `source` / `source_length` holds scheme + "://" +
 *     locator (the payload without reference and digest suffixes). To render,
 *     the scheme is emitted exactly once as part of this slice.
 *   - Payload: the bytes after "://" and before the "@<ref>" and
 *     "#sha256=<hex>" suffixes. The payload shape depends on the scheme.
 *   - Reference: `ref` / `ref_length` is the slice after "@" (not
 *     NUL-terminated), or NULL / 0 when has_ref == 0.
 *
 * Parsing conventions:
 *   - Only lowercase strict URL schemes are recognized: github://, https://,
 *     http://, ssh://, git://, git+file://, and file://.
 *   - A "#" anywhere in the input starts a digest fragment, which must be
 *     "sha256=" followed by exactly 64 hex characters. A literal "#" in a raw
 *     path is therefore not representable.
 *   - A reference is split at the scheme-specific rightmost "@": the whole
 *     payload for github:// and git+file://, and the path portion (never the
 *     authority/userinfo) for https://, http://, ssh://, and git://. file://
 *     never splits a reference; "@" is an ordinary path byte there.
 *   - fun_dep_spec_parse returns a distinct error enum for each failure
 *     category and leaves `out` unchanged on failure.
 *   - Null arguments: fun_dep_spec_parse reports NULL_ARGUMENT when `input`
 *     or `out` is NULL. fun_dep_spec_render reports NULL_ARGUMENT when `spec`
 *     or `output_length` is NULL, or when `output` is NULL while
 *     `output_size` is greater than 0; `output == NULL` with `output_size == 0`
 *     is a length query that returns BUFFER_TOO_SMALL with the required length
 *     (excluding the NUL terminator) in `output_length`. A NULL `spec` or
 *     `output_length`, or `output == NULL` with `output_size > 0`, is
 *     NULL_ARGUMENT for fun_dep_spec_default_name; `output == NULL` with
 *     `output_size == 0` is allowed for querying the name length.
 */

typedef enum {
	FUN_DEP_SPEC_SCHEME_GITHUB,
	FUN_DEP_SPEC_SCHEME_HTTPS,
	FUN_DEP_SPEC_SCHEME_HTTP,
	FUN_DEP_SPEC_SCHEME_SSH,
	FUN_DEP_SPEC_SCHEME_GIT,
	FUN_DEP_SPEC_SCHEME_GIT_FILE,
	FUN_DEP_SPEC_SCHEME_FILE
} FunDepSpecScheme;

typedef enum {
	FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE,
	FUN_DEP_SPEC_TRANSPORT_GIT,
	FUN_DEP_SPEC_TRANSPORT_FILE
} FunDepSpecTransport;

typedef enum {
	FUN_DEP_SPEC_OK = 0,
	FUN_DEP_SPEC_ERR_NULL_ARGUMENT,
	FUN_DEP_SPEC_ERR_MISSING_SCHEME,
	FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME,
	FUN_DEP_SPEC_ERR_MALFORMED_SCHEME,
	FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
	FUN_DEP_SPEC_ERR_EMPTY_REFERENCE,
	FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
	FUN_DEP_SPEC_ERR_OVERLONG_REFERENCE,
	FUN_DEP_SPEC_ERR_LATEST_NOT_SUPPORTED,
	FUN_DEP_SPEC_ERR_DIGEST_FORMAT,
	FUN_DEP_SPEC_ERR_DIGEST_LENGTH,
	FUN_DEP_SPEC_ERR_DIGEST_CHARACTERS,
	FUN_DEP_SPEC_ERR_BUFFER_TOO_SMALL
} FunDepSpecError;

typedef enum {
	FUN_DEP_SPEC_NAME_OK = 0,
	FUN_DEP_SPEC_NAME_NONE,
	FUN_DEP_SPEC_NAME_BUFFER_TOO_SMALL,
	FUN_DEP_SPEC_NAME_NULL_ARGUMENT
} FunDepSpecNameResult;

typedef struct {
	FunDepSpecScheme scheme;
	FunDepSpecTransport transport; /* derived from scheme; filled by parse */
	String source; /* full source slice: scheme + "://" + locator,
	                        excluding ref and digest suffixes */
	size_t source_length;
	String ref; /* slice of input, or NULL when has_ref == 0 */
	size_t ref_length;
	int has_ref;
	char digest[64]; /* normalized lowercase hex, valid when has_digest == 1 */
	int has_digest;
} FunDepSpec;

/* Parse `input` into `out`. Returns FUN_DEP_SPEC_OK on success. */
FunDepSpecError fun_dep_spec_parse(String input, FunDepSpec *out);

/*
 * Render `spec` canonically into `output`: full source slice, then optional
 * "@<ref>", then optional lowercase "#sha256=<digest>", then NUL. Returns
 * BUFFER_TOO_SMALL without writing anything when `output_size` is smaller than
 * the required size plus terminator; `*output_length` receives the required
 * length excluding the terminator on both success and BUFFER_TOO_SMALL.
 */
FunDepSpecError fun_dep_spec_render(const FunDepSpec *spec, char *output,
									size_t output_size, size_t *output_length);

/*
 * Derive the default dependency name from the full source slice into
 * `output`: the final path component (after ignoring trailing "/" and "\")
 * with one case-sensitive trailing ".git" removed. Returns one of
 * FUN_DEP_SPEC_NAME_OK (name NUL-terminated, length excludes NUL),
 * FUN_DEP_SPEC_NAME_NONE (no usable name, length 0, nothing written),
 * FUN_DEP_SPEC_NAME_BUFFER_TOO_SMALL (nothing written, length reports the
 * required name length excluding terminator), or FUN_DEP_SPEC_NAME_NULL_ARGUMENT.
 */
FunDepSpecNameResult fun_dep_spec_default_name(const FunDepSpec *spec,
											   char *output, size_t output_size,
											   size_t *output_length);

/*
 * Return a stable, non-empty, human-readable message for `error`. All enum
 * values (including FUN_DEP_SPEC_OK) have pairwise distinct messages.
 */
const char *fun_dep_spec_error_message(FunDepSpecError error);

#endif
