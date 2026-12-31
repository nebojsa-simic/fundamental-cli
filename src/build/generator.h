#ifndef BUILD_GENERATOR_H
#define BUILD_GENERATOR_H

#include "build/build.h"

/**
 * CPU/ISA target selected by the `cpu` config value.
 */
typedef enum {
	BUILD_CPU_SCALAR,
	BUILD_CPU_AVX2,
	BUILD_CPU_AVX512,
	BUILD_CPU_INVALID
} BuildCpuTarget;

/**
 * Parse a cpu config value ("scalar"/"avx2"/"avx512").
 * Returns BUILD_CPU_INVALID for any unrecognized value.
 */
BuildCpuTarget build_cpu_target_parse(String value);

/**
 * build_ini_read_name() result codes.
 */
#define BUILD_INI_NAME_ABSENT 0
#define BUILD_INI_NAME_OK 1
#define BUILD_INI_NAME_TOO_LONG 2

/**
 * Read project name from fun.ini into output buffer.
 * Returns BUILD_INI_NAME_OK on success, BUILD_INI_NAME_ABSENT if absent or
 * empty, or BUILD_INI_NAME_TOO_LONG if the name does not fit the buffer.
 */
int build_ini_read_name(char *output, size_t output_size);

/**
 * Validate project name and every scanned source/ISA source/object path.
 * Name allowlist: [A-Za-z0-9._-]+; relative path allowlist:
 * [A-Za-z0-9._/-]+ (non-empty, not leading '/'). Returns 1 when valid; on
 * failure returns 0 and sets *error_message to a message naming the rejected
 * field/path.
 */
int build_validate_generation(const char *name, SourceScanResult scan_result,
							  String *error_message);

/**
 * Build space-separated source file list for GCC command.
 * Returns 1 on success, 0 if the full list plus NUL terminator does not fit.
 */
int build_sources_string(SourceScanResult scan_result, char *buffer,
						 size_t buffer_size);

/**
 * Append string to *ptr within buf_end. Requires room for the string plus its
 * NUL terminator. Returns 1 on success and advances *ptr; returns 0 on
 * overflow without writing bytes or advancing *ptr.
 */
int build_append(char **ptr, const char *s, char *buf_end);

/**
 * Append " -I <vendor include path>" for every scanned vendor dependency in
 * scan order. Returns 1 on success, 0 on overflow without valid output.
 */
int build_append_vendor_includes(char **ptr, char *buf_end,
								 SourceScanResult scan_result);

/**
 * Append build-script code that reads FUN_VERSION from fun.ini and
 * FUN_FUNDAMENTAL_VERSION from vendor/fundamental/VERSION at run time,
 * defaulting to "unknown". Windows emits batch code (CRLF line endings);
 * POSIX emits bash code (LF line endings). Returns 1 on success, 0 on
 * overflow without valid output.
 */
int build_append_version_setup_windows(char **ptr, char *buf_end);
int build_append_version_setup_posix(char **ptr, char *buf_end);

/**
 * Append the GCC -D flags that inject the FUN_VERSION and
 * FUN_FUNDAMENTAL_VERSION shell variables as FUN_VERSION_STRING and
 * FUN_FUNDAMENTAL_VERSION_STRING compiler defines. Returns 1 on success, 0 on
 * overflow without valid output.
 */
int build_append_version_defines_windows(char **ptr, char *buf_end);
int build_append_version_defines_posix(char **ptr, char *buf_end);

/**
 * Write script content to file, overwriting if it exists.
 */
BuildGenerationResult build_write_script(const char *script_path,
										 const char *content);

#endif /* BUILD_GENERATOR_H */
