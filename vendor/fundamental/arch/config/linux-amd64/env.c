#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../../src/config/configEnvStream.h"
#include "../../../src/config/configPlatformEnv.h"

/* Saved environment from startup - NULL by default for tests */
static const char **fun_arch_envp_local = NULL;

/* Getter/setter for environment pointer */
const char **fun_arch_get_envp(void)
{
	return fun_arch_envp_local;
}

void fun_arch_set_envp(const char **envp)
{
	fun_arch_envp_local = envp;
}

/* __environ is set by libc and updated by setenv() - weak reference */
extern char **__environ __attribute__((weak));

/* ---- Syscall numbers ---- */
#define SYS_read 0
#define SYS_open 2
#define SYS_close 3
#define SYS_readlink 89

#define O_RDONLY 0

#define ENV_FALLBACK_CHUNK_SIZE 4096

/* ---- Syscall helpers ---- */
static inline long syscall1(long n, long a1)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1)
						 : "rcx", "r11", "memory");
	return ret;
}

static inline long syscall2(long n, long a1, long a2)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1), "S"(a2)
						 : "rcx", "r11", "memory");
	return ret;
}

static inline long syscall3(long n, long a1, long a2, long a3)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(n), "D"(a1), "S"(a2), "d"(a3)
						 : "rcx", "r11", "memory");
	return ret;
}

typedef enum {
	ENV_STATE_ENTRY_START,
	ENV_STATE_MATCH_NAME,
	ENV_STATE_EXPECT_EQUAL,
	ENV_STATE_SKIP_ENTRY,
	ENV_STATE_IN_VALUE
} EnvParseState;

/*
 * Parse a NUL-separated environment stream for `name` with a persistent
 * byte-wise state machine. Reads chunks through read_fn until the matched
 * value terminates or EOF; carries state across chunk boundaries. No libc.
 */
FunPlatformEnvStatus
fun_config_env_stream_lookup(const char *name, FunConfigEnvReadFn read_fn,
							 void *reader_context, char *out_buf,
							 size_t buf_size, size_t *out_len)
{
	if (out_len)
		*out_len = 0;
	if (!name || name[0] == '\0' || !read_fn || !out_buf || buf_size == 0 ||
		!out_len)
		return FUN_PLATFORM_ENV_ERROR;

	size_t name_len = 0;
	while (name[name_len])
		name_len++;

	char chunk[ENV_FALLBACK_CHUNK_SIZE];
	EnvParseState state = ENV_STATE_ENTRY_START;
	size_t match_index = 0;
	size_t value_len = 0;
	bool value_complete = false;

	for (;;) {
		long n = read_fn(reader_context, chunk, sizeof(chunk));
		if (n < 0)
			return FUN_PLATFORM_ENV_ERROR;
		if (n == 0) {
			if (state == ENV_STATE_IN_VALUE)
				value_complete = true;
			break;
		}
		for (long i = 0; i < n; i++) {
			char c = chunk[i];
			switch (state) {
			case ENV_STATE_ENTRY_START:
				if (c == '\0')
					break;
				if (c == name[0]) {
					match_index = 1;
					if (name_len == 1)
						state = ENV_STATE_EXPECT_EQUAL;
					else
						state = ENV_STATE_MATCH_NAME;
				} else {
					state = ENV_STATE_SKIP_ENTRY;
				}
				break;
			case ENV_STATE_MATCH_NAME:
				if (c == name[match_index]) {
					match_index++;
					if (match_index == name_len)
						state = ENV_STATE_EXPECT_EQUAL;
				} else if (c == '\0') {
					state = ENV_STATE_ENTRY_START;
				} else {
					state = ENV_STATE_SKIP_ENTRY;
				}
				break;
			case ENV_STATE_EXPECT_EQUAL:
				if (c == '=') {
					state = ENV_STATE_IN_VALUE;
					value_len = 0;
				} else if (c == '\0') {
					state = ENV_STATE_ENTRY_START;
				} else {
					state = ENV_STATE_SKIP_ENTRY;
				}
				break;
			case ENV_STATE_SKIP_ENTRY:
				if (c == '\0')
					state = ENV_STATE_ENTRY_START;
				break;
			case ENV_STATE_IN_VALUE:
				if (c == '\0') {
					value_complete = true;
				} else {
					if (value_len == SIZE_MAX)
						return FUN_PLATFORM_ENV_ERROR;
					value_len++;
					if (value_len <= buf_size - 1)
						out_buf[value_len - 1] = c;
				}
				break;
			}
			if (value_complete)
				break;
		}
		if (value_complete)
			break;
	}

	if (value_complete) {
		if (value_len < buf_size) {
			out_buf[value_len] = '\0';
			*out_len = value_len;
			return FUN_PLATFORM_ENV_FOUND;
		}
		if (value_len == SIZE_MAX)
			return FUN_PLATFORM_ENV_ERROR;
		*out_len = value_len + 1;
		return FUN_PLATFORM_ENV_TOO_SMALL;
	}
	return FUN_PLATFORM_ENV_NOT_FOUND;
}

static long env_fd_reader(void *context, char *buffer, size_t size)
{
	long fd = (long)(intptr_t)context;
	return syscall3(SYS_read, fd, (long)buffer, (long)size);
}

/*
 * Look up an environment variable by name. Searches fun_arch_envp directly
 * (no getenv()), falling back to streaming /proc/self/environ when
 * fun_arch_envp is NULL.
 */
FunPlatformEnvStatus fun_platform_env_lookup(const char *name, char *out_buf,
											 size_t buf_size, size_t *out_len)
{
	if (out_len)
		*out_len = 0;
	if (!name || name[0] == '\0' || !out_buf || buf_size == 0 || !out_len)
		return FUN_PLATFORM_ENV_ERROR;

	const char **envp = fun_arch_get_envp();
	if (envp) {
		size_t name_len = 0;
		while (name[name_len])
			name_len++;

		for (int i = 0; envp[i] != NULL; i++) {
			const char *e = envp[i];
			size_t j;
			for (j = 0; j < name_len; j++) {
				if (e[j] != name[j])
					break;
			}
			if (j == name_len && e[j] == '=') {
				const char *val = e + j + 1;
				size_t len = 0;
				while (val[len])
					len++;
				if (len + 1u > buf_size) {
					*out_len = len + 1u;
					return FUN_PLATFORM_ENV_TOO_SMALL;
				}
				for (size_t k = 0; k < len; k++)
					out_buf[k] = val[k];
				out_buf[len] = '\0';
				*out_len = len;
				return FUN_PLATFORM_ENV_FOUND;
			}
		}
		return FUN_PLATFORM_ENV_NOT_FOUND;
	}

	long fd = syscall2(SYS_open, (long)"/proc/self/environ", O_RDONLY);
	if (fd < 0) {
		*out_len = 0;
		return FUN_PLATFORM_ENV_ERROR;
	}
	FunPlatformEnvStatus status = fun_config_env_stream_lookup(
		name, env_fd_reader, (void *)(intptr_t)fd, out_buf, buf_size, out_len);
	syscall1(SYS_close, fd);
	return status;
}

/*
 * Get directory of the running executable via /proc/self/exe.
 */
int fun_platform_get_executable_dir(char *out_dir, size_t buf_size)
{
	if (!out_dir || buf_size < 2)
		return -1;

	long len = syscall3(SYS_readlink, (long)"/proc/self/exe", (long)out_dir,
						(long)(buf_size - 1));
	if (len < 0)
		return -1;

	out_dir[len] = '\0';

	long last_sep = -1;
	for (long i = 0; i < len; i++) {
		if (out_dir[i] == '/')
			last_sep = i;
	}

	if (last_sep < 0) {
		out_dir[0] = '.';
		out_dir[1] = '\0';
	} else if (last_sep == 0) {
		out_dir[1] = '\0';
	} else {
		out_dir[last_sep] = '\0';
	}

	return 0;
}
