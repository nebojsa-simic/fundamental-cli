#ifndef CMD_INIT_H
#define CMD_INIT_H

#include "fundamental/config/config.h"
#include "package/dependency.h"

int cmd_init_execute(int argc, const char **argv);
int cmd_init_execute_with_config(Config *config, const FunDependencyOps *ops);

#endif
