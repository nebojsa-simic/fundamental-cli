#ifndef BUILD_GENERATOR_INTERNAL_H
#define BUILD_GENERATOR_INTERNAL_H

#include <stddef.h>

#include "build/build.h"
#include "package/copy_internal.h"

/*
 * Internal seams for source scanning and build generation. The public
 * build_scan_sources()/build_generate_current() wrappers pass
 * fun_package_default_ops(); tests inject package copy ops to exercise
 * vendor-root entry-kind/listing failures deterministically.
 */
SourceScanResult build_scan_sources_with_ops(const FunPackageOps *ops);
BuildGenerationResult build_generate_current_with_ops(const FunPackageOps *ops);

/*
 * Format `prefix` followed by `value` into `buffer` with printable ASCII
 * (0x20..0x7E) kept readable and every other byte escaped as \xNN with
 * uppercase hex digits. Output is always NUL-terminated and bounded; no raw
 * control bytes are emitted. Returns buffer.
 */
String build_format_error_sanitized(char *buffer, size_t buffer_size,
									const char *prefix, const char *value);

#endif
