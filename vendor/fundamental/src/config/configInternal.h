#ifndef LIBRARY_CONFIG_INTERNAL_H
#define LIBRARY_CONFIG_INTERNAL_H

#include "fundamental/config/config.h"

#include "configEnvLookup.h"
#include "configIniPlatform.h"

/*
 * Include convention for the internal config headers:
 * - sources in src/config/ include them by basename
 * - arch/config/{linux,windows}-amd64/env.c include
 *   ../../../src/config/<header>.h
 * - tests/config/<file>.c include ../../src/config/<header>.h
 */

typedef bool (*FunConfigExeDirFn)(char *out_dir, size_t buf_size,
								  void *context);

typedef ErrorResult (*FunConfigCliParseFn)(int argc, const char **argv,
										   HashMap *out_pairs, void *context);

typedef struct {
	FunConfigEnvLookup env_lookup; /* callback + context */
	FunConfigCliParseFn cli_parse;
	void *cli_context;
	FunConfigExeDirFn get_exe_dir; /* optional; NULL -> production helper */
	void *exe_dir_context;
} FunConfigInitOps;

AsyncResult fun_config_init_with_ops(Config *config, String app_name, int argc,
									 const char **argv, FunConfigInitOps ops);

#ifdef FUN_INI_TEST_SEAMS
/*
 * Test-only lazy INI fault/seam controls (compiled only with
 * -DFUN_INI_TEST_SEAMS; production builds never reference them).
 */
typedef struct {
	bool has_stream;
	bool handle_open;
	bool has_stamp;
	ConfigIniChangeStamp stamp;
	bool complete;
	bool absent;
	bool input_end;
	size_t parsed_bytes;
	int failure_code;
} ConfigIniTestState;

void fun_config_test_reset_ini_seams(void);
void fun_config_test_fail_stream_alloc(int fail_count, ErrorResult error);
void fun_config_test_fail_open(int fail_count, ErrorResult error);
void fun_config_test_fail_stream_read(int fail_count, ErrorResult error);
/* Scanner faults: stream-setup (from_file), read, handle close and per-scan
 * duplicate tracking stages (0 map create, 1 key copy alloc, 2 put_if_absent).
 * Each returns the supplied error unchanged once its counter reaches 0. */
void fun_config_test_fail_scan_setup(int fail_count, ErrorResult error);
void fun_config_test_fail_scan_read(int fail_count, ErrorResult error);
void fun_config_test_fail_scan_close(int fail_count, ErrorResult error);
void fun_config_test_fail_scan_duplicate(int stage, int fail_count,
										 ErrorResult error);
void fun_config_test_fail_entry_alloc(int fail_count, ErrorResult error);
void fun_config_test_fail_retired_alloc(int fail_count, ErrorResult error);
void fun_config_test_fail_retired_pairs_alloc(int fail_count,
											  ErrorResult error);
void fun_config_test_fail_snapshot_alloc(int fail_count, ErrorResult error);
/* Each call forces the next fun_config_for_each_ini() snapshot capacity above
 * the size_t allocation-overflow bound. */
void fun_config_test_force_snapshot_overflow(int fail_count);
void fun_config_test_fail_replacement_map(int fail_count, ErrorResult error);
/* mode: 0 normal, 1 fail leaving FileHandle.is_open true,
 * 2 fail after resetting the handle (FileHandle.is_open false). */
void fun_config_test_set_close_failure(int mode, int fail_count,
									   ErrorResult error);
/* Each stamp query consumes the next entry, then returns final_stamp. */
void fun_config_test_set_stamp_sequence(const ConfigIniChangeStamp *stamps,
										size_t count,
										ConfigIniChangeStamp final_stamp);
void fun_config_test_clear_stamp_override(void);
void fun_config_test_fail_stamp_query(int fail_count, ErrorResult error);
bool fun_config_test_get_ini_state(const Config *config,
								   ConfigIniTestState *out);
#endif

#endif /* LIBRARY_CONFIG_INTERNAL_H */
