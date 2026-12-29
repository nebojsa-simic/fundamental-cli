#ifndef LIBRARY_PATH_H
#define LIBRARY_PATH_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "../error/error.h"
#include "../string/string.h"
#include "../memory/memory.h"

// ------------------------------------------------------------------
// Path Type Definition
// ------------------------------------------------------------------

/**
 * Path represents a filesystem path as an array of string components
 * without platform-specific separators.
 *
 * Components are stored in a caller-owned array of const char* pointers.
 * `count` is how many entries are in use; `capacity` is how many pointer
 * slots the array holds. A destination Path's count is ignored and its
 * capacity bounds every write: if the result does not fit, the operation
 * returns ERROR_CODE_BUFFER_TOO_SMALL and leaves the Path (array, count,
 * is_absolute) unchanged. A capacity of zero means the destination has
 * no writable slots; if components is NULL with a non-zero capacity the
 * operation returns ERROR_CODE_NULL_POINTER.
 *
 * An input Path with count > capacity is rejected with
 * ERROR_CODE_PATH_INVALID, and a non-empty input with components == NULL
 * is rejected with ERROR_CODE_NULL_POINTER (NULL takes precedence).
 * fun_path_to_string() still renders a relative empty NULL-component Path as
 * "." (absolute and explicit-root count-0 rules are documented below).
 * A successful empty result may therefore have components == NULL while
 * fun_path_is_valid() returns false (it rejects every NULL array).
 *
 * The is_absolute flag indicates whether the path is absolute.
 *
 * The root field holds an optional canonical root prefix without a trailing
 * separator, or NULL when the path has no explicit root. Canonical roots
 * produced by parsing are a Windows drive ("C:"), an extended/device drive
 * ("\\?\C:" or "\\.\C:"), a UNC share ("\\server\share"), an extended UNC
 * share ("\\?\UNC\server\share"), or NULL for relative paths and Windows
 * rooted paths whose root is resolved from the current drive or UNC share at
 * render/I/O time. Root-only paths (count == 0 with a root) render as the
 * root followed by the platform separator.
 *
 * Lifetime: root is borrowed. It points into the mutable buffer passed to
 * fun_path_from_string()/fun_path_from_cstr(), or into the input Path's
 * storage inherited by join/normalize/parent/filename; no operation allocates
 * root storage. The pointer remains valid only while that storage lives.
 *
 * Hand-built Paths are validated only for structural root invariants: a
 * non-NULL root requires is_absolute = true, is non-empty, and has no trailing
 * '/' or '\\'. Structurally valid non-canonical root text is rendered
 * verbatim without normalization. A Path violating these invariants is invalid
 * (fun_path_is_valid() returns false; operations reject with
 * ERROR_CODE_PATH_INVALID).
 *
 * `root` is appended after `capacity`, so the older four-field positional
 * aggregate initializer ({ components, count, is_absolute, capacity })
 * zero-initializes `root` to NULL. It emits -Wmissing-field-initializers under
 * -Wextra and fails under -Werror; prefer the five-field form or a designated
 * initializer with .root.
 *
 * For fun_path_to_string(), count == 0 with components == NULL is accepted:
 * a relative Path renders ".", an explicit-root absolute Path renders root
 * plus the platform separator, a POSIX absolute Path renders "/", and a
 * Windows rootless absolute Path resolves the current root followed by the
 * separator. No component pointer is dereferenced in those cases.
 *
 * Example:
 * const char *comps[16];
 * Path path = { comps, 0, false, 16, NULL };
 */
typedef struct {
	const char **components; // Array of path component strings
	size_t count; // Number of components currently in use
	bool is_absolute; // Whether path is absolute
	size_t capacity; // Number of pointer slots available in components
	const char *root; // Borrowed canonical root prefix, or NULL
} Path;

/**
 * Recommended number of components for a caller-owned array that must
 * accept arbitrary path depth (for example archive extraction).
 *
 * This macro is not a limit enforced by the library: every function
 * that writes a Path is bounded by that Path's `capacity`, which the
 * caller sets to the real array size. A destination with capacity 0
 * cannot receive components.
 */
#define FUN_PATH_MAX_COMPONENTS 256

/**
 * OutputPath is a typedef for Path* to follow library conventions
 * for output parameters.
 */
typedef Path *OutputPath;

/**
 * PathComponent represents a single path component string.
 */
typedef const char *PathComponent;

/**
 * PathResult for error handling with Path return values.
 */
DEFINE_RESULT_TYPE(Path);

// ------------------------------------------------------------------
// Path Conversion Functions
// ------------------------------------------------------------------

/**
 * Convert a null-terminated string to a Path structure.
 * 
 * @param path REQUIRED - String path to parse (e.g., "/home/user/file.txt")
 * @param output REQUIRED - Pre-allocated Path structure to populate
 * 
 * @return ErrorResult with operation status
 * 
 * Example:
 * char text[] = "/home/user/docs";
 * const char *components[FUN_PATH_MAX_COMPONENTS];
 * Path parsed = { components, 0, false, FUN_PATH_MAX_COMPONENTS, NULL };
 * ErrorResult result = fun_path_from_string(text, &parsed);
 */
ErrorResult fun_path_from_string(char *path, OutputPath output);

/**
 * Convert a const char* string to a Path, copying into caller-provided scratch
 * buffer first (since fun_path_from_string requires a mutable string).
 *
 * @param path       REQUIRED - Const string to parse
 * @param buf        REQUIRED - Caller-provided mutable scratch buffer (will be
 *                              modified by fun_path_from_string)
 * @param buf_size   REQUIRED - Size of scratch buffer
 * @param output     REQUIRED - Pre-allocated Path structure to populate
 *
 * @return ErrorResult with operation status
 *
 * Example:
 * char buf[512];
 * const char *comps[FUN_PATH_MAX_COMPONENTS];
 * Path path = { comps, 0, false, FUN_PATH_MAX_COMPONENTS, NULL };
 * ErrorResult r = fun_path_from_cstr("tests/foo/test.c", buf, sizeof(buf), &path);
 */
static inline ErrorResult fun_path_from_cstr(const char *path, char *buf,
											 size_t buf_size, OutputPath output)
{
	if (path == NULL || buf == NULL || output == NULL) {
		return (ErrorResult){ .code = ERROR_CODE_NULL_POINTER,
							  .message = "NULL pointer" };
	}
	if (buf_size == 0) {
		return (ErrorResult){ .code = ERROR_CODE_BUFFER_TOO_SMALL,
							  .message = "Buffer size is 0" };
	}

	/* Measure first so a path that does not fit writes nothing. */
	size_t len = 0;
	while (path[len] != '\0') {
		len++;
	}
	if (len >= buf_size) {
		return (ErrorResult){ .code = ERROR_CODE_BUFFER_TOO_SMALL,
							  .message = "Path does not fit buffer" };
	}

	for (size_t i = 0; i <= len; i++) {
		buf[i] = path[i];
	}
	return fun_path_from_string(buf, output);
}

/**
 * Convert a Path structure to a null-terminated string.
 * 
 * @param path REQUIRED - Path to convert
 * @param output REQUIRED - Buffer to store result string
 * @param buffer_size REQUIRED - Size of output buffer in bytes
 * 
 * @return ErrorResult with operation status
 * 
 * Example:
 * char buffer[512];
 * Path path = ...;
 * ErrorResult result = fun_path_to_string(path, buffer, sizeof(buffer));
 */
ErrorResult fun_path_to_string(Path path, OutputString output,
							   size_t buffer_size);

// ------------------------------------------------------------------
// Path Operations
// ------------------------------------------------------------------

/**
 * Join two Paths into a single Path.
 * 
 * @param base REQUIRED - Base path
 * @param relative REQUIRED - Relative path to append
 * @param output REQUIRED - Pre-allocated Path structure for result
 * 
 * @return ErrorResult with operation status
 * 
 * Example:
 * Path base = ...;
 * Path relative = ...;
 * Path result = { 0 };
 * const char *components[32];
 * result.components = components;
 * result.capacity = 32;
 * result.root = NULL;
 * fun_path_join(base, relative, &result);
 */
ErrorResult fun_path_join(Path base, Path relative, OutputPath output);

/**
 * Normalize a Path by resolving . and .. components.
 * 
 * @param path REQUIRED - Path to normalize
 * @param output REQUIRED - Pre-allocated Path structure for result
 * 
 * @return ErrorResult with operation status
 * 
 * Example:
 * Path path = ...;
 * Path normalized = { 0 };
 * const char *components[32];
 * normalized.components = components;
 * normalized.capacity = 32;
 * normalized.root = NULL;
 * fun_path_normalize(path, &normalized);
 */
ErrorResult fun_path_normalize(Path path, OutputPath output);

/**
 * Extract parent directory from a Path.
 * 
 * @param path REQUIRED - Path to get parent of
 * @param output REQUIRED - Pre-allocated Path structure for result
 * 
 * @return ErrorResult with operation status
 * 
 * Example:
 * Path path = ...;
 * Path parent = { 0 };
 * const char *components[32];
 * parent.components = components;
 * parent.capacity = 32;
 * parent.root = NULL;
 * fun_path_get_parent(path, &parent);
 */
ErrorResult fun_path_get_parent(Path path, OutputPath output);

/**
 * Extract filename (last component) from a Path.
 * 
 * @param path REQUIRED - Path to get filename from
 * @param output REQUIRED - Pre-allocated Path structure for result
 * 
 * @return ErrorResult with operation status
 * 
 * Example:
 * Path path = ...;
 * Path filename = { 0 };
 * const char *components[1];
 * filename.components = components;
 * filename.capacity = 1;
 * filename.root = NULL;
 * fun_path_get_filename(path, &filename);
 */
ErrorResult fun_path_get_filename(Path path, OutputPath output);

// ------------------------------------------------------------------
// Path Component Access
// ------------------------------------------------------------------

/**
 * Get component at specified index.
 * 
 * @param path REQUIRED - Path to access
 * @param index REQUIRED - Index of component (0-based)
 * 
 * @return PathComponent at index, NULL if out of bounds
 * 
 * Example:
 * Path path = ...;
 * String component = fun_path_get_component(path, 0);
 */
PathComponent fun_path_get_component(Path path, size_t index);

/**
 * Get number of components in path.
 *
 * @param path REQUIRED - Path to query
 *
 * @return Number of components, or 0 when the Path is inconsistent
 *         (count greater than capacity)
 *
 * Example:
 * Path path = ...;
 * size_t count = fun_path_component_count(path);
 */
size_t fun_path_component_count(Path path);

/**
 * Validate Path structure.
 * 
 * @param path REQUIRED - Path to validate
 * 
 * @return true if path is valid (all components non-NULL and non-empty)
 * 
 * Example:
 * Path path = ...;
 * if (fun_path_is_valid(path)) {
 *     // Path is well-formed
 * }
 */
bool fun_path_is_valid(Path path);

#endif // LIBRARY_PATH_H
