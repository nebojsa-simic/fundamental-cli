#ifndef LIBRARY_CONFIG_INI_WRITER_H
#define LIBRARY_CONFIG_INI_WRITER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fundamental/config/config.h"
#include "fundamental/error/error.h"
#include "fundamental/file/file.h"
#include "fundamental/memory/memory.h"

/*
 * Internal streaming/atomic INI writer contract.
 *
 * This header is internal to the library and tests; it is deliberately not
 * under include/ (there is no public writer or filesystem replace API).
 *
 * Error contract:
 * - Platform ops (source_info, read_source, create_temp, write_temp,
 *   flush_temp, apply_metadata, close_temp, validate_target, replace_target)
 *   return platform/file ErrorResult codes, never config codes. Missing paths
 *   are ERROR_CODE_FILE_NOT_FOUND, symbolic links ERROR_CODE_PATH_INVALID,
 *   non-regular targets ERROR_CODE_FILE_NOT_REGULAR, access failures
 *   ERROR_CODE_PERMISSION_DENIED, closed/broken native handles
 *   ERROR_CODE_FILE_NOT_OPEN, and unclassified I/O ERROR_CODE_FILE_IO_FAILED.
 * - fun_ini_writer_map_error() applies ONLY to those platform-op results:
 *   ERROR_CODE_NO_ERROR stays success; ERROR_CODE_FILE_NOT_FOUND and
 *   ERROR_CODE_PATH_INVALID become ERROR_CODE_CONFIG_INI_NOT_FOUND; every
 *   other platform/file error (including ERROR_CODE_FILE_NOT_REGULAR,
 *   ERROR_CODE_PERMISSION_DENIED, ERROR_CODE_FILE_IO_FAILED,
 *   ERROR_CODE_FILE_NOT_OPEN, ERROR_CODE_FILE_INVALID_ARGUMENT,
 *   ERROR_CODE_PATH_TOO_LONG and ERROR_CODE_FILE_EOF) becomes
 *   ERROR_CODE_CONFIG_INI_WRITE_FAILED. Defensively, handing it
 *   ERROR_CODE_CONFIG_INI_NOT_FOUND, ERROR_CODE_CONFIG_PARSE_ERROR,
 *   ERROR_CODE_NULL_POINTER, ERROR_CODE_MEMORY_ALLOCATION_FAILED or
 *   ERROR_CODE_MEMORY_OPERATION_FAILED returns that result unchanged.
 * - Request validation, config->ini_path_valid checks, allocate/deallocate
 *   results and writer-created errors never go through the mapper and are
 *   returned unchanged.
 *
 * Tests may copy the default ops table returned by
 * fun_ini_platform_default_ops() and override any callback pointer.
 */

typedef struct {
	uint64_t dev; /* Linux st_dev */
	uint64_t ino; /* Linux st_ino */
	uint32_t volume_serial; /* Windows */
	uint64_t file_index; /* Windows */
	uint32_t mode; /* Linux st_mode & 07777 */
	uint32_t uid; /* Linux */
	uint32_t gid; /* Linux */
	bool has_posix_metadata;
} FunIniSourceInfo;

typedef struct {
	char path[CONFIG_INI_PATH_MAX];
	intptr_t native; /* fd or HANDLE while open */
	bool open;
	bool created;
} FunIniTemp;

typedef enum {
	FUN_INI_DIR_SYNC_OK = 0,
	FUN_INI_DIR_SYNC_UNSUPPORTED,
	FUN_INI_DIR_SYNC_FAILED,
} FunIniDirSyncStatus;

typedef struct {
	void *context;
	ErrorResult (*source_info)(FileHandle *source, void *context,
							   FunIniSourceInfo *out);
	ErrorResult (*read_source)(FileHandle *source, uint64_t offset, void *dest,
							   size_t cap, size_t *got, void *context);
	ErrorResult (*create_temp)(FileHandle *source, const char *target_path,
							   void *context, FunIniTemp *out);
	ErrorResult (*write_temp)(FunIniTemp *temp, const void *data, size_t len,
							  void *context);
	ErrorResult (*flush_temp)(FunIniTemp *temp, void *context);
	ErrorResult (*apply_metadata)(FunIniTemp *temp,
								  const FunIniSourceInfo *source,
								  void *context);
	ErrorResult (*close_temp)(FunIniTemp *temp, void *context);
	ErrorResult (*validate_target)(const char *target_path,
								   const FunIniSourceInfo *source,
								   void *context);
	ErrorResult (*replace_target)(FunIniTemp *temp, const char *target_path,
								  void *context);
	FunIniDirSyncStatus (*sync_directory)(const char *target_path,
										  void *context);
	void (*remove_temp)(FunIniTemp *temp, void *context);
	MemoryResult (*allocate)(size_t size, void *context);
	void (*deallocate)(Memory memory, void *context);
#ifdef FUN_INI_TEST_SEAMS
	/* Test-only hook invoked after validation and before replacement. */
	void (*on_before_replace)(const FunIniTemp *temp, const char *target_path,
							  void *context);
#endif
} FunIniWriterOps;

/* Per-platform default operations (arch/config/<platform>/iniReplace.c). */
const FunIniWriterOps *fun_ini_platform_default_ops(void);

/*
 * Persist one key/value pair using the supplied ops table. Returns
 * boolResult.value == true when one or more matching lines existed (including
 * an all-equal no-op), false when a line was appended.
 */
boolResult fun_config_set_ini_with_ops(Config *config, String key, String value,
									   const FunIniWriterOps *ops);

/*
 * Remove every line matching key using the supplied ops table. Returns
 * boolResult.value == true when at least one line was removed, false when no
 * line matched (no-op without creating a temporary file). Error mapping and
 * orchestration match fun_config_set_ini_with_ops().
 */
boolResult fun_config_remove_ini_with_ops(Config *config, String key,
										  const FunIniWriterOps *ops);

/* Key dialect rules shared by set_ini and remove_ini (NULL -> NULL_POINTER). */
ErrorResult fun_ini_writer_validate_key(const char *key);

/* Single owner of request validation (key/value dialect rules). */
ErrorResult fun_ini_writer_validate_request(const char *key, const char *value);

/* Single owner of platform/file error to config error mapping. */
ErrorResult fun_ini_writer_map_error(ErrorResult error);

#endif /* LIBRARY_CONFIG_INI_WRITER_H */
