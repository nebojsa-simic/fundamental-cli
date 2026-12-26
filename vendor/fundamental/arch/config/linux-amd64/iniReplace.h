#ifndef LIBRARY_ARCH_CONFIG_LINUX_INI_REPLACE_H
#define LIBRARY_ARCH_CONFIG_LINUX_INI_REPLACE_H

#include <stdint.h>

#include "../../../src/config/iniWriter.h"

/*
 * Linux platform-internal test seams for the streaming INI writer.
 * Production always runs with FUN_INI_LINUX_OWNER_REAL and no capture.
 */

FunIniDirSyncStatus fun_ini_linux_classify_dir_sync(long err);

#ifdef FUN_INI_TEST_SEAMS
typedef enum {
	FUN_INI_LINUX_OWNER_REAL = 0,
	FUN_INI_LINUX_OWNER_FAIL,
	FUN_INI_LINUX_OWNER_PRESERVE,
} FunIniLinuxOwnerTestMode;

void fun_ini_linux_set_owner_test_mode(FunIniLinuxOwnerTestMode mode);
void fun_ini_linux_get_owner_test_capture(uint32_t *uid, uint32_t *gid,
										  unsigned *calls);
#endif

#endif /* LIBRARY_ARCH_CONFIG_LINUX_INI_REPLACE_H */
