#ifndef LIBRARY_CONFIG_INTERNAL_H
#define LIBRARY_CONFIG_INTERNAL_H

#include "fundamental/config/config.h"

#include "configEnvLookup.h"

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

#endif /* LIBRARY_CONFIG_INTERNAL_H */
