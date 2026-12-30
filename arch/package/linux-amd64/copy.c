#include "package/copy_internal.h"

#include <stddef.h>
#include <stdint.h>

#include "fundamental/memory/memory.h"

/* ─── x86_64 Linux syscalls and constants (zero libc) ────────────── */

#define SYS_read 0
#define SYS_write 1
#define SYS_open 2
#define SYS_close 3
#define SYS_fstat 5
#define SYS_lstat 6
#define SYS_rename 82
#define SYS_mkdir 83
#define SYS_rmdir 84
#define SYS_unlink 87
#define SYS_getdents64 217
#define SYS_renameat2 316

#define LINUX_AT_FDCWD (-100)
#define LINUX_RENAME_NOREPLACE 1

#define LINUX_O_RDONLY 0
#define LINUX_O_WRONLY 1
#define LINUX_O_CREAT 0100
#define LINUX_O_EXCL 0200
#define LINUX_O_TRUNC 01000
#define LINUX_O_NOFOLLOW 0400000
#define LINUX_O_DIRECTORY 0200000

#define LINUX_S_IFMT 0170000
#define LINUX_S_IFDIR 0040000
#define LINUX_S_IFREG 0100000
#define LINUX_S_IFLNK 0120000

#define LINUX_ENOENT 2
#define LINUX_EINTR 4
#define LINUX_EEXIST 17
#define LINUX_ENOTDIR 20
#define LINUX_EISDIR 21
#define LINUX_EINVAL 22
#define LINUX_ENAMETOOLONG 36
#define LINUX_ENOSYS 38
#define LINUX_ENOTEMPTY 39
#define LINUX_ELOOP 40
#define LINUX_EOPNOTSUPP 95

struct linux_stat_t {
	unsigned long st_dev;
	unsigned long st_ino;
	unsigned long st_nlink;
	unsigned int st_mode;
	unsigned int st_uid;
	unsigned int st_gid;
	unsigned long st_rdev;
	long st_size;
	long st_blksize;
	long st_blocks;
	unsigned long st_atime;
	unsigned long st_atime_nsec;
	unsigned long st_mtime;
	unsigned long st_mtime_nsec;
	unsigned long st_ctime;
	unsigned long st_ctime_nsec;
	unsigned long __pad[3];
};

struct linux_dirent64_t {
	unsigned long long d_ino;
	long long d_off;
	unsigned short d_reclen;
	unsigned char d_type;
	char d_name[1];
};

static inline long linux_syscall1(long number, long a1)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(number), "D"(a1)
						 : "rcx", "r11", "memory");
	return ret;
}

static inline long linux_syscall2(long number, long a1, long a2)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(number), "D"(a1), "S"(a2)
						 : "rcx", "r11", "memory");
	return ret;
}

static inline long linux_syscall3(long number, long a1, long a2, long a3)
{
	long ret;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(number), "D"(a1), "S"(a2), "d"(a3)
						 : "rcx", "r11", "memory");
	return ret;
}

static inline long linux_syscall5(long number, long a1, long a2, long a3,
								  long a4, long a5)
{
	long ret;
	register long r10 __asm__("r10") = a4;
	register long r8 __asm__("r8") = a5;
	__asm__ __volatile__("syscall"
						 : "=a"(ret)
						 : "a"(number), "D"(a1), "S"(a2), "d"(a3), "r"(r10),
						   "r"(r8)
						 : "rcx", "r11", "memory");
	return ret;
}

static long linux_lstat(const char *path, struct linux_stat_t *st)
{
	return linux_syscall2(SYS_lstat, (long)path, (long)st);
}

/* ─── Shared helpers ─────────────────────────────────────────────── */

static void linux_free_memory(void *pointer)
{
	if (pointer == NULL)
		return;
	Memory memory = pointer;
	fun_memory_free(&memory);
}

static FunPackageCopyError linux_copy_path(const char *path, size_t length,
										   char *out)
{
	if (path == NULL || length == 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	if (length >= FUN_PACKAGE_PATH_MAX_BYTES)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	for (size_t i = 0; i < length; i++)
		out[i] = path[i];
	out[length] = '\0';
	return FUN_PACKAGE_COPY_OK;
}

static FunPackageEntryKind linux_mode_kind(unsigned int mode)
{
	unsigned int format = mode & LINUX_S_IFMT;
	if (format == LINUX_S_IFLNK)
		return FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE;
	if (format == LINUX_S_IFDIR)
		return FUN_PACKAGE_ENTRY_DIRECTORY;
	if (format == LINUX_S_IFREG)
		return FUN_PACKAGE_ENTRY_REGULAR_FILE;
	return FUN_PACKAGE_ENTRY_OTHER;
}

/*
 * Trim trailing '/' bytes and trailing "." components in place, preserving
 * root ("/") and "." semantics. Trailing ".." is not trimmed. The buffer must
 * already contain the NUL-terminated raw path.
 */
static size_t linux_trim_trailing(char *buffer, size_t length)
{
	size_t len = length;
	for (;;) {
		while (len > 1 && buffer[len - 1] == '/')
			len--;
		size_t start = len;
		while (start > 0 && buffer[start - 1] != '/')
			start--;
		if (len - start == 1 && buffer[start] == '.') {
			if (start == 0) {
				len = 0;
				break;
			}
			len = start;
			continue;
		}
		break;
	}
	if (len == 0) {
		buffer[0] = '.';
		len = 1;
	}
	buffer[len] = '\0';
	return len;
}

static int linux_next_component(const char *buffer, size_t length,
								size_t *position, size_t *component_end)
{
	while (*position < length) {
		while (*position < length && buffer[*position] == '/')
			(*position)++;
		if (*position >= length)
			return 0;
		size_t start = *position;
		while (*position < length && buffer[*position] != '/')
			(*position)++;
		size_t end = *position;
		if (end - start == 1 && buffer[start] == '.')
			continue;
		*component_end = end;
		return 1;
	}
	return 0;
}

/* ─── Arch operations ────────────────────────────────────────────── */

FunPackageCopyError fun_package_arch_validate_path(const char *path,
												   size_t length)
{
	if (path == NULL)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	size_t component = 0;
	for (size_t i = 0; i < length; i++) {
		if (path[i] == '/') {
			component = 0;
			continue;
		}
		component++;
		if (component > FUN_PACKAGE_NAME_MAX_BYTES)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	}
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError fun_package_arch_entry_kind(const char *path, size_t length,
												FunPackageEntryKind *out)
{
	char buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error = linux_copy_path(path, length, buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	linux_trim_trailing(buffer, length);
	struct linux_stat_t st;
	long ret = linux_lstat(buffer, &st);
	if (ret == 0) {
		if (out != NULL)
			*out = linux_mode_kind(st.st_mode);
		return FUN_PACKAGE_COPY_OK;
	}
	long err = -ret;
	if (err == LINUX_ENOENT || err == LINUX_ENOTDIR) {
		if (out != NULL)
			*out = FUN_PACKAGE_ENTRY_MISSING;
		return FUN_PACKAGE_COPY_OK;
	}
	if (err == LINUX_ENAMETOOLONG)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	return FUN_PACKAGE_COPY_ERR_IO;
}

FunPackageCopyError fun_package_arch_source_kind(const char *path,
												 size_t length,
												 FunPackageEntryKind *out)
{
	char buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error = linux_copy_path(path, length, buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	size_t trimmed = linux_trim_trailing(buffer, length);
	size_t position = 0;
	size_t component_end = 0;
	int have = linux_next_component(buffer, trimmed, &position, &component_end);
	if (!have) {
		struct linux_stat_t st;
		long ret = linux_lstat(buffer, &st);
		if (ret == 0) {
			if ((st.st_mode & LINUX_S_IFMT) == LINUX_S_IFLNK)
				return FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK;
			if (out != NULL)
				*out = linux_mode_kind(st.st_mode);
			return FUN_PACKAGE_COPY_OK;
		}
		long err = -ret;
		if (err == LINUX_ENOENT || err == LINUX_ENOTDIR) {
			if (out != NULL)
				*out = FUN_PACKAGE_ENTRY_MISSING;
			return FUN_PACKAGE_COPY_OK;
		}
		if (err == LINUX_ENAMETOOLONG)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	while (have) {
		size_t look_position = position;
		size_t next_end = 0;
		int has_next =
			linux_next_component(buffer, trimmed, &look_position, &next_end);
		char saved = buffer[component_end];
		buffer[component_end] = '\0';
		struct linux_stat_t st;
		long ret = linux_lstat(buffer, &st);
		buffer[component_end] = saved;
		if (ret < 0) {
			long err = -ret;
			if (err == LINUX_ENOENT || err == LINUX_ENOTDIR) {
				if (out != NULL)
					*out = FUN_PACKAGE_ENTRY_MISSING;
				return FUN_PACKAGE_COPY_OK;
			}
			if (err == LINUX_ENAMETOOLONG)
				return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
			return FUN_PACKAGE_COPY_ERR_IO;
		}
		if ((st.st_mode & LINUX_S_IFMT) == LINUX_S_IFLNK)
			return FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK;
		if (has_next) {
			if ((st.st_mode & LINUX_S_IFMT) != LINUX_S_IFDIR) {
				if (out != NULL)
					*out = FUN_PACKAGE_ENTRY_MISSING;
				return FUN_PACKAGE_COPY_OK;
			}
		} else {
			if (out != NULL)
				*out = linux_mode_kind(st.st_mode);
			return FUN_PACKAGE_COPY_OK;
		}
		have = 1;
		position = look_position;
		component_end = next_end;
	}
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError
fun_package_arch_list_directory(const char *path, size_t length,
								FunPackageListCallback callback, void *context)
{
	char directory[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error = linux_copy_path(path, length, directory);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	long fd = linux_syscall3(
		SYS_open, (long)directory,
		LINUX_O_RDONLY | LINUX_O_DIRECTORY | LINUX_O_NOFOLLOW, 0);
	if (fd < 0) {
		long err = -fd;
		if (err == LINUX_ENAMETOOLONG)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		if (err == LINUX_ELOOP)
			return FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	char child[FUN_PACKAGE_PATH_MAX_BYTES + FUN_PACKAGE_NAME_MAX_BYTES + 2];
	unsigned char dents[4096] __attribute__((aligned(8)));
	for (;;) {
		long nread = linux_syscall3(SYS_getdents64, fd, (long)dents,
									(long)sizeof(dents));
		if (nread == 0)
			break;
		if (nread < 0) {
			long err = -nread;
			linux_syscall1(SYS_close, fd);
			if (err == LINUX_ENAMETOOLONG)
				return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
			return FUN_PACKAGE_COPY_ERR_IO;
		}
		long pos = 0;
		while (pos < nread) {
			struct linux_dirent64_t *entry =
				(struct linux_dirent64_t *)(dents + pos);
			if (entry->d_reclen == 0) {
				linux_syscall1(SYS_close, fd);
				return FUN_PACKAGE_COPY_ERR_IO;
			}
			pos += entry->d_reclen;
			const char *name = entry->d_name;
			size_t overhead =
				(size_t)((const char *)name - (const char *)entry);
			size_t max_name =
				entry->d_reclen > overhead ? entry->d_reclen - overhead : 0;
			size_t name_length = 0;
			while (name_length < max_name && name[name_length] != '\0')
				name_length++;
			if (name_length == 0)
				continue;
			if (name_length == 1 && name[0] == '.')
				continue;
			if (name_length == 2 && name[0] == '.' && name[1] == '.')
				continue;
			int need_slash = (length > 0 && directory[length - 1] != '/');
			size_t total = length + (need_slash ? 1 : 0) + name_length;
			if (total >= sizeof(child)) {
				linux_syscall1(SYS_close, fd);
				return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
			}
			size_t position = 0;
			for (size_t i = 0; i < length; i++)
				child[position++] = directory[i];
			if (need_slash)
				child[position++] = '/';
			for (size_t i = 0; i < name_length; i++)
				child[position++] = name[i];
			child[position] = '\0';
			struct linux_stat_t st;
			long lret = linux_lstat(child, &st);
			FunPackageEntryKind kind = FUN_PACKAGE_ENTRY_MISSING;
			if (lret == 0) {
				kind = linux_mode_kind(st.st_mode);
			} else {
				long err = -lret;
				if (err == LINUX_ENOENT || err == LINUX_ENOTDIR) {
					kind = FUN_PACKAGE_ENTRY_MISSING;
				} else if (err == LINUX_ENAMETOOLONG) {
					linux_syscall1(SYS_close, fd);
					return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
				} else {
					linux_syscall1(SYS_close, fd);
					return FUN_PACKAGE_COPY_ERR_IO;
				}
			}
			if (callback(name, name_length, kind, context) != 0) {
				linux_syscall1(SYS_close, fd);
				return FUN_PACKAGE_COPY_OK;
			}
		}
	}
	linux_syscall1(SYS_close, fd);
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError fun_package_arch_create_directory(const char *path,
													  size_t length)
{
	char buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error = linux_copy_path(path, length, buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	long ret = linux_syscall2(SYS_mkdir, (long)buffer, 0755);
	if (ret == 0)
		return FUN_PACKAGE_COPY_OK;
	long err = -ret;
	if (err == LINUX_EEXIST)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	if (err == LINUX_ENAMETOOLONG)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	return FUN_PACKAGE_COPY_ERR_IO;
}

FunPackageCopyError fun_package_arch_remove_empty_directory(const char *path,
															size_t length)
{
	char buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error = linux_copy_path(path, length, buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	long ret = linux_syscall1(SYS_rmdir, (long)buffer);
	if (ret == 0)
		return FUN_PACKAGE_COPY_OK;
	long err = -ret;
	if (err == LINUX_ENOTEMPTY || err == LINUX_EEXIST)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
	if (err == LINUX_ENAMETOOLONG)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	return FUN_PACKAGE_COPY_ERR_IO;
}

FunPackageCopyError fun_package_arch_copy_file(const char *source,
											   size_t source_length,
											   const char *destination,
											   size_t destination_length)
{
	char source_buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	char destination_buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error =
		linux_copy_path(source, source_length, source_buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error =
		linux_copy_path(destination, destination_length, destination_buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	long source_fd = linux_syscall3(SYS_open, (long)source_buffer,
									LINUX_O_RDONLY | LINUX_O_NOFOLLOW, 0);
	if (source_fd < 0) {
		long err = -source_fd;
		if (err == LINUX_ELOOP)
			return FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK;
		if (err == LINUX_ENAMETOOLONG)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	struct linux_stat_t st;
	if (linux_syscall2(SYS_fstat, source_fd, (long)&st) < 0) {
		linux_syscall1(SYS_close, source_fd);
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	unsigned int format = st.st_mode & LINUX_S_IFMT;
	if (format == LINUX_S_IFLNK) {
		linux_syscall1(SYS_close, source_fd);
		return FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK;
	}
	if (format == LINUX_S_IFDIR) {
		linux_syscall1(SYS_close, source_fd);
		return FUN_PACKAGE_COPY_ERR_SOURCE_NOT_DIRECTORY;
	}
	if (format != LINUX_S_IFREG) {
		linux_syscall1(SYS_close, source_fd);
		return FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY;
	}
	long destination_fd = linux_syscall3(
		SYS_open, (long)destination_buffer,
		LINUX_O_WRONLY | LINUX_O_CREAT | LINUX_O_EXCL | LINUX_O_NOFOLLOW, 0644);
	if (destination_fd < 0) {
		long err = -destination_fd;
		linux_syscall1(SYS_close, source_fd);
		if (err == LINUX_EEXIST)
			return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
		if (err == LINUX_ENAMETOOLONG)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	unsigned char chunk[65536];
	FunPackageCopyError copy_error = FUN_PACKAGE_COPY_OK;
	for (;;) {
		long read_count;
		do {
			read_count = linux_syscall3(SYS_read, source_fd, (long)chunk,
										(long)sizeof(chunk));
		} while (read_count < 0 && -read_count == LINUX_EINTR);
		if (read_count < 0) {
			copy_error = FUN_PACKAGE_COPY_ERR_IO;
			break;
		}
		if (read_count == 0)
			break;
		long offset = 0;
		while (offset < read_count) {
			long written;
			do {
				written = linux_syscall3(SYS_write, destination_fd,
										 (long)(chunk + offset),
										 read_count - offset);
			} while (written < 0 && -written == LINUX_EINTR);
			if (written <= 0) {
				copy_error = FUN_PACKAGE_COPY_ERR_IO;
				break;
			}
			offset += written;
		}
		if (copy_error != FUN_PACKAGE_COPY_OK)
			break;
	}
	linux_syscall1(SYS_close, destination_fd);
	linux_syscall1(SYS_close, source_fd);
	if (copy_error != FUN_PACKAGE_COPY_OK) {
		(void)linux_syscall1(SYS_unlink, (long)destination_buffer);
		return copy_error;
	}
	return FUN_PACKAGE_COPY_OK;
}

typedef struct {
	size_t length;
	int expanded;
	char path[FUN_PACKAGE_PATH_MAX_BYTES];
} LinuxRemoveFrame;

typedef struct {
	LinuxRemoveFrame *frames;
	size_t count;
	size_t capacity;
} LinuxRemoveStack;

static void linux_remove_stack_free(LinuxRemoveStack *stack)
{
	if (stack->frames != NULL) {
		linux_free_memory(stack->frames);
		stack->frames = NULL;
	}
	stack->count = 0;
	stack->capacity = 0;
}

static FunPackageCopyError linux_remove_stack_push(LinuxRemoveStack *stack,
												   const char *path,
												   size_t length, int expanded)
{
	if (length >= FUN_PACKAGE_PATH_MAX_BYTES)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	if (stack->count == stack->capacity) {
		size_t new_capacity = stack->capacity == 0 ? 8 : stack->capacity * 2;
		if (new_capacity > (size_t)-1 / sizeof(LinuxRemoveFrame))
			return FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
		size_t bytes = new_capacity * sizeof(LinuxRemoveFrame);
		MemoryResult result;
		if (stack->frames == NULL)
			result = fun_memory_allocate(bytes);
		else
			result = fun_memory_reallocate(stack->frames, bytes);
		if (fun_error_is_error(result.error))
			return FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
		stack->frames = (LinuxRemoveFrame *)result.value;
		stack->capacity = new_capacity;
	}
	LinuxRemoveFrame *frame = &stack->frames[stack->count++];
	frame->length = length;
	frame->expanded = expanded;
	for (size_t i = 0; i < length; i++)
		frame->path[i] = path[i];
	frame->path[length] = '\0';
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError fun_package_arch_remove_tree(const char *path,
												 size_t length)
{
	LinuxRemoveStack stack;
	stack.frames = NULL;
	stack.count = 0;
	stack.capacity = 0;
	FunPackageCopyError error =
		linux_remove_stack_push(&stack, path, length, 0);
	if (error != FUN_PACKAGE_COPY_OK) {
		linux_remove_stack_free(&stack);
		return error;
	}
	char frame_path[FUN_PACKAGE_PATH_MAX_BYTES];
	char child_path[FUN_PACKAGE_PATH_MAX_BYTES];
	unsigned char dents[4096] __attribute__((aligned(8)));
	FunPackageCopyError result = FUN_PACKAGE_COPY_OK;
	while (stack.count > 0) {
		stack.count--;
		LinuxRemoveFrame *top = &stack.frames[stack.count];
		size_t frame_length = top->length;
		int expanded = top->expanded;
		for (size_t i = 0; i < frame_length; i++)
			frame_path[i] = top->path[i];
		frame_path[frame_length] = '\0';
		struct linux_stat_t st;
		long lret = linux_lstat(frame_path, &st);
		if (lret < 0) {
			long err = -lret;
			if (err == LINUX_ENOENT || err == LINUX_ENOTDIR)
				continue;
			if (err == LINUX_ENAMETOOLONG)
				result = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
			else
				result = FUN_PACKAGE_COPY_ERR_IO;
			break;
		}
		unsigned int format = st.st_mode & LINUX_S_IFMT;
		if (format == LINUX_S_IFDIR) {
			if (expanded) {
				long rret = linux_syscall1(SYS_rmdir, (long)frame_path);
				if (rret < 0) {
					long err = -rret;
					if (err != LINUX_ENOENT && err != LINUX_ENOTDIR) {
						result = FUN_PACKAGE_COPY_ERR_IO;
						break;
					}
				}
				continue;
			}
			long fd = linux_syscall3(
				SYS_open, (long)frame_path,
				LINUX_O_RDONLY | LINUX_O_DIRECTORY | LINUX_O_NOFOLLOW, 0);
			if (fd < 0) {
				long err = -fd;
				if (err == LINUX_ENOENT || err == LINUX_ENOTDIR)
					continue;
				result = FUN_PACKAGE_COPY_ERR_IO;
				break;
			}
			error =
				linux_remove_stack_push(&stack, frame_path, frame_length, 1);
			if (error != FUN_PACKAGE_COPY_OK) {
				linux_syscall1(SYS_close, fd);
				result = error;
				break;
			}
			int failed = 0;
			for (;;) {
				long nread = linux_syscall3(SYS_getdents64, fd, (long)dents,
											(long)sizeof(dents));
				if (nread == 0)
					break;
				if (nread < 0) {
					result = FUN_PACKAGE_COPY_ERR_IO;
					failed = 1;
					break;
				}
				long pos = 0;
				while (pos < nread) {
					struct linux_dirent64_t *entry =
						(struct linux_dirent64_t *)(dents + pos);
					if (entry->d_reclen == 0) {
						result = FUN_PACKAGE_COPY_ERR_IO;
						failed = 1;
						break;
					}
					pos += entry->d_reclen;
					const char *name = entry->d_name;
					size_t overhead =
						(size_t)((const char *)name - (const char *)entry);
					size_t max_name = entry->d_reclen > overhead ?
										  entry->d_reclen - overhead :
										  0;
					size_t name_length = 0;
					while (name_length < max_name && name[name_length] != '\0')
						name_length++;
					if (name_length == 0)
						continue;
					if (name_length == 1 && name[0] == '.')
						continue;
					if (name_length == 2 && name[0] == '.' && name[1] == '.')
						continue;
					int need_slash = frame_length > 0 &&
									 frame_path[frame_length - 1] != '/';
					size_t total =
						frame_length + (need_slash ? 1 : 0) + name_length;
					if (total >= sizeof(child_path)) {
						result = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
						failed = 1;
						break;
					}
					size_t position = 0;
					for (size_t i = 0; i < frame_length; i++)
						child_path[position++] = frame_path[i];
					if (need_slash)
						child_path[position++] = '/';
					for (size_t i = 0; i < name_length; i++)
						child_path[position++] = name[i];
					child_path[position] = '\0';
					error = linux_remove_stack_push(&stack, child_path,
													position, 0);
					if (error != FUN_PACKAGE_COPY_OK) {
						result = error;
						failed = 1;
						break;
					}
				}
				if (failed)
					break;
			}
			linux_syscall1(SYS_close, fd);
			if (failed)
				break;
			continue;
		}
		long uret = linux_syscall1(SYS_unlink, (long)frame_path);
		if (uret < 0) {
			long err = -uret;
			if (err != LINUX_ENOENT && err != LINUX_ENOTDIR) {
				result = FUN_PACKAGE_COPY_ERR_IO;
				break;
			}
		}
	}
	linux_remove_stack_free(&stack);
	return result;
}

FunPackageCopyError fun_package_arch_rename(const char *from,
											size_t from_length, const char *to,
											size_t to_length)
{
	char from_buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	char to_buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error = linux_copy_path(from, from_length, from_buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = linux_copy_path(to, to_length, to_buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	long ret = linux_syscall5(SYS_renameat2, LINUX_AT_FDCWD, (long)from_buffer,
							  LINUX_AT_FDCWD, (long)to_buffer,
							  LINUX_RENAME_NOREPLACE);
	if (ret != 0) {
		long err = -ret;
		if (err == LINUX_EINVAL || err == LINUX_ENOSYS ||
			err == LINUX_EOPNOTSUPP) {
			/*
			 * Filesystems such as 9p/drvfs, NFS, and some FUSE mounts do
			 * not support RENAME_NOREPLACE. Preserve no-replace semantics
			 * by checking the destination before falling back to rename.
			 */
			struct linux_stat_t st;
			long stat_ret = linux_lstat(to_buffer, &st);
			if (stat_ret == 0)
				return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
			if (stat_ret < 0) {
				long stat_err = -stat_ret;
				if (stat_err == LINUX_ENAMETOOLONG)
					return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
				if (stat_err != LINUX_ENOENT && stat_err != LINUX_ENOTDIR)
					return FUN_PACKAGE_COPY_ERR_IO;
			}
			ret =
				linux_syscall2(SYS_rename, (long)from_buffer, (long)to_buffer);
		}
	}
	if (ret == 0)
		return FUN_PACKAGE_COPY_OK;
	long err = -ret;
	if (err == LINUX_EEXIST || err == LINUX_ENOTEMPTY)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	if (err == LINUX_ENAMETOOLONG)
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	return FUN_PACKAGE_COPY_ERR_IO;
}

static FunPackageCopyError linux_marker_path(const char *path, size_t length,
											 char *out)
{
	if (path == NULL || length == 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	for (size_t i = 0; i < length; i++) {
		if (path[i] == '\0')
			return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	}
	return linux_copy_path(path, length, out);
}

FunPackageCopyError fun_package_arch_write_marker_file(const char *path,
													   size_t path_length,
													   const char *bytes,
													   size_t bytes_length)
{
	if (bytes == NULL && bytes_length > 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	char buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error = linux_marker_path(path, path_length, buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	long fd = linux_syscall3(SYS_open, (long)buffer,
							 LINUX_O_WRONLY | LINUX_O_CREAT | LINUX_O_TRUNC |
								 LINUX_O_NOFOLLOW,
							 0644);
	if (fd < 0) {
		long err = -fd;
		if (err == LINUX_ELOOP || err == LINUX_EISDIR)
			return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
		if (err == LINUX_ENAMETOOLONG)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	struct linux_stat_t st;
	if (linux_syscall2(SYS_fstat, fd, (long)&st) < 0) {
		linux_syscall1(SYS_close, fd);
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	if ((st.st_mode & LINUX_S_IFMT) != LINUX_S_IFREG) {
		linux_syscall1(SYS_close, fd);
		return FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
	}
	size_t offset = 0;
	FunPackageCopyError write_error = FUN_PACKAGE_COPY_OK;
	while (offset < bytes_length) {
		long written;
		do {
			written = linux_syscall3(SYS_write, fd, (long)(bytes + offset),
									 (long)(bytes_length - offset));
		} while (written < 0 && -written == LINUX_EINTR);
		if (written <= 0) {
			write_error = FUN_PACKAGE_COPY_ERR_IO;
			break;
		}
		offset += (size_t)written;
	}
	long close_ret = linux_syscall1(SYS_close, fd);
	if (write_error != FUN_PACKAGE_COPY_OK)
		return write_error;
	if (close_ret < 0)
		return FUN_PACKAGE_COPY_ERR_IO;
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError
fun_package_arch_read_marker_file(const char *path, size_t path_length,
								  char *buffer, size_t capacity, size_t *length,
								  FunPackageMarkerReadStatus *status)
{
	if (buffer == NULL || length == NULL || status == NULL || capacity == 0)
		return FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	*length = 0;
	*status = FUN_PACKAGE_MARKER_READ_UNREADABLE;
	char open_path[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error = linux_marker_path(path, path_length, open_path);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	long fd = linux_syscall3(SYS_open, (long)open_path,
							 LINUX_O_RDONLY | LINUX_O_NOFOLLOW, 0);
	if (fd < 0) {
		long err = -fd;
		if (err == LINUX_ENOENT || err == LINUX_ENOTDIR) {
			*status = FUN_PACKAGE_MARKER_READ_MISSING;
			return FUN_PACKAGE_COPY_OK;
		}
		if (err == LINUX_ENAMETOOLONG)
			return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
		return FUN_PACKAGE_COPY_OK;
	}
	struct linux_stat_t st;
	if (linux_syscall2(SYS_fstat, fd, (long)&st) < 0) {
		linux_syscall1(SYS_close, fd);
		return FUN_PACKAGE_COPY_OK;
	}
	if ((st.st_mode & LINUX_S_IFMT) != LINUX_S_IFREG) {
		linux_syscall1(SYS_close, fd);
		return FUN_PACKAGE_COPY_OK;
	}
	if (st.st_size < 0) {
		linux_syscall1(SYS_close, fd);
		return FUN_PACKAGE_COPY_OK;
	}
	if ((unsigned long long)st.st_size > (unsigned long long)capacity) {
		linux_syscall1(SYS_close, fd);
		*status = FUN_PACKAGE_MARKER_READ_TOO_LARGE;
		return FUN_PACKAGE_COPY_OK;
	}
	size_t total = (size_t)st.st_size;
	size_t offset = 0;
	while (offset < total) {
		long got;
		do {
			got = linux_syscall3(SYS_read, fd, (long)(buffer + offset),
								 (long)(total - offset));
		} while (got < 0 && -got == LINUX_EINTR);
		if (got < 0) {
			linux_syscall1(SYS_close, fd);
			*length = 0;
			return FUN_PACKAGE_COPY_OK;
		}
		if (got == 0)
			break;
		offset += (size_t)got;
	}
	linux_syscall1(SYS_close, fd);
	*length = offset;
	*status = FUN_PACKAGE_MARKER_READ_OK;
	return FUN_PACKAGE_COPY_OK;
}

FunPackageCopyError fun_package_arch_same_directory(const char *a,
													size_t a_length,
													const char *b,
													size_t b_length, int *same)
{
	char a_buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	char b_buffer[FUN_PACKAGE_PATH_MAX_BYTES];
	FunPackageCopyError error = linux_copy_path(a, a_length, a_buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	error = linux_copy_path(b, b_length, b_buffer);
	if (error != FUN_PACKAGE_COPY_OK)
		return error;
	linux_trim_trailing(a_buffer, a_length);
	linux_trim_trailing(b_buffer, b_length);
	struct linux_stat_t a_stat;
	struct linux_stat_t b_stat;
	long a_ret = linux_lstat(a_buffer, &a_stat);
	if (a_ret < 0) {
		if (-a_ret == LINUX_ENOTDIR || -a_ret == LINUX_ENOENT)
			return FUN_PACKAGE_COPY_ERR_IO;
		return FUN_PACKAGE_COPY_ERR_IO;
	}
	long b_ret = linux_lstat(b_buffer, &b_stat);
	if (b_ret < 0)
		return FUN_PACKAGE_COPY_ERR_IO;
	if (same != NULL)
		*same =
			(a_stat.st_dev == b_stat.st_dev && a_stat.st_ino == b_stat.st_ino) ?
				1 :
				0;
	return FUN_PACKAGE_COPY_OK;
}
