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

/* Forward declaration */
int fun_platform_read_text_file(const char *path, char *buffer, size_t max_size,
								size_t *out_bytes_read);

/* __environ is set by libc and updated by setenv() - weak reference */
extern char **__environ __attribute__((weak));

/* ---- Syscall numbers ---- */
#define SYS_read 0
#define SYS_write 1
#define SYS_open 2
#define SYS_close 3
#define SYS_fstat 5
#define SYS_lseek 8
#define SYS_readlink 89

#define O_RDONLY 0
#define O_WRONLY 1
#define O_TRUNC 01000
#define O_NONBLOCK 04000
#define O_NOFOLLOW 0400000
#define SEEK_END 2

/* File-type bits from st_mode, enough to require a regular file. */
#define S_IFMT 0170000
#define S_IFREG 0100000

/* ---- struct stat (x86-64 Linux) ----
 *
 * The unit is freestanding, so the kernel layout is declared locally. Only
 * st_mode is read; the remaining fields exist to keep the offsets right. */
struct linux_stat {
	unsigned long st_dev;
	unsigned long st_ino;
	unsigned long st_nlink;
	unsigned int st_mode;
	unsigned int st_uid;
	unsigned int st_gid;
	int __pad0;
	unsigned long st_rdev;
	long st_size;
	long st_blksize;
	long st_blocks;
	long st_atime_sec;
	long st_atime_nsec;
	long st_mtime_sec;
	long st_mtime_nsec;
	long st_ctime_sec;
	long st_ctime_nsec;
	long __reserved[3];
};

/*
 * Bytes requested from /proc/self/environ when no startup environment was
 * captured. The fallback buffer is one byte larger, because
 * fun_platform_read_text_file() terminates what it read with
 * buffer[bytes_read] and needs room for that byte.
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

static int fd_is_regular_file(long fd)
{
	struct linux_stat info;

	if (syscall2(SYS_fstat, fd, (long)&info) < 0)
		return 0;
	return (info.st_mode & S_IFMT) == S_IFREG;
}

/*
 * Read the process environment block through the config read helper.
 *
 * The helper terminates with buffer[bytes_read], so the read limit is
 * capacity - 1. Keeping that rule here means a caller cannot pass the whole
 * buffer size as the limit (issue #9).
 */
static int read_environ_block(char *buffer, size_t capacity, size_t *out_len)
{
	if (capacity < 2)
		return -1;
	return fun_platform_read_text_file("/proc/self/environ", buffer,
									   capacity - 1, out_len);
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

	/* The read helper writes buffer[bytes_read], and read_environ_block()
	 * derives the limit from this array's size. */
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

/*
 * Read an entire text file into a buffer and terminate it.
 *
 * Only regular files are read, and symbolic links are not followed. A link,
 * directory, FIFO or device returns -1 (link: open fails with ELOOP) or -2
 * (non-regular object), so a config path cannot disclose another file or
 * block on a FIFO.
 *
 * @param path           Path to the file
 * @param buffer         Output buffer
 * @param max_size       Maximum bytes to read; the buffer must be at least
 *                       max_size + 1 bytes because buffer[max_size] receives
 *                       the terminator
 * @param out_bytes_read Set to actual bytes read on success
 * @return 0 on success, -1 if the file does not exist, -2 on other error
 */
int fun_platform_read_text_file(const char *path, char *buffer, size_t max_size,
								size_t *out_bytes_read)
{
	if (!path || !buffer || !out_bytes_read || max_size == 0)
		return -2;

	long fd =
		syscall2(SYS_open, (long)path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0)
		return -1;

	if (!fd_is_regular_file(fd)) {
		syscall1(SYS_close, fd);
		return -2;
	}

	size_t total = 0;
	while (total < max_size) {
		long n = syscall3(SYS_read, fd, (long)(buffer + total),
						  (long)(max_size - total));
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
	*out_bytes_read = total;
	return 0;
}

/*
 * Get the size in bytes of an existing regular file via lseek.
 *
 * Links are not followed and non-regular objects (directories, FIFOs,
 * devices) are rejected, so a directory cannot yield a bogus size.
 *
 * @return 0 on success, -1 if the file does not exist, -2 on other error
 */
int fun_platform_get_file_size(const char *path, size_t *out_size)
{
	if (!path || !out_size)
		return -2;

	long fd =
		syscall2(SYS_open, (long)path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0)
		return -1;

	if (!fd_is_regular_file(fd)) {
		syscall1(SYS_close, fd);
		return -2;
	}

	long end = syscall3(SYS_lseek, fd, 0, SEEK_END);
	syscall1(SYS_close, fd);

	if (end < 0)
		return -2;

	*out_size = (size_t)end;
	return 0;
}

/*
 * Replace an existing regular file's contents with len bytes.
 *
 * Opened without O_CREAT, so a missing file is never created. O_TRUNC drops the
 * old contents before the new bytes are written. Links are not followed and
 * non-regular objects are rejected.
 *
 * @return 0 on success, -1 if the file does not exist, -2 on other error
 */
int fun_platform_write_text_file(const char *path, const char *data, size_t len)
{
	if (!path || !data)
		return -2;

	long fd = syscall2(SYS_open, (long)path,
					   O_WRONLY | O_TRUNC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0)
		return -1;

	if (!fd_is_regular_file(fd)) {
		syscall1(SYS_close, fd);
		return -2;
	}

	size_t total = 0;
	while (total < len) {
		long n =
			syscall3(SYS_write, fd, (long)(data + total), (long)(len - total));
		if (n <= 0) {
			syscall1(SYS_close, fd);
			return -2;
		}
		total += (size_t)n;
	}

	syscall1(SYS_close, fd);
	return 0;
}
