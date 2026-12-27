#ifndef LIBRARY_CONFIG_INI_PLATFORM_H
#define LIBRARY_CONFIG_INI_PLATFORM_H

#include <stdint.h>

#include "fundamental/error/error.h"
#include "fundamental/file/file.h"

/*
 * Internal portable INI change-stamp wrapper.
 *
 * Declares the platform-neutral stamp captured from an open INI file handle
 * (size, modification time and change time) and the wrapper implemented by
 * arch/config/<platform>/iniReplace.c. It is internal (not under include/) and
 * needs no build-script entry; all scripts that compile src/config/config.c
 * also compile arch/config/<platform>/iniReplace.c and
 * arch/file/<platform>/fileHandle.c.
 */
typedef struct {
	uint64_t size;
	uint64_t mtime_sec;
	uint64_t mtime_nsec;
	uint64_t ctime_sec;
	uint64_t ctime_nsec;
} ConfigIniChangeStamp;

ErrorResult fun_platform_ini_change_stamp(FileHandle *handle,
										  ConfigIniChangeStamp *out);

#endif /* LIBRARY_CONFIG_INI_PLATFORM_H */
