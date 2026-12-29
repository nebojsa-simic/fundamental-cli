#ifndef LIBRARY_FILESYSTEM_PATH_INTERNAL_H
#define LIBRARY_FILESYSTEM_PATH_INTERNAL_H

#include "fundamental/filesystem/path.h"

/*
 * Private shared path helpers. Not part of the public API.
 *
 * Platform arch helpers are implemented in arch/filesystem/<platform>/path.c.
 */

/* Platform path separator and working directory helpers. */
char fun_platform_path_separator(void);
int fun_platform_get_working_directory(char *output, size_t output_size);

/* True on Windows path grammar, false on POSIX grammar. */
bool fun_platform_path_windows_grammar(void);

/* True when c is a path separator for the platform grammar. */
bool fun_platform_path_is_separator(char c);

/* Structural root invariants: non-NULL root requires is_absolute, is
 * non-empty, and has no trailing '/' or '\'. */
bool fun_platform_path_root_valid(const char *root, bool is_absolute);

typedef enum {
	FUN_PLATFORM_PATH_PREFIX_RELATIVE = 0,
	FUN_PLATFORM_PATH_PREFIX_ROOTED,
	FUN_PLATFORM_PATH_PREFIX_DRIVE,
	FUN_PLATFORM_PATH_PREFIX_EXTENDED_DRIVE,
	FUN_PLATFORM_PATH_PREFIX_DEVICE_DRIVE,
	FUN_PLATFORM_PATH_PREFIX_UNC,
	FUN_PLATFORM_PATH_PREFIX_EXTENDED_UNC,
	FUN_PLATFORM_PATH_PREFIX_INVALID
} FunPlatformPathPrefixKind;

typedef struct {
	FunPlatformPathPrefixKind kind;
	size_t root_length; /* canonical root bytes in [0, root_length) */
	size_t next_index; /* first byte after the root prefix separators */
} FunPlatformPathPrefix;

/*
 * Classify the path prefix without modifying the input.
 * Explicit root kinds set root_length and next_index; ROOTED (single leading
 * separator / POSIX leading separators) sets root_length = 0 and next_index
 * after the leading separators; RELATIVE sets root_length = 0, next_index = 0.
 */
FunPlatformPathPrefixKind
fun_platform_path_classify_prefix(const char *path, size_t length,
								  FunPlatformPathPrefix *prefix);

/* Canonicalize the explicit root text in place (Windows forward slashes to
 * backslashes; POSIX no-op). */
void fun_platform_path_canonicalize_root(char *path, size_t root_length);

/*
 * Resolve the current root for rootless absolute paths (Windows current drive
 * "C:" or current UNC share "\\server\share"). Returns 0 on success and writes
 * a null-terminated root string, or -1 when it cannot be determined.
 */
int fun_platform_path_current_root(char *output, size_t output_size);

/* Shared internal helpers implemented in src/filesystem/path.c. */

typedef struct {
	size_t root_prefix_len; /* rendered root bytes including separator, or 0 */
} FunPathRenderInfo;

/*
 * Validate an input Path for conversion/rendering/producers.
 * Order: NULL components (non-empty, or any count when require_components_array
 * is true), then count > capacity or invalid root invariants, then (when
 * require_components_array is true) a non-empty count with every component
 * pointer NULL is rejected as PATH_INVALID so I/O and walk never treat an
 * invalid Path as a root-only or current-directory target.
 */
ErrorResult fun_path_validate_input(Path path, bool require_components_array);

/*
 * Render a Path into buffer using the shared root-aware renderer.
 * Validates the input Path first (same order and flags as
 * fun_path_validate_input), resolves the current root once when needed, and
 * checks the buffer size before writing anything. Returns
 * ERROR_CODE_BUFFER_TOO_SMALL without partial output when the buffer cannot
 * hold the rendered path and terminator. Fills info when non-NULL.
 */
ErrorResult fun_path_render_shared(Path path, char *buffer, size_t buffer_size,
								   bool require_components_array,
								   FunPathRenderInfo *info);

#endif /* LIBRARY_FILESYSTEM_PATH_INTERNAL_H */
