#include <stddef.h>
#include <stdint.h>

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

/*
 * Bytes requested from /proc/self/environ when no startup environment was
 * captured. The fallback buffer is one byte larger, because the direct
 * syscall read terminates what it read with buffer[bytes_read] and needs
 * room for that byte.
 */
#define ENV_FALLBACK_CAPACITY 65536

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

/*
 * Read the process environment block directly from /proc/self/environ with
 * the raw syscalls this unit already uses.
 *
 * The read terminates with buffer[bytes_read], so the read limit is
 * capacity - 1. Keeping that rule here means a caller cannot pass the whole
 * buffer size as the limit (issue #9).
 */
static int read_environ_block(char *buffer, size_t capacity, size_t *out_len)
{
	size_t limit;
	size_t total = 0;
	long fd;

	if (capacity < 2)
		return -1;
	limit = capacity - 1;

	fd = syscall2(SYS_open, (long)"/proc/self/environ", O_RDONLY);
	if (fd < 0)
		return -1;

	while (total < limit) {
		long n = syscall3(SYS_read, fd, (long)(buffer + total),
						  (long)(limit - total));
		if (n < 0) {
			syscall1(SYS_close, fd);
			return -2;
		}
		if (n == 0)
			break;
		total += (size_t)n;
	}

	syscall1(SYS_close, fd);
	buffer[total] = '\0';
	*out_len = total;
	return 0;
}

/*
 * Look up an environment variable by name.
 * Searches fun_arch_envp directly — no getenv().
 * Falls back to /proc/self/environ if fun_arch_envp is NULL.
 */
static int lookup_in_env_buffer(const char *env_var_name, const char *env_buf,
								size_t env_size, char *out_buf, size_t buf_size)
{
	size_t name_len = 0;
	while (env_var_name[name_len])
		name_len++;

	size_t i = 0;
	while (i < env_size) {
		const char *e = env_buf + i;
		size_t j;
		for (j = 0; j < name_len; j++) {
			if (e[j] != env_var_name[j])
				break;
		}
		if (j == name_len && e[j] == '=') {
			const char *val = e + j + 1;
			size_t k = 0;
			while (val[k] && k < buf_size - 1) {
				out_buf[k] = val[k];
				k++;
			}
			out_buf[k] = '\0';
			return 0;
		}
		while (i < env_size && env_buf[i] != '\0')
			i++;
		i++;
	}
	return -1;
}

int fun_platform_env_lookup(const char *env_var_name, char *out_buf,
							size_t buf_size)
{
	const char **envp = fun_arch_get_envp();

	if (!env_var_name || !out_buf || buf_size == 0)
		return -1;

	if (envp) {
		size_t name_len = 0;
		while (env_var_name[name_len])
			name_len++;

		for (int i = 0; envp[i] != NULL; i++) {
			const char *e = envp[i];
			size_t j;
			for (j = 0; j < name_len; j++) {
				if (e[j] != env_var_name[j])
					break;
			}
			if (j == name_len && e[j] == '=') {
				const char *val = e + j + 1;
				size_t k = 0;
				while (val[k] && k < buf_size - 1) {
					out_buf[k] = val[k];
					k++;
				}
				out_buf[k] = '\0';
				return 0;
			}
		}
		return -1;
	}

	/* read_environ_block() writes buffer[bytes_read] and derives the read
	 * limit from this array's size. */
	char env_buf[ENV_FALLBACK_CAPACITY + 1];
	_Static_assert(sizeof(env_buf) == ENV_FALLBACK_CAPACITY + 1,
				   "env fallback buffer must be ENV_FALLBACK_CAPACITY + 1");
	size_t bytes_read = 0;
	int ret = read_environ_block(env_buf, sizeof(env_buf), &bytes_read);
	if (ret != 0)
		return -1;

	return lookup_in_env_buffer(env_var_name, env_buf, bytes_read, out_buf,
								buf_size);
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
