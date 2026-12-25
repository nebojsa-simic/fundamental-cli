// Fundamental Library - Windows Startup Support
// Provides command line parsing without MinGW runtime
// Enables true -nostdlib builds on Windows

// Minimal Windows API declarations
typedef void *HANDLE;
typedef unsigned long DWORD;
typedef unsigned int UINT;

#include <stddef.h>

// Windows API functions we need
__declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) void __stdcall ExitProcess(UINT uExitCode);

// Stack-probe helper for freestanding builds.
//
// With stack probing enabled (the default), GCC emits a call to ___chkstk_ms
// for any function whose stack frame is large enough to require probing.
// libgcc normally provides that symbol, but -nostdlib builds do not link
// libgcc. Touching one byte per 4 KiB page before lowering RSP commits each
// page through the guard page, so a large frame cannot skip it and fault.
// Defining the helper here means every freestanding Windows consumer that
// already links this startup object resolves it automatically.
//
// ABI: calls arrive before the caller executes `sub %rax, %rsp`, with the
// requested frame size in RAX. RAX must still hold that size on return.
__asm__(".text\n"
		".globl ___chkstk_ms\n"
		".def ___chkstk_ms; .scl 2; .type 32; .endef\n"
		"___chkstk_ms:\n"
		"    pushq %rcx\n"
		"    pushq %rax\n"
		"    cmpq $0x1000, %rax\n"
		"    leaq 24(%rsp), %rcx\n"
		"    jb 1f\n"
		"2:\n"
		"    subq $0x1000, %rcx\n"
		"    orq $0, (%rcx)\n"
		"    subq $0x1000, %rax\n"
		"    cmpq $0x1000, %rax\n"
		"    ja 2b\n"
		"1:\n"
		"    subq %rax, %rcx\n"
		"    orq $0, (%rcx)\n"
		"    popq %rax\n"
		"    popq %rcx\n"
		"    ret\n");

// Global argc/argv
static int g_argc = 0;
static char *g_argv[64];

// Entry point - called by the OS
void mainCRTStartup(void)
{
	// Get command line
	char *cmdline = GetCommandLineA();

	char *p = cmdline;
	g_argc = 0;

	// Parse program name as argv[0]
	g_argv[g_argc++] = p;

	// Handle quoted program name
	if (*p == '"') {
		p++;
		while (*p && *p != '"')
			p++;
		if (*p == '"') {
			*p = '\0';
			p++;
		}
	} else {
		while (*p && *p != ' ' && *p != '\t')
			p++;
		if (*p) {
			*p = '\0';
			p++;
		}
	}

	// Skip whitespace
	while (*p == ' ' || *p == '\t')
		p++;

	// Parse arguments
	while (*p && g_argc < 63) {
		g_argv[g_argc++] = p;

		if (*p == '"') {
			p++;
			while (*p && *p != '"')
				p++;
			if (*p == '"') {
				*p = '\0';
				p++;
			}
		} else {
			while (*p && *p != ' ' && *p != '\t')
				p++;
			if (*p) {
				*p = '\0';
				p++;
			}
		}

		// Skip whitespace
		while (*p == ' ' || *p == '\t')
			p++;
	}

	g_argv[g_argc] = NULL;

	// Run implicit startup when the startup unit is linked (weak reference)
	extern void fun_startup_run(int argc, const char **argv)
		__attribute__((weak));
	if (fun_startup_run)
		fun_startup_run(g_argc, (const char **)g_argv);

	// Call user's main with parsed arguments
	extern int cli_main(int argc, const char **argv);
	int result = cli_main(g_argc, (const char **)g_argv);

	// Exit process
	ExitProcess(result);
}
