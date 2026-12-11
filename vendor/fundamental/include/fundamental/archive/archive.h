#ifndef LIBRARY_ARCHIVE_H
#define LIBRARY_ARCHIVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../error/error.h"
#include "../string/string.h"

#define FUN_ARCHIVE_PATH_CAPACITY 512

typedef enum {
	FUN_ARCHIVE_ENTRY_END = 0,
	FUN_ARCHIVE_ENTRY_FILE,
	FUN_ARCHIVE_ENTRY_DIRECTORY,
	FUN_ARCHIVE_ENTRY_SYMLINK,
	FUN_ARCHIVE_ENTRY_HARDLINK,
	FUN_ARCHIVE_ENTRY_OTHER,
} FunArchiveEntryType;

typedef struct {
	StringWithLength name;
	StringWithLength alternate_name;
	FunArchiveEntryType type;
	const uint8_t *data;
	size_t size;
} FunArchiveEntry;

typedef struct {
	const uint8_t *data;
	size_t length;
	size_t offset;
	char name_scratch[FUN_ARCHIVE_PATH_CAPACITY];
	char pax_scratch[FUN_ARCHIVE_PATH_CAPACITY];
	int pax_valid;
	int pax_has_size;
	size_t pax_length;
	size_t pax_size;
} FunArchiveTarReader;

typedef struct {
	boolResult (*next)(void *state, FunArchiveEntry *entry);
} FunArchiveReaderVTable;

typedef struct {
	const FunArchiveReaderVTable *vtable;
	void *state;
} FunArchiveReader;

ErrorResult fun_archive_tar_init(FunArchiveTarReader *reader,
								 const uint8_t *data, size_t length);
boolResult fun_archive_tar_next(FunArchiveTarReader *reader,
								FunArchiveEntry *entry);
FunArchiveReader fun_archive_tar_reader(FunArchiveTarReader *reader);

typedef ErrorResult (*FunArchivePathMap)(StringWithLength alternate_name,
										 StringWithLength name,
										 OutputString output,
										 size_t output_size, void *context);

typedef bool (*FunArchivePathFilter)(StringWithLength path, void *context);

typedef struct {
	String target_directory;
	FunArchivePathMap map_path;
	void *map_context;
	FunArchivePathFilter filter;
	void *filter_context;
} FunArchiveExtractOptions;

typedef struct {
	uint64_t files;
	uint64_t directories;
	uint64_t entries_skipped;
	uint64_t bytes_written;
} FunArchiveStats;

ErrorResult fun_archive_extract(FunArchiveReader *reader,
								const FunArchiveExtractOptions *options,
								FunArchiveStats *stats);

#endif // LIBRARY_ARCHIVE_H