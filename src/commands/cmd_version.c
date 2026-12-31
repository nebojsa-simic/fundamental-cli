#include "cmd_version.h"
#include "cli/cli.h"

#ifndef FUN_VERSION_STRING
#define FUN_VERSION_STRING "unknown"
#endif

#ifndef FUN_FUNDAMENTAL_VERSION_STRING
#define FUN_FUNDAMENTAL_VERSION_STRING "unknown"
#endif

int cmd_version_execute(int argc, const char **argv)
{
	(void)argc;
	(void)argv;

	fun_console_write("fun v");
	fun_console_write_line(FUN_VERSION_STRING);
	fun_console_write("Built with fundamental library ");
	fun_console_write_line(FUN_FUNDAMENTAL_VERSION_STRING);
	fun_console_write_line("");
	fun_console_write_line("Features:");
	fun_console_write_line("  - Zero stdlib runtime dependencies");
	fun_console_write_line("  - Line-buffered console output");
	fun_console_write_line("  - Cross-platform (Windows, POSIX)");

	return 0;
}
