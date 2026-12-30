// Fundamental Library - Windows Startup Support
// Provides command line parsing without MinGW runtime
// Enables true -nostdlib builds on Windows

// Minimal Windows API declarations
typedef void *HANDLE;
typedef unsigned long DWORD;
typedef unsigned int UINT;

#include <stddef.h>
#include <stdint.h>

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

// Compiler-emitted memory intrinsics for freestanding builds.
//
// GCC can emit calls to these symbols for struct copies, large initialisers
// and loop idioms. -nostdlib links no libc or libgcc, so the startup object
// supplies them. Volatile byte accesses keep the compiler from recognising a
// loop and turning it into a call to the very function being defined.
void *memcpy(void *dst, const void *src, size_t n)
{
	volatile unsigned char *d = (volatile unsigned char *)dst;
	const volatile unsigned char *s = (const volatile unsigned char *)src;
	for (size_t i = 0; i < n; i++)
		d[i] = s[i];
	return dst;
}

void *memset(void *dst, int value, size_t n)
{
	volatile unsigned char *d = (volatile unsigned char *)dst;
	unsigned char byte = (unsigned char)value;
	for (size_t i = 0; i < n; i++)
		d[i] = byte;
	return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
	volatile unsigned char *d = (volatile unsigned char *)dst;
	const volatile unsigned char *s = (const volatile unsigned char *)src;
	if (d == s || n == 0)
		return dst;
	if ((uintptr_t)d < (uintptr_t)s) {
		for (size_t i = 0; i < n; i++)
			d[i] = s[i];
	} else {
		for (size_t i = n; i > 0; i--)
			d[i - 1] = s[i - 1];
	}
	return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
	const volatile unsigned char *left = (const volatile unsigned char *)a;
	const volatile unsigned char *right = (const volatile unsigned char *)b;
	for (size_t i = 0; i < n; i++) {
		if (left[i] != right[i])
			return (int)left[i] - (int)right[i];
	}
	return 0;
}

// Global argc/argv
static int g_argc = 0;
static char *g_argv[64];

static int is_whitespace(char c)
{
	return c == ' ' || c == '\t';
}

// Parse the next argument in place per MSVC CRT quoting rules.
//
// write never passes read; the source delimiter is skipped before the
// terminating NUL is written so the following argument stays intact.
static char *parse_argument(char *p)
{
	char *write = p;
	char *read = p;
	int quoted = 0;

	for (;;) {
		if (*read == '\0')
			break;
		if (!quoted && is_whitespace(*read))
			break;

		if (*read == '\\') {
			int backslashes = 0;
			while (*read == '\\') {
				backslashes++;
				read++;
			}
			if (*read == '"') {
				int kept = backslashes / 2;
				for (int i = 0; i < kept; i++)
					*write++ = '\\';
				if (backslashes & 1) {
					*write++ = '"';
				} else {
					quoted = !quoted;
				}
				read++;
			} else {
				for (int i = 0; i < backslashes; i++)
					*write++ = '\\';
			}
			continue;
		}

		if (*read == '"') {
			quoted = !quoted;
			read++;
			continue;
		}

		*write++ = *read++;
	}

	char *next = *read ? read + 1 : read;
	*write = '\0';
	return next;
}

// Entry point - called by the OS
void mainCRTStartup(void)
{
	// Get command line
	char *cmdline = GetCommandLineA();

	char *p = cmdline;
	g_argc = 0;

	// Skip leading whitespace
	while (is_whitespace(*p))
		p++;

	// Parse program name as argv[0] using Windows program-name rules:
	// a quoted name is stripped and ends at the next quote with literal
	// backslashes; an unquoted name ends at the first space or tab.
	if (*p == '"') {
		p++;
		g_argv[g_argc++] = p;
		while (*p && *p != '"')
			p++;
		if (*p == '"') {
			*p = '\0';
			p++;
		}
	} else {
		g_argv[g_argc++] = p;
		while (*p && !is_whitespace(*p))
			p++;
		if (*p) {
			*p = '\0';
			p++;
		}
	}

	// Parse arguments up to the existing 63-entry capacity.
	while (g_argc < 63) {
		while (is_whitespace(*p))
			p++;
		if (*p == '\0')
			break;
		g_argv[g_argc++] = p;
		p = parse_argument(p);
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
