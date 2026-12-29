#include "commands/cmd_install.h"

#include "fundamental/async/async.h"
#include "fundamental/config/config.h"
#include "package/dependency.h"

int cmd_install_execute(int argc, const char **argv)
{
	Config cfg;
	bool cfg_ok = !fun_error_is_error(fun_async_await_result(
		fun_config_init(&cfg, (String) "fun", argc, argv), -1));
	int result =
		fun_dependency_install(&cfg, argc, argv, fun_dependency_default_ops());
	if (cfg_ok)
		fun_config_destroy(&cfg);
	return result;
}
