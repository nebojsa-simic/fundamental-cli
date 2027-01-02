#include "cmd_build.h"
#include "cmd_clean.h"
#include "cli/cli.h"
#include "build/build.h"
#include "fundamental/console/console.h"
#include "fundamental/string/string.h"

#ifdef FUN_INI_TEST_SEAMS
int fun_build_test_execution_result(BuildExecutionResult *out);
int fun_build_test_capture_failure_line(const char *line);
#endif

static void build_console_failure_line(const char *line)
{
#ifdef FUN_INI_TEST_SEAMS
	if (fun_build_test_capture_failure_line(line))
		return;
#endif
	fun_console_write_line(line);
}

/**
 * Check if a flag is present in arguments
 */
static int has_flag(int argc, const char **argv, const char *flag)
{
	for (int i = 0; i < argc; i++) {
		if (fun_string_compare((String)argv[i], (String)flag) == 0) {
			return 1;
		}
		// Also check long form
		if (flag[0] != '-' && argv[i][0] == '-' && argv[i][1] == '-') {
			if (fun_string_compare((String)(argv[i] + 2), (String)flag) == 0) {
				return 1;
			}
		}
	}
	return 0;
}

/**
 * Execute the build command
 */
int cmd_build_execute(int argc, const char **argv)
{
	int verbose = has_flag(argc, argv, "verbose") || has_flag(argc, argv, "v");
	int release = has_flag(argc, argv, "release") || has_flag(argc, argv, "r");
	int clean = has_flag(argc, argv, "clean");

	if (verbose) {
		fun_console_write_line("fun build");
		fun_console_write_line("Flags:");
		if (verbose)
			fun_console_write_line("  --verbose: enabled");
		if (release)
			fun_console_write_line("  --release: enabled");
		if (clean)
			fun_console_write_line("  --clean: enabled");
		fun_console_write_line("");
	}

	// If --clean flag is set, run clean first
	if (clean) {
		if (verbose) {
			fun_console_write_line("Running clean before build...");
		}
		int clean_result = cmd_clean_execute(0, NULL);
		if (clean_result != 0 && verbose) {
			fun_console_write_line("Warning: clean returned non-zero");
		}
	}

	// Detect platform
	Platform platform = build_platform_get();
	String platform_str = build_platform_to_string(platform);

	if (verbose) {
		fun_console_write("Detected platform: ");
		fun_console_write_line(platform_str);
	}

	// Check if platform is supported
	if (platform.os == PLATFORM_OS_UNKNOWN) {
		fun_console_error_line("Error: Unsupported platform");
		return 1;
	}

	if (platform.arch == PLATFORM_ARCH_UNKNOWN) {
		fun_console_error_line("Warning: Unknown architecture, assuming amd64");
	}

	// Generate build script from project files
	if (verbose) {
		fun_console_write_line("Generating build script...");
	}

	BuildGenerationResult gen_result;
	BuildExecutionResult exec_result;

	gen_result = build_generate_current();

	if (gen_result.status != BUILD_GENERATED_SUCCESS) {
		fun_console_write("Error generating build script: ");
		fun_console_write_line(gen_result.error_message);
		return 1;
	}

	if (verbose) {
		fun_console_write("Generated: ");
		fun_console_write_line(gen_result.script_path);
	}

	// Execute the build script
	if (verbose) {
		fun_console_write_line("Executing build script...");
	}

	exec_result = build_execute_current(verbose);
#ifdef FUN_INI_TEST_SEAMS
	{
		BuildExecutionResult seam_result;
		if (fun_build_test_execution_result(&seam_result))
			exec_result = seam_result;
	}
#endif

	if (exec_result.status == BUILD_EXEC_SUCCESS) {
		if (verbose) {
			fun_console_write_line("Build completed successfully!");
		}
		return 0;
	} else if (exec_result.status == BUILD_EXEC_FAILED) {
		char msg[64];
		StringTemplateParam params[] = {
			{ .key = (String) "code",
			  .value = { .intValue = exec_result.exit_code } }
		};
		fun_string_template((String) "Build failed with exit code: #{code}",
							params, 1, msg, sizeof(msg));
		build_console_failure_line(msg);
		return exec_result.exit_code;
	} else {
		fun_console_write("Build error: ");
		fun_console_write_line(exec_result.error_message);
		return 1;
	}
}
