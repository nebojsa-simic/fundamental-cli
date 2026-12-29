#include "fundamental/archive/archive.h"

#include "fundamental/async/async.h"
#include "fundamental/file/file.h"
#include "fundamental/filesystem/filesystem.h"
#include "fundamental/filesystem/path.h"

static ErrorResult copy_view(StringWithLength view, char *output,
							 size_t output_size)
{
	if (view.length >= output_size)
		return ERROR_RESULT_BUFFER_TOO_SMALL;

	for (size_t i = 0; i < view.length; i++)
		output[i] = view.data[i];
	output[view.length] = '\0';

	return ERROR_RESULT_NO_ERROR;
}

static ErrorResult build_full_path(String target, const char *relative,
								   char *output, size_t output_size)
{
	const char *base = (target != NULL && target[0] != '\0') ? target : ".";
	char separator[2] = { fun_path_separator(), '\0' };
	char joined[FUN_ARCHIVE_PATH_CAPACITY];

	voidResult first = fun_string_join(base, separator, joined, sizeof(joined));
	if (fun_error_is_error(first.error))
		return first.error;

	voidResult second = fun_string_join(joined, relative, output, output_size);
	if (fun_error_is_error(second.error))
		return second.error;

	return ERROR_RESULT_NO_ERROR;
}

static int path_is_unsafe(const char *path)
{
	if (path == NULL || path[0] == '\0')
		return 0;

	if (path[0] == '/' || path[0] == '\\')
		return 1;

	if (path[1] == ':')
		return 1;

	const char *cursor = path;
	while (*cursor != '\0') {
		while (*cursor == '/' || *cursor == '\\')
			cursor++;
		if (*cursor == '\0')
			break;

		const char *component = cursor;
		while (*cursor != '\0' && *cursor != '/' && *cursor != '\\')
			cursor++;

		if (cursor - component == 2 && component[0] == '.' &&
			component[1] == '.')
			return 1;
	}

	return 0;
}

static ErrorResult make_path(char *buffer, const char *text, Path *path,
							 const char **components)
{
	for (size_t i = 0; i <= FUN_ARCHIVE_PATH_CAPACITY; i++) {
		if (i == FUN_ARCHIVE_PATH_CAPACITY)
			return ERROR_RESULT_BUFFER_TOO_SMALL;
		buffer[i] = text[i];
		if (text[i] == '\0')
			break;
	}

	*path = (Path){ .components = components,
					.count = 0,
					.is_absolute = false,
					.capacity = FUN_PATH_MAX_COMPONENTS,
					.root = NULL };
	return fun_path_from_string(buffer, path);
}

static ErrorResult ensure_directory(const char *path)
{
	char mutable[FUN_ARCHIVE_PATH_CAPACITY];
	const char *components[FUN_PATH_MAX_COMPONENTS];
	_Static_assert(sizeof(components) / sizeof(components[0]) ==
					   FUN_PATH_MAX_COMPONENTS,
				   "components must match FUN_PATH_MAX_COMPONENTS");
	Path directory;

	ErrorResult parsed = make_path(mutable, path, &directory, components);
	if (fun_error_is_error(parsed))
		return parsed;

	return fun_filesystem_create_directory(directory);
}

static ErrorResult ensure_parent_directory(const char *path)
{
	char mutable[FUN_ARCHIVE_PATH_CAPACITY];
	const char *components[FUN_PATH_MAX_COMPONENTS];
	_Static_assert(sizeof(components) / sizeof(components[0]) ==
					   FUN_PATH_MAX_COMPONENTS,
				   "components must match FUN_PATH_MAX_COMPONENTS");
	Path full;

	ErrorResult parsed = make_path(mutable, path, &full, components);
	if (fun_error_is_error(parsed))
		return parsed;

	const char *parent_components[FUN_PATH_MAX_COMPONENTS];
	_Static_assert(sizeof(parent_components) / sizeof(parent_components[0]) ==
					   FUN_PATH_MAX_COMPONENTS,
				   "parent_components must match FUN_PATH_MAX_COMPONENTS");
	Path parent = { .components = parent_components,
					.count = 0,
					.is_absolute = false,
					.capacity = FUN_PATH_MAX_COMPONENTS,
					.root = NULL };
	Path *parent_ptr = &parent;

	ErrorResult parent_result = fun_path_get_parent(full, parent_ptr);
	if (fun_error_is_error(parent_result))
		return parent_result;

	if (parent.count == 0)
		return ERROR_RESULT_NO_ERROR;

	return fun_filesystem_create_directory(parent);
}

static ErrorResult create_empty_file(const char *path)
{
	char mutable[FUN_ARCHIVE_PATH_CAPACITY];
	const char *components[FUN_PATH_MAX_COMPONENTS];
	_Static_assert(sizeof(components) / sizeof(components[0]) ==
					   FUN_PATH_MAX_COMPONENTS,
				   "components must match FUN_PATH_MAX_COMPONENTS");
	Path file;

	ErrorResult parsed = make_path(mutable, path, &file, components);
	if (fun_error_is_error(parsed))
		return parsed;

	return fun_filesystem_create_file(file);
}

static ErrorResult write_file(const char *path, const uint8_t *data,
							  size_t size)
{
	AsyncResult result = fun_write_memory_to_file((Write){
		.file_path = path,
		.input = (Memory)data,
		.bytes_to_write = size,
		.offset = 0,
	});
	fun_async_await(&result, -1);

	if (fun_error_is_error(result.error))
		return ERROR_RESULT_ARCHIVE_WRITE_FAILED;

	return ERROR_RESULT_NO_ERROR;
}

ErrorResult fun_archive_extract(FunArchiveReader *reader,
								const FunArchiveExtractOptions *options,
								FunArchiveStats *stats)
{
	if (reader == NULL || reader->vtable == NULL ||
		reader->vtable->next == NULL || options == NULL)
		return ERROR_RESULT_NULL_POINTER;

	FunArchiveStats local = { 0, 0, 0, 0 };
	FunArchiveStats *counters = stats != NULL ? stats : &local;
	*counters = (FunArchiveStats){ 0, 0, 0, 0 };

	for (;;) {
		FunArchiveEntry entry;
		boolResult next = reader->vtable->next(reader->state, &entry);
		if (fun_error_is_error(next.error))
			return next.error;
		if (!next.value)
			break;

		StringWithLength selected = (entry.alternate_name.data != NULL &&
									 entry.alternate_name.length > 0) ?
										entry.alternate_name :
										entry.name;

		char mapped[FUN_ARCHIVE_PATH_CAPACITY];
		if (options->map_path != NULL) {
			ErrorResult mapped_result =
				options->map_path(entry.alternate_name, entry.name, mapped,
								  sizeof(mapped), options->map_context);
			if (fun_error_is_error(mapped_result))
				return mapped_result;
		} else {
			ErrorResult copy_result =
				copy_view(selected, mapped, sizeof(mapped));
			if (fun_error_is_error(copy_result))
				return copy_result;
		}

		size_t mapped_length = fun_string_length(mapped);
		if (mapped_length == 0) {
			counters->entries_skipped++;
			continue;
		}

		StringWithLength view = { .length = mapped_length, .data = mapped };
		if (options->filter != NULL &&
			!options->filter(view, options->filter_context)) {
			counters->entries_skipped++;
			continue;
		}

		if (entry.type != FUN_ARCHIVE_ENTRY_FILE &&
			entry.type != FUN_ARCHIVE_ENTRY_DIRECTORY) {
			counters->entries_skipped++;
			continue;
		}

		if (path_is_unsafe(mapped))
			return ERROR_RESULT_ARCHIVE_PATH_UNSAFE;

		char full[FUN_ARCHIVE_PATH_CAPACITY];
		ErrorResult full_result = build_full_path(options->target_directory,
												  mapped, full, sizeof(full));
		if (fun_error_is_error(full_result))
			return full_result;

		if (entry.type == FUN_ARCHIVE_ENTRY_DIRECTORY) {
			ErrorResult directory_result = ensure_directory(full);
			if (fun_error_is_error(directory_result))
				return ERROR_RESULT_ARCHIVE_WRITE_FAILED;
			counters->directories++;
			continue;
		}

		ErrorResult parent_result = ensure_parent_directory(full);
		if (fun_error_is_error(parent_result))
			return ERROR_RESULT_ARCHIVE_WRITE_FAILED;

		ErrorResult create_result = create_empty_file(full);
		if (fun_error_is_error(create_result))
			return ERROR_RESULT_ARCHIVE_WRITE_FAILED;

		if (entry.size > 0) {
			ErrorResult write_result = write_file(full, entry.data, entry.size);
			if (fun_error_is_error(write_result))
				return write_result;
		}

		counters->files++;
		counters->bytes_written += (uint64_t)entry.size;
	}

	return ERROR_RESULT_NO_ERROR;
}