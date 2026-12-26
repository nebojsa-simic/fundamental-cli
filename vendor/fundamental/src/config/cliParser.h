#ifndef LIBRARY_CONFIG_CLI_PARSER_H
#define LIBRARY_CONFIG_CLI_PARSER_H

#include "fundamental/error/error.h"
#include "fundamental/hashmap/hashmap.h"

/*
 * Parse --config:key=value arguments into out_pairs, storing owned exact-size
 * key/value copies (released by fun_config_destroy()). A later argument for
 * the same key replaces the earlier value and frees the replaced value. On any
 * error the copies created for the failing argument are freed and the error is
 * returned.
 */
ErrorResult fun_cli_parse_args(int argc, const char **argv, HashMap *out_pairs);

#endif /* LIBRARY_CONFIG_CLI_PARSER_H */
