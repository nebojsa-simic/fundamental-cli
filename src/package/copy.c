#include "package/copy_internal.h"

#include <stdint.h>

#include "fundamental/memory/memory.h"

/* ─── Small helpers (no C stdlib) ────────────────────────────────── */

static void copy_free_memory(void *pointer)
{
	if (pointer == NULL)
		return;
	Memory memory = pointer;
	fun_memory_free(&memory);
}

static int copy_utf8_valid(const char *text, size_t length)
{
	size_t i = 0;
	while (i < length) {
		unsigned char c = (unsigned char)text[i];
		if (c < 0x80) {
			i++;
			continue;
		}
		if (c >= 0xC2 && c <= 0xDF) {
			if (i + 1 >= length)
				return 0;
			unsigned char c1 = (unsigned char)text[i + 1];
			if (c1 < 0x80 || c1 > 0xBF)
				return 0;
			i += 2;
		} else if (c == 0xE0) {
			if (i + 2 >= length)
				return 0;
			unsigned char c1 = (unsigned char)text[i + 1];
			unsigned char c2 = (unsigned char)text[i + 2];
			if (c1 < 0xA0 || c1 > 0xBF || c2 < 0x80 || c2 > 0xBF)
				return 0;
			i += 3;
		} else if ((c >= 0xE1 && c <= 0xEC) || (c >= 0xEE && c <= 0xEF)) {
			if (i + 2 >= length)
				return 0;
			unsigned char c1 = (unsigned char)text[i + 1];
			unsigned char c2 = (unsigned char)text[i + 2];
			if (c1 < 0x80 || c1 > 0xBF || c2 < 0x80 || c2 > 0xBF)
				return 0;
			i += 3;
		} else if (c == 0xED) {
			if (i + 2 >= length)
				return 0;
			unsigned char c1 = (unsigned char)text[i + 1];
			unsigned char c2 = (unsigned char)text[i + 2];
			if (c1 < 0x80 || c1 > 0x9F || c2 < 0x80 || c2 > 0xBF)
				return 0;
			i += 3;
		} else if (c == 0xF0) {
			if (i + 3 >= length)
				return 0;
			unsigned char c1 = (unsigned char)text[i + 1];
			unsigned char c2 = (unsigned char)text[i + 2];
			unsigned char c3 = (unsigned char)text[i + 3];
			if (c1 < 0x90 || c1 > 0xBF || c2 < 0x80 || c2 > 0xBF || c3 < 0x80 ||
				c3 > 0xBF)
				return 0;
			i += 4;
		} else if (c >= 0xF1 && c <= 0xF3) {
			if (i + 3 >= length)
				return 0;
			unsigned char c1 = (unsigned char)text[i + 1];
			unsigned char c2 = (unsigned char)text[i + 2];
			unsigned char c3 = (unsigned char)text[i + 3];
			if (c1 < 0x80 || c1 > 0xBF || c2 < 0x80 || c2 > 0xBF || c3 < 0x80 ||
				c3 > 0xBF)
				return 0;
			i += 4;
		} else if (c == 0xF4) {
			if (i + 3 >= length)
				return 0;
			unsigned char c1 = (unsigned char)text[i + 1];
			unsigned char c2 = (unsigned char)text[i + 2];
			unsigned char c3 = (unsigned char)text[i + 3];
			if (c1 < 0x80 || c1 > 0x8F || c2 < 0x80 || c2 > 0xBF || c3 < 0x80 ||
				c3 > 0xBF)
				return 0;
			i += 4;
		} else {
			return 0;
		}
	}
	return 1;
}

/* ─── Basic path/name validation ─────────────────────────────────── */

static FunPackageCopyError copy_validate_path_basic(const char *path,
													size_t length)
{
	if (path == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	if (length == 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	for (size_t i = 0; i < length; i++) {
		if (path[i] == '\0')
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	}
	if (!copy_utf8_valid(path, length))
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	if (length >= FUN_PACKAGE_PATH_MAX_BYTES)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError fun_package_validate_path(const FunPackageOps *ops,
											  const char *path, size_t length)
{
	if (ops == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	FunPackageCopyError error = copy_validate_path_basic(path, length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	if (ops->validate_path == NULL)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	return ops->validate_path(path, length);
}

static char copy_ascii_lower(char c)
{
	if (c >= 'A' && c <= 'Z')
		return (char)(c - 'A' + 'a');
	return c;
}

static int copy_name_matches_literal(const char *name, size_t length,
									 const char *literal)
{
	size_t literal_length = 0;
	while (literal[literal_length] != '\0')
		literal_length++;
	if (length != literal_length)
		return 0;
	for (size_t i = 0; i < length; i++) {
		if (copy_ascii_lower(name[i]) != literal[i])
			return 0;
	}
	return 1;
}

static int copy_name_base_reserved(const char *name, size_t base_length)
{
	static const char *const reserved[] = { "con", "prn",	 "aux",
											"nul", "conin$", "conout$" };
	size_t reserved_count = sizeof(reserved) / sizeof(reserved[0]);
	for (size_t i = 0; i < reserved_count; i++) {
		if (copy_name_matches_literal(name, base_length, reserved[i]))
			return 1;
	}
	if (base_length == 4) {
		char c0 = copy_ascii_lower(name[0]);
		char c1 = copy_ascii_lower(name[1]);
		char c2 = copy_ascii_lower(name[2]);
		char c3 = name[3];
		if (c0 == 'c' && c1 == 'o' && c2 == 'm' && c3 >= '1' && c3 <= '9')
			return 1;
		if (c0 == 'l' && c1 == 'p' && c2 == 't' && c3 >= '1' && c3 <= '9')
			return 1;
	}
	return 0;
}

FunPackageCopyError fun_package_validate_name(const char *name,
											  size_t *out_length)
{
	if (name == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	size_t length = 0;
	while (name[length] != '\0') {
		length++;
		if (length > FUN_PACKAGE_NAME_MAX_BYTES)
			return FUN_PACKAGE_COPY_ERR_INVALID_NAME;
	}
	if (length == 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_NAME;
	if (!copy_utf8_valid(name, length))
		return FUN_PACKAGE_COPY_ERR_INVALID_NAME;
	if ((length == 1 && name[0] == '.') ||
		(length == 2 && name[0] == '.' && name[1] == '.'))
		return FUN_PACKAGE_COPY_ERR_INVALID_NAME;
	if (length >= 5 && name[0] == '.' && copy_ascii_lower(name[1]) == 'f' &&
		copy_ascii_lower(name[2]) == 'u' && copy_ascii_lower(name[3]) == 'n' &&
		name[4] == '-')
		return FUN_PACKAGE_COPY_ERR_INVALID_NAME;
	for (size_t i = 0; i < length; i++) {
		unsigned char c = (unsigned char)name[i];
		if ((c >= 0x01 && c <= 0x1F) || c == 0x7F)
			return FUN_PACKAGE_COPY_ERR_INVALID_NAME;
		if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
			c == '"' || c == '<' || c == '>' || c == '|')
			return FUN_PACKAGE_COPY_ERR_INVALID_NAME;
	}
	char last = name[length - 1];
	if (last == '.' || last == ' ')
		return FUN_PACKAGE_COPY_ERR_INVALID_NAME;
	size_t base_length = 0;
	while (base_length < length && name[base_length] != '.')
		base_length++;
	if (copy_name_base_reserved(name, base_length))
		return FUN_PACKAGE_COPY_ERR_INVALID_NAME;
	if (out_length != NULL)
		*out_length = length;
	return FUN_PACKAGE_COPY_OK;
}

/* ─── Path composition and candidate names ───────────────────────── */

FunPackageCopyError fun_package_compose_child(char *out, size_t *out_length,
											  const char *parent,
											  size_t parent_length,
											  const char *child,
											  size_t child_length)
{
	int need_separator =
		(parent_length > 0 && parent[parent_length - 1] != '/');
	size_t total = parent_length + (need_separator ? 1 : 0) + child_length;
	if (total >= FUN_PACKAGE_PATH_MAX_BYTES)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	size_t position = 0;
	for (size_t i = 0; i < parent_length; i++)
		out[position++] = parent[i];
	if (need_separator)
		out[position++] = '/';
	for (size_t i = 0; i < child_length; i++)
		out[position++] = child[i];
	out[position] = '\0';
	*out_length = position;
	return FUN_PACKAGE_COPY_OK;
}

static uint64_t copy_fnv1a64(const char *data, size_t length)
{
	uint64_t hash = 14695981039346656037ULL;
	for (size_t i = 0; i < length; i++) {
		hash ^= (unsigned char)data[i];
		hash *= 1099511628211ULL;
	}
	return hash;
}

static void copy_hash_hex(uint64_t hash, char out[16])
{
	static const char digits[] = "0123456789abcdef";
	for (size_t i = 0; i < 16; i++) {
		unsigned shift = (unsigned)((15 - i) * 4);
		unsigned nibble = (unsigned)((hash >> shift) & 0x0F);
		out[i] = digits[nibble];
	}
}

void fun_package_name_hash_hex(const char *name, size_t name_length,
							   char out[16])
{
	copy_hash_hex(copy_fnv1a64(name, name_length), out);
}

FunPackageCopyError fun_package_write_version_file(const FunPackageOps *ops,
												   const char *directory,
												   size_t directory_length,
												   const char *version,
												   size_t version_length)
{
	if (ops == NULL || directory == NULL || version == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	if (version_length == 0 || version_length > 255)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	for (size_t i = 0; i < version_length; i++) {
		char c = version[i];
		if (c == '\0' || c == '\r' || c == '\n')
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	}
	char version_path[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t version_path_length = 0;
	FunPackageCopyError error =
		fun_package_compose_child(version_path, &version_path_length, directory,
								  directory_length, "VERSION", 7);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = fun_package_validate_path(ops, version_path, version_path_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	if (ops->write_marker_file == NULL)
		return FUN_PACKAGE_COPY_ERR_IO;
	/* Path limit check above guarantees version_path fits; bytes buffer is
	 * fixed at version max (255) + one LF byte. */
	char contents[256];
	for (size_t i = 0; i < version_length; i++)
		contents[i] = version[i];
	contents[version_length] = '\n';
	FunPackageCopyError written = ops->write_marker_file(
		version_path, version_path_length, contents, version_length + 1);
	return written == FUN_PACKAGE_COPY_OK ? FUN_PACKAGE_COPY_OK :
											FUN_PACKAGE_COPY_ERR_IO;
}

FunPackageCopyError
fun_package_compose_candidate(char *out, size_t *out_length, const char *vendor,
							  size_t vendor_length, const char *prefix,
							  size_t prefix_length, const char hash_hex[16],
							  unsigned index)
{
	unsigned index_digits = index < 10 ? 1u : 2u;
	int need_separator =
		(vendor_length > 0 && vendor[vendor_length - 1] != '/');
	size_t total = vendor_length + (need_separator ? 1 : 0) + prefix_length +
				   16 + 1 + index_digits;
	if (total >= FUN_PACKAGE_PATH_MAX_BYTES)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	size_t position = 0;
	for (size_t i = 0; i < vendor_length; i++)
		out[position++] = vendor[i];
	if (need_separator)
		out[position++] = '/';
	for (size_t i = 0; i < prefix_length; i++)
		out[position++] = prefix[i];
	for (size_t i = 0; i < 16; i++)
		out[position++] = hash_hex[i];
	out[position++] = '-';
	if (index_digits == 2)
		out[position++] = (char)('0' + (index / 10));
	out[position++] = (char)('0' + (index % 10));
	out[position] = '\0';
	*out_length = position;
	return FUN_PACKAGE_COPY_OK;
}

static FunPackageCopyError copy_map_source_kind(FunPackageEntryKind kind)
{
	switch (kind) {
	case FUN_PACKAGE_ENTRY_DIRECTORY:
		return FUN_PACKAGE_COPY_OK;
	case FUN_PACKAGE_ENTRY_MISSING:
		return FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND;
	case FUN_PACKAGE_ENTRY_REGULAR_FILE:
		return FUN_PACKAGE_COPY_ERR_SOURCE_NOT_DIRECTORY;
	case FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE:
		return FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK;
	case FUN_PACKAGE_ENTRY_OTHER:
		return FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY;
	}
	return FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY;
}

/* ─── Default ops table ──────────────────────────────────────────── */

const FunPackageOps fun_package_default_ops_table = {
	fun_package_arch_validate_path,
	fun_package_arch_entry_kind,
	fun_package_arch_source_kind,
	fun_package_arch_list_directory,
	fun_package_arch_create_directory,
	fun_package_arch_remove_empty_directory,
	fun_package_arch_copy_file,
	fun_package_arch_remove_tree,
	fun_package_arch_rename,
	fun_package_arch_same_directory,
	fun_package_arch_write_marker_file,
	fun_package_arch_read_marker_file,
};

const FunPackageOps *fun_package_default_ops(void)
{
	return &fun_package_default_ops_table;
}

/* ─── Generic recursive copy ─────────────────────────────────────── */

typedef struct {
	size_t source_length;
	size_t destination_length;
	char source[FUN_PACKAGE_PATH_MAX_BYTES];
	char destination[FUN_PACKAGE_PATH_MAX_BYTES];
} CopyFrame;

typedef struct {
	CopyFrame *frames;
	size_t count;
	size_t capacity;
} CopyStack;

static void copy_stack_free(CopyStack *stack)
{
	if (stack->frames != NULL) {
		copy_free_memory(stack->frames);
		stack->frames = NULL;
	}
	stack->count = 0;
	stack->capacity = 0;
}

static FunPackageCopyError copy_stack_push(CopyStack *stack, const char *source,
										   size_t source_length,
										   const char *destination,
										   size_t destination_length)
{
	if (source_length >= FUN_PACKAGE_PATH_MAX_BYTES ||
		destination_length >= FUN_PACKAGE_PATH_MAX_BYTES)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	if (stack->count == stack->capacity) {
		size_t new_capacity = stack->capacity == 0 ? 4 : stack->capacity * 2;
		if (new_capacity > (size_t)-1 / sizeof(CopyFrame))
			return FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
		size_t bytes = new_capacity * sizeof(CopyFrame);
		MemoryResult result;
		if (stack->frames == NULL)
			result = fun_memory_allocate(bytes);
		else
			result = fun_memory_reallocate(stack->frames, bytes);
		if (fun_error_is_error(result.error))
			return FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
		stack->frames = (CopyFrame *)result.value;
		stack->capacity = new_capacity;
	}
	CopyFrame *frame = &stack->frames[stack->count++];
	frame->source_length = source_length;
	frame->destination_length = destination_length;
	for (size_t i = 0; i < source_length; i++)
		frame->source[i] = source[i];
	frame->source[source_length] = '\0';
	for (size_t i = 0; i < destination_length; i++)
		frame->destination[i] = destination[i];
	frame->destination[destination_length] = '\0';
	return FUN_PACKAGE_COPY_OK;
}

typedef struct {
	const FunPackageOps *ops;
	const char *source_parent;
	size_t source_parent_length;
	const char *destination_parent;
	size_t destination_parent_length;
	const char *destination_root;
	size_t destination_root_length;
	CopyStack *stack;
	char source_child[FUN_PACKAGE_PATH_MAX_BYTES];
	char destination_child[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error;
} CopyListingContext;

static int copy_list_entry(const char *name, size_t name_length,
						   FunPackageEntryKind kind, void *raw_context)
{
	CopyListingContext *context = (CopyListingContext *)raw_context;
	if (name == NULL || name_length == 0) {
		context->error = FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY;
		return 1;
	}
	for (size_t i = 0; i < name_length; i++) {
		if (name[i] == '\0') {
			context->error = FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY;
			return 1;
		}
	}
	if (!copy_utf8_valid(name, name_length)) {
		context->error = FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY;
		return 1;
	}
	if (kind == FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE) {
		context->error = FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK;
		return 1;
	}
	if (kind == FUN_PACKAGE_ENTRY_OTHER) {
		context->error = FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY;
		return 1;
	}
	if (kind != FUN_PACKAGE_ENTRY_REGULAR_FILE &&
		kind != FUN_PACKAGE_ENTRY_DIRECTORY) {
		context->error = FUN_PACKAGE_COPY_ERR_IO;
		return 1;
	}
	size_t source_child_length = 0;
	size_t destination_child_length = 0;
	FunPackageCopyError error = fun_package_compose_child(
		context->source_child, &source_child_length, context->source_parent,
		context->source_parent_length, name, name_length);
	if (error != FUN_PACKAGE_COPY_OK) {
		context->error = error;
		return 1;
	}
	error = fun_package_compose_child(context->destination_child,
									  &destination_child_length,
									  context->destination_parent,
									  context->destination_parent_length, name,
									  name_length);
	if (error != FUN_PACKAGE_COPY_OK) {
		context->error = error;
		return 1;
	}
	error = fun_package_validate_path(context->ops, context->source_child,
									  source_child_length);
	if (error != FUN_PACKAGE_COPY_OK) {
		context->error = error;
		return 1;
	}
	error = fun_package_validate_path(context->ops, context->destination_child,
									  destination_child_length);
	if (error != FUN_PACKAGE_COPY_OK) {
		context->error = error;
		return 1;
	}
	if (kind == FUN_PACKAGE_ENTRY_REGULAR_FILE) {
		error = context->ops->copy_file(context->source_child,
										source_child_length,
										context->destination_child,
										destination_child_length);
		if (error == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS)
			error = FUN_PACKAGE_COPY_ERR_IO;
		if (error != FUN_PACKAGE_COPY_OK) {
			context->error = error;
			return 1;
		}
		return 0;
	}
	int same = 0;
	error = context->ops->same_directory(
		context->source_child, source_child_length, context->destination_root,
		context->destination_root_length, &same);
	if (error != FUN_PACKAGE_COPY_OK) {
		context->error = error;
		return 1;
	}
	if (same) {
		context->error = FUN_PACKAGE_COPY_ERR_SOURCE_OVERLAP;
		return 1;
	}
	error = context->ops->create_directory(context->destination_child,
										   destination_child_length);
	if (error == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS)
		error = FUN_PACKAGE_COPY_ERR_IO;
	if (error != FUN_PACKAGE_COPY_OK) {
		context->error = error;
		return 1;
	}
	error = copy_stack_push(context->stack, context->source_child,
							source_child_length, context->destination_child,
							destination_child_length);
	if (error != FUN_PACKAGE_COPY_OK) {
		context->error = error;
		return 1;
	}
	return 0;
}

FunPackageCopyError fun_package_copy_tree_with_ops(const FunPackageOps *ops,
												   const char *source,
												   size_t source_length,
												   const char *destination,
												   size_t destination_length)
{
	if (ops == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	if (source == NULL || destination == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	FunPackageCopyError error =
		fun_package_validate_path(ops, source, source_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = fun_package_validate_path(ops, destination, destination_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	FunPackageEntryKind source_kind = FUN_PACKAGE_ENTRY_MISSING;
	error = ops->source_kind(source, source_length, &source_kind);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = copy_map_source_kind(source_kind);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	FunPackageEntryKind destination_kind = FUN_PACKAGE_ENTRY_MISSING;
	error = ops->entry_kind(destination, destination_length, &destination_kind);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	if (destination_kind != FUN_PACKAGE_ENTRY_MISSING)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	error = ops->create_directory(destination, destination_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;

	CopyStack stack;
	stack.frames = NULL;
	stack.count = 0;
	stack.capacity = 0;
	error = copy_stack_push(&stack, source, source_length, destination,
							destination_length);
	if (error != FUN_PACKAGE_COPY_OK) {
		copy_stack_free(&stack);
		FunPackageCopyError cleanup =
			ops->remove_tree(destination, destination_length);
		if (cleanup != FUN_PACKAGE_COPY_OK)
			return FUN_PACKAGE_COPY_ERR_IO;
		return error;
	}

	FunPackageCopyError work_error = FUN_PACKAGE_COPY_OK;
	CopyListingContext context;
	context.ops = ops;
	context.destination_root = destination;
	context.destination_root_length = destination_length;
	context.stack = &stack;
	context.error = FUN_PACKAGE_COPY_OK;
	while (stack.count > 0) {
		stack.count--;
		CopyFrame *top = &stack.frames[stack.count];
		char frame_source[FUN_PACKAGE_PATH_MAX_BYTES];
		char frame_destination[FUN_PACKAGE_PATH_MAX_BYTES];
		size_t frame_source_length = top->source_length;
		size_t frame_destination_length = top->destination_length;
		for (size_t i = 0; i < frame_source_length; i++)
			frame_source[i] = top->source[i];
		frame_source[frame_source_length] = '\0';
		for (size_t i = 0; i < frame_destination_length; i++)
			frame_destination[i] = top->destination[i];
		frame_destination[frame_destination_length] = '\0';
		context.source_parent = frame_source;
		context.source_parent_length = frame_source_length;
		context.destination_parent = frame_destination;
		context.destination_parent_length = frame_destination_length;
		context.error = FUN_PACKAGE_COPY_OK;
		FunPackageCopyError list_error = ops->list_directory(
			frame_source, frame_source_length, copy_list_entry, &context);
		if (context.error != FUN_PACKAGE_COPY_OK) {
			work_error = context.error;
			break;
		}
		if (list_error != FUN_PACKAGE_COPY_OK) {
			work_error = list_error;
			break;
		}
	}
	copy_stack_free(&stack);
	if (work_error != FUN_PACKAGE_COPY_OK) {
		FunPackageCopyError cleanup =
			ops->remove_tree(destination, destination_length);
		if (cleanup != FUN_PACKAGE_COPY_OK)
			return FUN_PACKAGE_COPY_ERR_IO;
		return work_error;
	}
	return FUN_PACKAGE_COPY_OK;
}

/* ─── Staged installation and swap ───────────────────────────────── */

FunPackageCopyError fun_package_cleanup_vendor(const FunPackageOps *ops,
											   int vendor_created,
											   const char *vendor,
											   size_t vendor_length,
											   FunPackageCopyError result)
{
	if (!vendor_created)
		return result;
	FunPackageCopyError removal =
		ops->remove_empty_directory(vendor, vendor_length);
	if (removal != FUN_PACKAGE_COPY_OK &&
		removal != FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID)
		return FUN_PACKAGE_COPY_ERR_IO;
	return result;
}

FunPackageCopyError
fun_package_swap_staged(const FunPackageOps *ops, const char *vendor,
						size_t vendor_length, const char *name,
						const char *staging, size_t staging_length)
{
	if (ops == NULL || vendor == NULL || name == NULL || staging == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	FunPackageCopyError error =
		fun_package_validate_path(ops, vendor, vendor_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = fun_package_validate_path(ops, staging, staging_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	size_t name_length = 0;
	error = fun_package_validate_name(name, &name_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	char hash_hex[16];
	fun_package_name_hash_hex(name, name_length, hash_hex);

	char destination[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t destination_length = 0;
	error = fun_package_compose_child(destination, &destination_length, vendor,
									  vendor_length, name, name_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = fun_package_validate_path(ops, destination, destination_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	for (unsigned index = 0; index < FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS;
		 index++) {
		char backup[FUN_PACKAGE_PATH_MAX_BYTES];
		size_t backup_length = 0;
		error = fun_package_compose_candidate(backup, &backup_length, vendor,
											  vendor_length, ".fun-backup-", 12,
											  hash_hex, index);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		error = fun_package_validate_path(ops, backup, backup_length);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
	}

	FunPackageEntryKind destination_kind = FUN_PACKAGE_ENTRY_MISSING;
	error = ops->entry_kind(destination, destination_length, &destination_kind);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	if (destination_kind != FUN_PACKAGE_ENTRY_MISSING &&
		destination_kind != FUN_PACKAGE_ENTRY_DIRECTORY)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;

	if (destination_kind == FUN_PACKAGE_ENTRY_MISSING) {
		FunPackageCopyError rename_error = ops->rename_path(
			staging, staging_length, destination, destination_length);
		if (rename_error == FUN_PACKAGE_COPY_OK)
			return FUN_PACKAGE_COPY_OK;
		FunPackageCopyError cleanup = ops->remove_tree(staging, staging_length);
		if (cleanup != FUN_PACKAGE_COPY_OK)
			return FUN_PACKAGE_COPY_ERR_IO;
		if (rename_error == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS)
			return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
		return FUN_PACKAGE_COPY_ERR_IO;
	}

	char backup_path[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t backup_length = 0;
	int backup_selected = 0;
	FunPackageCopyError selection_error = FUN_PACKAGE_COPY_OK;
	for (unsigned index = 0; index < FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS;
		 index++) {
		FunPackageCopyError compose = fun_package_compose_candidate(
			backup_path, &backup_length, vendor, vendor_length, ".fun-backup-",
			12, hash_hex, index);
		if (compose != FUN_PACKAGE_COPY_OK) {
			selection_error = compose;
			break;
		}
		FunPackageEntryKind backup_kind = FUN_PACKAGE_ENTRY_MISSING;
		FunPackageCopyError kind_error =
			ops->entry_kind(backup_path, backup_length, &backup_kind);
		if (kind_error != FUN_PACKAGE_COPY_OK) {
			selection_error = kind_error;
			break;
		}
		if (backup_kind != FUN_PACKAGE_ENTRY_MISSING)
			continue;
		FunPackageCopyError move_error = ops->rename_path(
			destination, destination_length, backup_path, backup_length);
		if (move_error == FUN_PACKAGE_COPY_OK) {
			backup_selected = 1;
			break;
		}
		if (move_error == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS)
			continue;
		selection_error = FUN_PACKAGE_COPY_ERR_IO;
		break;
	}
	if (!backup_selected) {
		FunPackageCopyError result = selection_error != FUN_PACKAGE_COPY_OK ?
										 selection_error :
										 FUN_PACKAGE_COPY_ERR_IO;
		FunPackageCopyError cleanup = ops->remove_tree(staging, staging_length);
		if (cleanup != FUN_PACKAGE_COPY_OK)
			return FUN_PACKAGE_COPY_ERR_IO;
		return result;
	}

	FunPackageCopyError swap_error = ops->rename_path(
		staging, staging_length, destination, destination_length);
	if (swap_error == FUN_PACKAGE_COPY_OK) {
		(void)ops->remove_tree(backup_path, backup_length);
		return FUN_PACKAGE_COPY_OK;
	}
	FunPackageCopyError rollback_error = ops->rename_path(
		backup_path, backup_length, destination, destination_length);
	if (rollback_error == FUN_PACKAGE_COPY_OK) {
		(void)ops->remove_tree(staging, staging_length);
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	(void)ops->remove_tree(staging, staging_length);
	return FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED;
}

FunPackageCopyError fun_package_validate_install_paths(
	const FunPackageOps *ops, const char *vendor, size_t vendor_length,
	const char *name, char *destination_out, size_t *destination_length_out,
	char hash_hex_out[16])
{
	if (ops == NULL || vendor == NULL || name == NULL ||
		destination_out == NULL || destination_length_out == NULL ||
		hash_hex_out == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	size_t name_length = 0;
	FunPackageCopyError error = fun_package_validate_name(name, &name_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = fun_package_validate_path(ops, vendor, vendor_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	fun_package_name_hash_hex(name, name_length, hash_hex_out);
	size_t destination_length = 0;
	error = fun_package_compose_child(destination_out, &destination_length,
									  vendor, vendor_length, name, name_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = fun_package_validate_path(ops, destination_out, destination_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	for (unsigned index = 0; index < FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS;
		 index++) {
		char candidate[FUN_PACKAGE_PATH_MAX_BYTES];
		size_t candidate_length = 0;
		error = fun_package_compose_candidate(candidate, &candidate_length,
											  vendor, vendor_length,
											  ".fun-stage-", 11, hash_hex_out,
											  index);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		error = fun_package_validate_path(ops, candidate, candidate_length);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		error = fun_package_compose_candidate(candidate, &candidate_length,
											  vendor, vendor_length,
											  ".fun-backup-", 12, hash_hex_out,
											  index);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		error = fun_package_validate_path(ops, candidate, candidate_length);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
	}
	*destination_length_out = destination_length;
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError fun_package_entry_kind(const FunPackageOps *ops,
										   const char *path, size_t length,
										   FunPackageEntryKind *out)
{
	if (ops == NULL || path == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	if (ops->entry_kind == NULL)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	return ops->entry_kind(path, length, out);
}

FunPackageCopyError fun_package_list_directory(const FunPackageOps *ops,
											   const char *path, size_t length,
											   FunPackageListCallback callback,
											   void *context)
{
	if (ops == NULL || path == NULL || callback == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	if (ops->list_directory == NULL)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	return ops->list_directory(path, length, callback, context);
}

FunPackageCopyError fun_package_check_vendor_destination(
	const FunPackageOps *ops, const char *vendor, size_t vendor_length,
	const char *destination, size_t destination_length,
	FunPackageEntryKind *vendor_kind_out)
{
	if (ops == NULL || vendor == NULL || destination == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	FunPackageEntryKind vendor_kind = FUN_PACKAGE_ENTRY_MISSING;
	FunPackageCopyError error =
		fun_package_entry_kind(ops, vendor, vendor_length, &vendor_kind);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	if (vendor_kind != FUN_PACKAGE_ENTRY_MISSING &&
		vendor_kind != FUN_PACKAGE_ENTRY_DIRECTORY)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
	FunPackageEntryKind destination_kind = FUN_PACKAGE_ENTRY_MISSING;
	error = fun_package_entry_kind(ops, destination, destination_length,
								   &destination_kind);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	if (destination_kind != FUN_PACKAGE_ENTRY_MISSING &&
		destination_kind != FUN_PACKAGE_ENTRY_DIRECTORY)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
	if (vendor_kind_out != NULL)
		*vendor_kind_out = vendor_kind;
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError fun_package_ensure_vendor(const FunPackageOps *ops,
											  const char *vendor,
											  size_t vendor_length,
											  FunPackageEntryKind vendor_kind,
											  int *vendor_created_out)
{
	if (ops == NULL || vendor == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	if (vendor_created_out != NULL)
		*vendor_created_out = 0;
	if (vendor_kind == FUN_PACKAGE_ENTRY_DIRECTORY)
		return FUN_PACKAGE_COPY_OK;
	if (vendor_kind != FUN_PACKAGE_ENTRY_MISSING)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
	if (ops->create_directory == NULL)
		return FUN_PACKAGE_COPY_ERR_IO;
	FunPackageCopyError creation = ops->create_directory(vendor, vendor_length);
	if (creation == FUN_PACKAGE_COPY_OK) {
		if (vendor_created_out != NULL)
			*vendor_created_out = 1;
		return FUN_PACKAGE_COPY_OK;
	}
	if (creation == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS) {
		FunPackageEntryKind recheck = FUN_PACKAGE_ENTRY_MISSING;
		FunPackageCopyError recheck_error =
			fun_package_entry_kind(ops, vendor, vendor_length, &recheck);
		if (recheck_error != FUN_PACKAGE_COPY_OK ||
			recheck != FUN_PACKAGE_ENTRY_DIRECTORY)
			return FUN_PACKAGE_COPY_ERR_IO;
		return FUN_PACKAGE_COPY_OK;
	}
	return FUN_PACKAGE_COPY_ERR_IO;
}

FunPackageCopyError fun_package_select_staging_candidate(
	const FunPackageOps *ops, const char *vendor, size_t vendor_length,
	const char hash_hex[16], FunPackageCandidatePopulator populate,
	void *context, char *staging_path, size_t *staging_length)
{
	if (ops == NULL || vendor == NULL || hash_hex == NULL || populate == NULL ||
		staging_path == NULL || staging_length == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	for (unsigned index = 0; index < FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS;
		 index++) {
		char candidate[FUN_PACKAGE_PATH_MAX_BYTES];
		size_t candidate_length = 0;
		FunPackageCopyError error = fun_package_compose_candidate(
			candidate, &candidate_length, vendor, vendor_length, ".fun-stage-",
			11, hash_hex, index);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		error = fun_package_validate_path(ops, candidate, candidate_length);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		FunPackageEntryKind candidate_kind = FUN_PACKAGE_ENTRY_MISSING;
		error = fun_package_entry_kind(ops, candidate, candidate_length,
									   &candidate_kind);
		if (error != FUN_PACKAGE_COPY_OK)
			return error;
		if (candidate_kind != FUN_PACKAGE_ENTRY_MISSING)
			continue;
		error = populate(ops, candidate, candidate_length, context);
		if (error == FUN_PACKAGE_COPY_OK) {
			for (size_t i = 0; i < candidate_length; i++)
				staging_path[i] = candidate[i];
			staging_path[candidate_length] = '\0';
			*staging_length = candidate_length;
			return FUN_PACKAGE_COPY_OK;
		}
		if (error == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS)
			continue;
		return error;
	}
	return FUN_PACKAGE_COPY_ERR_IO;
}

static FunPackageCopyError
copy_create_staging_candidate(const FunPackageOps *ops, const char *candidate,
							  size_t candidate_length, void *context)
{
	(void)context;
	FunPackageCopyError creation =
		ops->create_directory(candidate, candidate_length);
	if (creation == FUN_PACKAGE_COPY_OK ||
		creation == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS)
		return creation;
	return FUN_PACKAGE_COPY_ERR_IO;
}

FunPackageCopyError
fun_package_create_staging(const FunPackageOps *ops, const char *vendor,
						   size_t vendor_length, const char hash_hex[16],
						   char *staging_path, size_t *staging_length)
{
	if (ops == NULL || vendor == NULL || hash_hex == NULL ||
		staging_path == NULL || staging_length == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	if (ops->create_directory == NULL)
		return FUN_PACKAGE_COPY_ERR_IO;
	return fun_package_select_staging_candidate(
		ops, vendor, vendor_length, hash_hex, copy_create_staging_candidate,
		NULL, staging_path, staging_length);
}

typedef struct {
	const char *raw_source;
	size_t raw_length;
} CopyStagingPopulatorContext;

static FunPackageCopyError copy_staging_candidate(const FunPackageOps *ops,
												  const char *candidate,
												  size_t candidate_length,
												  void *raw_context)
{
	CopyStagingPopulatorContext *context =
		(CopyStagingPopulatorContext *)raw_context;
	FunPackageCopyError copy_error = fun_package_copy_tree_with_ops(
		ops, context->raw_source, context->raw_length, candidate,
		candidate_length);
	if (copy_error == FUN_PACKAGE_COPY_OK ||
		copy_error == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS)
		return copy_error;
	FunPackageCopyError removal = ops->remove_tree(candidate, candidate_length);
	return removal != FUN_PACKAGE_COPY_OK ? FUN_PACKAGE_COPY_ERR_IO :
											copy_error;
}

FunPackageCopyError fun_package_install_file_at(const FunDepSpec *spec,
												const char *name,
												const char *vendor,
												size_t vendor_length,
												const FunPackageOps *ops)
{
	if (ops == NULL || vendor == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	if (spec == NULL || name == NULL)
		return FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
	if (spec->transport != FUN_DEP_SPEC_TRANSPORT_FILE ||
		spec->scheme != FUN_DEP_SPEC_SCHEME_FILE)
		return FUN_PACKAGE_COPY_ERR_UNSUPPORTED_TRANSPORT;
	if (spec->source == NULL || spec->source_length < 7)
		return FUN_PACKAGE_COPY_ERR_INVALID_SPEC;
	if (!(spec->source[0] == 'f' && spec->source[1] == 'i' &&
		  spec->source[2] == 'l' && spec->source[3] == 'e' &&
		  spec->source[4] == ':' && spec->source[5] == '/' &&
		  spec->source[6] == '/'))
		return FUN_PACKAGE_COPY_ERR_INVALID_SPEC;
	size_t raw_length = spec->source_length - 7;
	if (raw_length == 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_SPEC;
	const char *raw_source = spec->source + 7;
	FunPackageCopyError error =
		fun_package_validate_path(ops, raw_source, raw_length);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;

	char hash_hex[16];
	char destination[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t destination_length = 0;
	error = fun_package_validate_install_paths(ops, vendor, vendor_length, name,
											   destination, &destination_length,
											   hash_hex);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;

	FunPackageEntryKind source_kind = FUN_PACKAGE_ENTRY_MISSING;
	error = ops->source_kind(raw_source, raw_length, &source_kind);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = copy_map_source_kind(source_kind);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;

	FunPackageEntryKind vendor_kind = FUN_PACKAGE_ENTRY_MISSING;
	error = fun_package_check_vendor_destination(ops, vendor, vendor_length,
												 destination,
												 destination_length,
												 &vendor_kind);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;

	int vendor_created = 0;
	error = fun_package_ensure_vendor(ops, vendor, vendor_length, vendor_kind,
									  &vendor_created);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;

	char staging_path[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t staging_length = 0;
	CopyStagingPopulatorContext populator_context;
	populator_context.raw_source = raw_source;
	populator_context.raw_length = raw_length;
	FunPackageCopyError staging_error = fun_package_select_staging_candidate(
		ops, vendor, vendor_length, hash_hex, copy_staging_candidate,
		&populator_context, staging_path, &staging_length);
	if (staging_error != FUN_PACKAGE_COPY_OK) {
		FunPackageCopyError result = fun_package_cleanup_vendor(
			ops, vendor_created, vendor, vendor_length, staging_error);
		return result;
	}

	FunPackageEntryKind revalidation = FUN_PACKAGE_ENTRY_MISSING;
	error = fun_package_entry_kind(ops, destination, destination_length,
								   &revalidation);
	if (error != FUN_PACKAGE_COPY_OK) {
		FunPackageCopyError removal =
			ops->remove_tree(staging_path, staging_length);
		FunPackageCopyError result =
			removal != FUN_PACKAGE_COPY_OK ? FUN_PACKAGE_COPY_ERR_IO : error;
		return fun_package_cleanup_vendor(ops, vendor_created, vendor,
										  vendor_length, result);
	}
	if (revalidation != FUN_PACKAGE_ENTRY_MISSING &&
		revalidation != FUN_PACKAGE_ENTRY_DIRECTORY) {
		FunPackageCopyError removal =
			ops->remove_tree(staging_path, staging_length);
		FunPackageCopyError result =
			removal != FUN_PACKAGE_COPY_OK ?
				FUN_PACKAGE_COPY_ERR_IO :
				FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
		return fun_package_cleanup_vendor(ops, vendor_created, vendor,
										  vendor_length, result);
	}

	FunPackageCopyError swap_error = fun_package_swap_staged(
		ops, vendor, vendor_length, name, staging_path, staging_length);
	if (swap_error != FUN_PACKAGE_COPY_OK) {
		FunPackageCopyError removal =
			ops->remove_tree(staging_path, staging_length);
		if (swap_error != FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED &&
			removal != FUN_PACKAGE_COPY_OK)
			swap_error = FUN_PACKAGE_COPY_ERR_IO;
		swap_error = fun_package_cleanup_vendor(ops, vendor_created, vendor,
												vendor_length, swap_error);
	}
	return swap_error;
}

/* ─── Public wrappers ────────────────────────────────────────────── */

FunPackageCopyError fun_package_copy_tree(const char *source,
										  size_t source_length,
										  const char *destination,
										  size_t destination_length)
{
	return fun_package_copy_tree_with_ops(fun_package_default_ops(), source,
										  source_length, destination,
										  destination_length);
}

FunPackageCopyError fun_package_install_file(const FunDepSpec *spec,
											 const char *name)
{
	return fun_package_install_file_at(spec, name, "vendor", 6,
									   fun_package_default_ops());
}

/* ─── Error messages ─────────────────────────────────────────────── */

const char *fun_package_copy_error_message(FunPackageCopyError error)
{
	switch (error) {
	case FUN_PACKAGE_COPY_OK:
		return "Package copy operation succeeded";
	case FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT:
		return "Package copy argument is null";
	case FUN_PACKAGE_COPY_ERR_INVALID_PATH:
		return "Package copy path is invalid";
	case FUN_PACKAGE_COPY_ERR_INVALID_NAME:
		return "Dependency name is invalid";
	case FUN_PACKAGE_COPY_ERR_INVALID_SPEC:
		return "Dependency specification is malformed";
	case FUN_PACKAGE_COPY_ERR_UNSUPPORTED_TRANSPORT:
		return "Dependency transport is not file";
	case FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND:
		return "Package copy source was not found";
	case FUN_PACKAGE_COPY_ERR_SOURCE_NOT_DIRECTORY:
		return "Package copy source is not a directory";
	case FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK:
		return "Package copy source contains a symlink or reparse point";
	case FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY:
		return "Package copy source contains an unsupported entry";
	case FUN_PACKAGE_COPY_ERR_SOURCE_OVERLAP:
		return "Package copy destination overlaps the source tree";
	case FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG:
		return "Package copy path exceeds the size limit";
	case FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS:
		return "Package copy destination already exists";
	case FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID:
		return "Package copy destination is not a valid directory";
	case FUN_PACKAGE_COPY_ERR_IO:
		return "Package copy input/output operation failed";
	case FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY:
		return "Package copy memory allocation failed";
	case FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED:
		return "Package copy rollback failed after swapping destination";
	}
	return "Unknown package copy error";
}
