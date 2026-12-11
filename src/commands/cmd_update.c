#include "cmd_update.h"
#include "fun/vendor.h"
#include "fundamental/console/console.h"

int cmd_update_execute(int argc, const char **argv)
{
	(void)argc;
	(void)argv;

	fun_console_write_line("Updating vendored fundamental library...");
	return fun_vendor_fundamental() == 0 ? 0 : 1;
}