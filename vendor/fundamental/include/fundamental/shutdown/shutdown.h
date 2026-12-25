#pragma once
#include <stdint.h>

/**
 * @file shutdown.h
 * @brief Graceful shutdown framework with cleanup handlers
 * 
 * Provides coordinated shutdown with cleanup functions that execute
 * in reverse phase order when the program receives termination signals.
 * 
 * ## Usage
 * 
 * Startup is implicit: the arch entry point invokes
 * fun_startup_run(argc, argv) before cli_main() (hosted __main() invokes
 * fun_startup_run(0, NULL)), so signal handlers are installed before
 * cli_main() runs.
 * 
 * ```c
 * static void app_cleanup(void) {
 *     // Cleanup code here
 * }
 * 
 * int cli_main(int argc, const char **argv) {
 *     (void)argc;
 *     (void)argv;
 *     // Registered after startup/signal-handler install, but before the
 *     // program's real work (safe for interactive programs). Normal shutdown
 *     // runs it; Ctrl+C does not invoke handlers registered after startup.
 *     shutdown_register_cleanup(SHUTDOWN_PHASE_APP, app_cleanup);
 *     // ... program logic
 * }
 * ```
 * 
 * ## Shutdown Phases
 * 
 * Cleanup functions execute in reverse order (highest to lowest):
 * - APP (99) → NETWORK (5) → CONFIG (4) → FILESYSTEM (3) → MEMORY (2) → PLATFORM (1)
 * 
 * ## Signal Handling
 * 
 * - Windows: Ctrl+C, Ctrl+Break via SetConsoleCtrlHandler()
 * - Linux: SIGINT, SIGTERM via signal()
 * 
 * ## Exit Codes
 * 
 * - Normal exit: 0
 * - Ctrl+C/SIGINT: 130 (128 + 2)
 * - SIGTERM: 0
 * - Emergency: 1
 */

/**
 * Shutdown type - indicates why shutdown is occurring
 */
typedef enum {
	SHUTDOWN_NORMAL = 0, /**< Normal program exit */
	SHUTDOWN_ABNORMAL = 1, /**< Crash or error */
	SHUTDOWN_EXTERNAL = 2, /**< External signal (Ctrl+C, SIGTERM) */
	SHUTDOWN_EMERGENCY = 3, /**< System shutdown/logoff */
} fun_shutdown_type;

/** Shutdown phase constants - cleanup executes in reverse order */
#define SHUTDOWN_PHASE_PLATFORM \
	1 /**< Platform layer cleanup (first to init, last to cleanup) */
#define SHUTDOWN_PHASE_MEMORY 2 /**< Memory layer cleanup */
#define SHUTDOWN_PHASE_FILESYSTEM 3 /**< Filesystem layer cleanup */
#define SHUTDOWN_PHASE_CONFIG 4 /**< Configuration layer cleanup */
#define SHUTDOWN_PHASE_NETWORK 5 /**< Network layer cleanup */
#define SHUTDOWN_PHASE_APP \
	99 /**< Application cleanup (last to init, first to cleanup) */

/**
 * Run shutdown sequence
 * 
 * Executes all registered cleanup functions in reverse phase order,
 * then terminates the process via platform_shutdown_exit().
 * 
 * This function does not return.
 * 
 * @param type Shutdown type (NORMAL, EXTERNAL, EMERGENCY, etc.)
 * @param exit_code Exit code to pass to OS
 */
void fun_shutdown_run(fun_shutdown_type type, int exit_code);

/**
 * Register a cleanup function for shutdown
 * 
 * The handler will be called during shutdown sequence, in reverse phase order.
 * Startup runs implicitly before cli_main() (arch entry point invokes
 * fun_startup_run(argc, argv); hosted __main() invokes fun_startup_run(0, NULL))
 * and installs signal handlers. Registering here therefore happens after
 * signal-handler install, before the program's real work (safe for interactive
 * programs). Normal shutdown runs the handler; Ctrl+C does not invoke handlers
 * registered after startup. Applications that need cleanup on Ctrl+C must
 * register before startup (for example through a constructor or before an
 * explicit startup call in their own entry flow).
 * 
 * @param phase Shutdown phase constant (SHUTDOWN_PHASE_*)
 * @param handler Cleanup function to call (no parameters, no return)
 * 
 * @note Maximum 32 cleanup functions can be registered
 * @note Handlers should be fast and non-blocking
 * @note Avoid memory allocation in cleanup handlers
 */
void shutdown_register_cleanup(int phase, void (*handler)(void));

/**
 * Platform-specific shutdown exit function
 * 
 * Implemented in arch/signals/<platform>/signal.c
 * Called after all cleanup functions have executed.
 * Does not return.
 * 
 * @param exit_code Exit code to pass to OS
 */
extern void platform_shutdown_exit(int exit_code);
