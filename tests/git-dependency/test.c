/* git-dependency integration tests (no platform headers, no stdlib) */
#include "platform.h"

#include <stdint.h>

#include "fundamental/async/async.h"
#include "fundamental/console/console.h"
#include "fundamental/error/error.h"
#include "fundamental/memory/memory.h"
#include "fundamental/process/process.h"
#include "fundamental/string/string.h"
#include "package/copy_internal.h"
#include "package/git_internal.h"
#include "package/spec_internal.h"

static int g_checks = 0;
static int g_failures = 0;
static int g_passes = 0;
static int g_group_failures = 0;
static char g_base_cwd[2048];

/* ─── Test framework ─────────────────────────────────────────────── */

static void test_check(int condition, const char *label, const char *detail)
{
	g_checks++;
	if (condition)
		return;
	g_failures++;
	g_group_failures++;
	fun_console_write("FAIL: ");
	fun_console_write_line(label);
	if (detail != NULL && detail[0] != '\0') {
		fun_console_write("  ");
		fun_console_write_line(detail);
	}
}

static void test_group_begin(void)
{
	g_group_failures = 0;
}

static void test_group_end(const char *name)
{
	fun_console_write(g_group_failures == 0 ? "PASS: " : "FAIL: ");
	fun_console_write_line(name);
	if (g_group_failures == 0)
		g_passes++;
}

static int test_streq(const char *a, const char *b)
{
	return fun_string_compare(a, b) == 0;
}

static int test_join(char *out, size_t cap, const char *left, const char *right)
{
	return !fun_error_is_error(fun_string_join(left, right, out, cap).error);
}

static int test_join3(char *out, size_t cap, const char *first,
					  const char *second, const char *third)
{
	if (!test_join(out, cap, first, second))
		return 0;
	char temp[4096];
	if (fun_error_is_error(fun_string_copy(out, temp, sizeof(temp)).error))
		return 0;
	return test_join(out, cap, temp, third);
}

static void test_base_cwd(void)
{
	test_check(test_platform_set_cwd(g_base_cwd) == TEST_STATUS_OK,
			   "restore base cwd", "set_cwd failed");
}

static void test_enter_case(const char *relative_path)
{
	test_base_cwd();
	test_check(test_platform_remove_tree(relative_path) == TEST_STATUS_OK,
			   "remove case dir", relative_path);
	test_check(test_platform_make_dirs(relative_path) == TEST_STATUS_OK,
			   "make case dir", relative_path);
	test_check(test_platform_set_cwd(relative_path) == TEST_STATUS_OK,
			   "enter case dir", relative_path);
}

static void test_write_text(const char *path, const char *text)
{
	test_check(test_platform_write_file(path, text,
										(size_t)fun_string_length(text)) ==
				   TEST_STATUS_OK,
			   "write file", path);
}

static void test_expect_file_equals(const char *path, const char *expected,
									const char *label)
{
	int equal = 0;
	TestStatus status = test_platform_file_equals_bytes(
		path, expected, (size_t)fun_string_length(expected), &equal);
	test_check(status == TEST_STATUS_OK && equal, label,
			   "file content differs");
}

static void test_expect_kind(const char *path, TestPathKind expected,
							 const char *label)
{
	TestPathKind kind = TEST_PATH_MISSING;
	TestStatus status = test_platform_path_kind(path, &kind);
	test_check(status == TEST_STATUS_OK && kind == expected, label,
			   "unexpected path kind");
}

static void test_expect_version_file(const char *path, const char *version,
									 size_t version_length, const char *label)
{
	char expected[64];
	for (size_t i = 0; i < version_length; i++)
		expected[i] = version[i];
	expected[version_length] = '\n';
	int equal = 0;
	TestStatus status = test_platform_file_equals_bytes(
		path, expected, version_length + 1, &equal);
	test_check(status == TEST_STATUS_OK && equal, label,
			   "VERSION content differs");
}

static void test_expect_git(FunPackageGitError actual,
							FunPackageGitError expected, const char *label)
{
	g_checks++;
	if (actual == expected)
		return;
	g_failures++;
	g_group_failures++;
	fun_console_write("FAIL: ");
	fun_console_write_line(label);
	fun_console_write("  expected ");
	fun_console_write(fun_package_git_error_message(expected));
	fun_console_write(" got ");
	fun_console_write_line(fun_package_git_error_message(actual));
}

/* ─── Spec/result helpers ────────────────────────────────────────── */

static const char *g_commit_a = "0123456789abcdef0123456789abcdef01234567";
static const char *g_commit_b = "fedcba9876543210fedcba9876543210fedcba98";
static const char *g_commit_c = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
static const char *g_commit_d = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
static const char *g_commit_upper = "0123456789ABCDEF0123456789ABCDEF01234567";

static void test_parse_spec(const char *text, FunDepSpec *spec,
							const char *label)
{
	FunDepSpec parsed;
	FunDepSpecError error = fun_dep_spec_parse((String)text, &parsed);
	test_check(error == FUN_DEP_SPEC_OK, label,
			   fun_dep_spec_error_message(error));
	if (error == FUN_DEP_SPEC_OK)
		*spec = parsed;
}

static void test_make_direct_spec(FunDepSpec *spec, FunDepSpecScheme scheme,
								  FunDepSpecTransport transport,
								  const char *source, size_t source_length,
								  int has_ref, const char *ref,
								  size_t ref_length, int has_digest,
								  const char *digest)
{
	FunDepSpec local = { 0 };
	local.scheme = scheme;
	local.transport = transport;
	local.source = (String)source;
	local.source_length = source_length;
	local.has_ref = has_ref;
	local.ref = (String)ref;
	local.ref_length = ref_length;
	local.has_digest = has_digest;
	if (has_digest && digest != NULL)
		(void)fun_memory_copy((void *)digest, local.digest, 64);
	*spec = local;
}

/* ─── Tar fixture builder ────────────────────────────────────────── */

typedef struct {
	const char *name;
	const char *data;
	unsigned int size;
	char type; /* '0' file, '5' dir, '2' symlink, '3' other */
} FixtureEntry;

static void test_write_octal(unsigned char *field, size_t width, size_t value)
{
	if (width == 0)
		return;
	for (size_t i = 0; i + 1 < width; i++) {
		field[width - 2 - i] = (unsigned char)('0' + (value & 7));
		value >>= 3;
	}
	field[width - 1] = '\0';
}

static size_t test_tar_build(unsigned char *tar, size_t cap,
							 const FixtureEntry *entries, size_t count)
{
	size_t pos = 0;
	for (size_t i = 0; i < count; i++) {
		const FixtureEntry *entry = &entries[i];
		size_t name_length = (size_t)fun_string_length(entry->name);
		if (pos + 512 + ((entry->size + 511) & ~(size_t)511) + 1024 > cap)
			return 0;
		unsigned char *header = tar + pos;
		for (size_t j = 0; j < 512; j++)
			header[j] = 0;
		for (size_t j = 0; j < name_length && j < 100; j++)
			header[j] = (unsigned char)entry->name[j];
		test_write_octal(header + 100, 8, 0644);
		test_write_octal(header + 108, 8, 0);
		test_write_octal(header + 116, 8, 0);
		test_write_octal(header + 124, 12, entry->size);
		test_write_octal(header + 136, 12, 0);
		header[156] = (unsigned char)entry->type;
		header[257] = 'u';
		header[258] = 's';
		header[259] = 't';
		header[260] = 'a';
		header[261] = 'r';
		header[263] = '0';
		header[264] = '0';
		for (size_t j = 148; j < 156; j++)
			header[j] = ' ';
		unsigned int sum = 0;
		for (size_t j = 0; j < 512; j++)
			sum += header[j];
		for (size_t j = 0; j < 6; j++) {
			header[148 + 5 - j] = (unsigned char)('0' + (sum & 7));
			sum >>= 3;
		}
		header[154] = '\0';
		header[155] = ' ';
		pos += 512;
		if (entry->type == '0' && entry->size > 0) {
			(void)fun_memory_copy((void *)entry->data, tar + pos, entry->size);
			size_t padded = (entry->size + 511) & ~(size_t)511;
			for (size_t j = entry->size; j < padded; j++)
				tar[pos + j] = 0;
			pos += padded;
		}
	}
	for (size_t j = 0; j < 1024; j++)
		tar[pos + j] = 0;
	pos += 1024;
	return pos;
}

static unsigned char g_tar_buffer[65536];
static size_t g_tar_length = 0;
static unsigned char g_alt_tar[65536];
static size_t g_alt_tar_length = 0;

static const FixtureEntry g_basic_git_entries[] = {
	{ "arch/x.c", "arch", 4, '0' },	 { "include/h.h", "head", 4, '0' },
	{ "src/s.c", "src", 3, '0' },	 { "src/link", NULL, 0, '2' },
	{ "src/weird", NULL, 0, '3' },	 { "docs/readme.txt", "docs", 4, '0' },
	{ "README.md", "root", 4, '0' },
};

static void test_build_basic_tar(void)
{
	g_tar_length = test_tar_build(
		g_tar_buffer, sizeof(g_tar_buffer), g_basic_git_entries,
		sizeof(g_basic_git_entries) / sizeof(g_basic_git_entries[0]));
	test_check(g_tar_length > 0, "basic tar fixture built", "tar build failed");
}

/* ─── Fake git ops ───────────────────────────────────────────────── */

#define FAKE_MAX_INVOCATIONS 16
#define FAKE_MAX_ARGS 12
#define FAKE_ARG_CAP 4096
#define FAKE_LS_SCRIPT_MAX 8
#define FAKE_LS_DATA_CAP 512

typedef enum {
	FAKE_KIND_LS_REMOTE = 0,
	FAKE_KIND_INIT,
	FAKE_KIND_FETCH,
	FAKE_KIND_REV_PARSE,
	FAKE_KIND_ARCHIVE,
	FAKE_KIND_COUNT
} FakeKind;

typedef enum {
	FAKE_ARCHIVE_WRITE = 0,
	FAKE_ARCHIVE_NONE,
	FAKE_ARCHIVE_DIRECTORY,
	FAKE_ARCHIVE_UNREADABLE
} FakeArchiveBehavior;

typedef struct {
	char data[FAKE_LS_DATA_CAP];
	size_t length;
	int exit_code;
	FunPackageGitError ops_error;
} FakeLsScript;

typedef struct {
	int invocation_count;
	int kind_counts[FAKE_KIND_COUNT];
	int argc[FAKE_MAX_INVOCATIONS];
	char args[FAKE_MAX_INVOCATIONS][FAKE_MAX_ARGS][FAKE_ARG_CAP];
	FakeKind kinds[FAKE_MAX_INVOCATIONS];
	FunPackageGitError kind_error[FAKE_KIND_COUNT];
	int kind_exit[FAKE_KIND_COUNT];
	FakeLsScript ls_script[FAKE_LS_SCRIPT_MAX];
	int ls_script_count;
	int ls_script_index;
	int rev_override;
	char rev_data[128];
	size_t rev_length;
	char rev_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1];
	const void *archive_data;
	size_t archive_length;
	FakeArchiveBehavior archive_behavior;
} FakeGit;

static FakeGit g_git;

static void test_fake_reset(void)
{
	g_git.invocation_count = 0;
	for (int i = 0; i < FAKE_KIND_COUNT; i++) {
		g_git.kind_counts[i] = 0;
		g_git.kind_error[i] = FUN_PACKAGE_GIT_OK;
		g_git.kind_exit[i] = 0;
	}
	for (int i = 0; i < FAKE_MAX_INVOCATIONS; i++) {
		g_git.argc[i] = 0;
		g_git.kinds[i] = FAKE_KIND_LS_REMOTE;
	}
	g_git.ls_script_count = 0;
	g_git.ls_script_index = 0;
	g_git.rev_override = 0;
	g_git.rev_data[0] = '\0';
	g_git.rev_length = 0;
	g_git.rev_commit[0] = '\0';
	g_git.archive_data = NULL;
	g_git.archive_length = 0;
	g_git.archive_behavior = FAKE_ARCHIVE_WRITE;
}

static void test_fake_set_commit(const char *commit)
{
	(void)fun_string_copy(commit, g_git.rev_commit, sizeof(g_git.rev_commit));
}

static void test_fake_set_archive(const void *data, size_t length)
{
	g_git.archive_data = data;
	g_git.archive_length = length;
	g_git.archive_behavior = FAKE_ARCHIVE_WRITE;
}

static void test_fake_push_ls_bytes(const char *data, size_t length)
{
	if (g_git.ls_script_count >= FAKE_LS_SCRIPT_MAX)
		return;
	FakeLsScript *entry = &g_git.ls_script[g_git.ls_script_count++];
	if (length > sizeof(entry->data))
		length = sizeof(entry->data);
	if (length > 0 && data != NULL)
		(void)fun_memory_copy((void *)data, entry->data, length);
	entry->length = length;
	entry->exit_code = 0;
	entry->ops_error = FUN_PACKAGE_GIT_OK;
}

static void test_fake_push_ls_text(const char *text)
{
	test_fake_push_ls_bytes(text, (size_t)fun_string_length(text));
}

static void test_fake_push_ls_empty(void)
{
	test_fake_push_ls_bytes("", 0);
}

static void test_fake_push_ls_error(FunPackageGitError error)
{
	if (g_git.ls_script_count >= FAKE_LS_SCRIPT_MAX)
		return;
	FakeLsScript *entry = &g_git.ls_script[g_git.ls_script_count++];
	entry->length = 0;
	entry->exit_code = 0;
	entry->ops_error = error;
}

static void test_fake_push_ls_exit(int exit_code)
{
	if (g_git.ls_script_count >= FAKE_LS_SCRIPT_MAX)
		return;
	FakeLsScript *entry = &g_git.ls_script[g_git.ls_script_count++];
	entry->length = 0;
	entry->exit_code = exit_code;
	entry->ops_error = FUN_PACKAGE_GIT_OK;
}

static void test_fake_push_ls_line(const char *commit, const char *refname)
{
	char line[512];
	if (!test_join3(line, sizeof(line), commit, "\t", refname))
		return;
	if (!test_join(line, sizeof(line), line, "\n"))
		return;
	test_fake_push_ls_text(line);
}

static FakeKind test_fake_classify(const char *const *args)
{
	if (args[1] == NULL)
		return FAKE_KIND_COUNT;
	if (fun_string_compare(args[1], "ls-remote") == 0)
		return FAKE_KIND_LS_REMOTE;
	if (fun_string_compare(args[1], "init") == 0)
		return FAKE_KIND_INIT;
	if (args[1][0] == '-' && args[1][1] == '-') {
		if (args[2] != NULL && fun_string_compare(args[2], "fetch") == 0)
			return FAKE_KIND_FETCH;
		if (args[2] != NULL && fun_string_compare(args[2], "rev-parse") == 0)
			return FAKE_KIND_REV_PARSE;
		if (args[2] != NULL && fun_string_compare(args[2], "-c") == 0 &&
			args[4] != NULL && fun_string_compare(args[4], "archive") == 0)
			return FAKE_KIND_ARCHIVE;
	}
	return FAKE_KIND_COUNT;
}

static const char *test_fake_arg(int invocation, int argument)
{
	if (invocation < 0 || invocation >= g_git.invocation_count)
		return "";
	if (argument < 0 || argument >= g_git.argc[invocation])
		return "";
	return g_git.args[invocation][argument];
}

static int test_arg_is(int invocation, int argument, const char *expected)
{
	return test_streq(test_fake_arg(invocation, argument), expected);
}

static int test_arg_starts_with(int invocation, int argument,
								const char *prefix)
{
	const char *value = test_fake_arg(invocation, argument);
	size_t prefix_length = (size_t)fun_string_length(prefix);
	size_t value_length = (size_t)fun_string_length(value);
	if (value_length < prefix_length)
		return 0;
	int32_tResult compared =
		fun_memory_compare((void *)value, (void *)prefix, prefix_length);
	return !fun_error_is_error(compared.error) && compared.value == 0;
}

static int test_path_equals_slice(const char *path, size_t length,
								  const char *expected)
{
	size_t expected_length = (size_t)fun_string_length(expected);
	if (length != expected_length)
		return 0;
	int32_tResult compared =
		fun_memory_compare((void *)path, (void *)expected, length);
	return !fun_error_is_error(compared.error) && compared.value == 0;
}

static int test_path_ends_with_slice(const char *path, size_t length,
									 const char *suffix)
{
	size_t suffix_length = (size_t)fun_string_length(suffix);
	if (length < suffix_length)
		return 0;
	int32_tResult compared = fun_memory_compare(
		(void *)(path + length - suffix_length), (void *)suffix, suffix_length);
	return !fun_error_is_error(compared.error) && compared.value == 0;
}

static FunPackageGitError
fake_git_run(const char *const *args, char *stdout_data, size_t stdout_capacity,
			 size_t *stdout_length, char *stderr_data, size_t stderr_capacity,
			 size_t *stderr_length, int *exit_code)
{
	(void)stderr_data;
	(void)stderr_capacity;
	if (stdout_length != NULL)
		*stdout_length = 0;
	if (stderr_length != NULL)
		*stderr_length = 0;
	if (exit_code != NULL)
		*exit_code = 0;
	FakeKind kind = test_fake_classify(args);
	int index = g_git.invocation_count;
	if (index < FAKE_MAX_INVOCATIONS) {
		g_git.kinds[index] = kind;
		g_git.argc[index] = 0;
		for (int i = 0; args[i] != NULL && i < FAKE_MAX_ARGS; i++) {
			if (fun_error_is_error(
					fun_string_copy(args[i], g_git.args[index][i], FAKE_ARG_CAP)
						.error))
				break;
			g_git.argc[index] = i + 1;
		}
	}
	g_git.invocation_count++;
	if (kind < FAKE_KIND_COUNT) {
		g_git.kind_counts[kind]++;
		if (g_git.kind_error[kind] != FUN_PACKAGE_GIT_OK)
			return g_git.kind_error[kind];
		if (g_git.kind_exit[kind] != 0) {
			if (exit_code != NULL)
				*exit_code = g_git.kind_exit[kind];
			return FUN_PACKAGE_GIT_OK;
		}
	}
	switch (kind) {
	case FAKE_KIND_LS_REMOTE:
		if (g_git.ls_script_index < g_git.ls_script_count) {
			const FakeLsScript *entry =
				&g_git.ls_script[g_git.ls_script_index++];
			if (entry->ops_error != FUN_PACKAGE_GIT_OK)
				return entry->ops_error;
			if (entry->length > 0 && stdout_data != NULL &&
				stdout_length != NULL) {
				size_t copy = entry->length;
				if (copy > stdout_capacity)
					copy = stdout_capacity;
				(void)fun_memory_copy((void *)entry->data, stdout_data, copy);
				*stdout_length = copy;
			}
			if (exit_code != NULL)
				*exit_code = entry->exit_code;
		}
		return FUN_PACKAGE_GIT_OK;
	case FAKE_KIND_REV_PARSE:
		if (stdout_data != NULL && stdout_length != NULL) {
			if (g_git.rev_override) {
				size_t copy = g_git.rev_length;
				if (copy > stdout_capacity)
					copy = stdout_capacity;
				if (copy > 0)
					(void)fun_memory_copy((void *)g_git.rev_data, stdout_data,
										  copy);
				*stdout_length = copy;
			} else if (g_git.rev_commit[0] != '\0') {
				char line[64];
				if (test_join(line, sizeof(line), g_git.rev_commit, "\n")) {
					(void)fun_string_copy(line, stdout_data, stdout_capacity);
					*stdout_length = (size_t)fun_string_length(stdout_data);
				}
			}
		}
		return FUN_PACKAGE_GIT_OK;
	case FAKE_KIND_ARCHIVE: {
		const char *output = NULL;
		for (int i = 0; args[i] != NULL; i++) {
			if (args[i][0] == '-' && args[i][1] == '-') {
				const char *value = args[i];
				if (value[2] == 'o' &&
					fun_string_index_of(value, "--output=", 0) == 0) {
					output = value + 9;
					break;
				}
			}
		}
		if (output != NULL) {
			if (g_git.archive_behavior == FAKE_ARCHIVE_WRITE) {
				const void *data =
					g_git.archive_data != NULL ? g_git.archive_data : "";
				(void)test_platform_write_file(output, data,
											   g_git.archive_length);
			} else if (g_git.archive_behavior == FAKE_ARCHIVE_DIRECTORY) {
				(void)test_platform_make_dirs(output);
			} else if (g_git.archive_behavior == FAKE_ARCHIVE_UNREADABLE) {
				const void *data =
					g_git.archive_data != NULL ? g_git.archive_data : "";
				if (test_platform_write_file(
						output, data, g_git.archive_length) == TEST_STATUS_OK)
					(void)test_platform_make_file_unreadable(output);
			}
		}
		return FUN_PACKAGE_GIT_OK;
	}
	default:
		return FUN_PACKAGE_GIT_OK;
	}
}

static FunPackageGitOps g_git_ops = { fake_git_run };

/* ─── Fake filesystem ops (copy of default with fault injection) ─── */

static const FunPackageOps *g_fs_base;
static FunPackageOps g_fs_ops;

static int g_fs_entry_force;
static char g_fs_entry_path[512];
static FunPackageEntryKind g_fs_entry_kind;
static FunPackageCopyError g_fs_entry_error;
static int g_fs_entry_on_match;
static int g_fs_entry_match_count;

static int g_fs_fail_create_staging;
static int g_fs_fail_create_work;
static int g_fs_fail_create_vendor;

static int g_fs_fail_remove_staging;
static int g_fs_fail_remove_work;
static int g_fs_fail_remove_backup;

static int g_fs_fail_swap_rename;
static int g_fs_fail_backup_restore;
static int g_fs_check_work_missing_at_swap;
static int g_fs_swap_saw_work_missing;
static int g_fs_fail_write_marker;

static void test_fs_reset(void)
{
	g_fs_base = fun_package_default_ops();
	g_fs_ops = *g_fs_base;
	g_fs_entry_force = 0;
	g_fs_entry_path[0] = '\0';
	g_fs_entry_kind = FUN_PACKAGE_ENTRY_MISSING;
	g_fs_entry_error = FUN_PACKAGE_COPY_OK;
	g_fs_entry_on_match = 0;
	g_fs_entry_match_count = 0;
	g_fs_fail_create_staging = 0;
	g_fs_fail_create_work = 0;
	g_fs_fail_create_vendor = 0;
	g_fs_fail_remove_staging = 0;
	g_fs_fail_remove_work = 0;
	g_fs_fail_remove_backup = 0;
	g_fs_fail_swap_rename = 0;
	g_fs_fail_backup_restore = 0;
	g_fs_check_work_missing_at_swap = 0;
	g_fs_swap_saw_work_missing = 0;
	g_fs_fail_write_marker = 0;
}

static FunPackageCopyError fake_entry_kind(const char *path, size_t length,
										   FunPackageEntryKind *out)
{
	if (g_fs_entry_force &&
		test_path_equals_slice(path, length, g_fs_entry_path)) {
		g_fs_entry_match_count++;
		if (g_fs_entry_on_match == 0 ||
			g_fs_entry_match_count == g_fs_entry_on_match) {
			if (g_fs_entry_error != FUN_PACKAGE_COPY_OK)
				return g_fs_entry_error;
			if (out != NULL)
				*out = g_fs_entry_kind;
			return FUN_PACKAGE_COPY_OK;
		}
	}
	return g_fs_base->entry_kind(path, length, out);
}

static FunPackageCopyError fake_create_directory(const char *path,
												 size_t length)
{
	if (g_fs_fail_create_vendor &&
		test_path_equals_slice(path, length, "vendor"))
		return FUN_PACKAGE_COPY_ERR_IO;
	if (g_fs_fail_create_staging &&
		fun_string_index_of(path, ".fun-stage-", 0) >= 0)
		return FUN_PACKAGE_COPY_ERR_IO;
	if (g_fs_fail_create_work &&
		test_path_ends_with_slice(path, length, "/.fun-git"))
		return FUN_PACKAGE_COPY_ERR_IO;
	return g_fs_base->create_directory(path, length);
}

static FunPackageCopyError fake_remove_tree(const char *path, size_t length)
{
	int is_work = test_path_ends_with_slice(path, length, "/.fun-git");
	if (g_fs_fail_remove_work && is_work)
		return FUN_PACKAGE_COPY_ERR_IO;
	if (g_fs_fail_remove_staging && !is_work &&
		fun_string_index_of(path, ".fun-stage-", 0) >= 0)
		return FUN_PACKAGE_COPY_ERR_IO;
	if (g_fs_fail_remove_backup &&
		fun_string_index_of(path, ".fun-backup-", 0) >= 0)
		return FUN_PACKAGE_COPY_ERR_IO;
	return g_fs_base->remove_tree(path, length);
}

static FunPackageCopyError fake_rename_path(const char *from,
											size_t from_length, const char *to,
											size_t to_length)
{
	int from_is_staging = fun_string_index_of(from, ".fun-stage-", 0) >= 0;
	int from_is_backup = fun_string_index_of(from, ".fun-backup-", 0) >= 0;
	int to_is_backup = fun_string_index_of(to, ".fun-backup-", 0) >= 0;
	if (from_is_staging && !to_is_backup) {
		if (g_fs_check_work_missing_at_swap) {
			char work_path[4096];
			if (test_join(work_path, sizeof(work_path), from, "/.fun-git")) {
				TestPathKind work_kind = TEST_PATH_MISSING;
				if (test_platform_path_kind(work_path, &work_kind) ==
						TEST_STATUS_OK &&
					work_kind == TEST_PATH_MISSING)
					g_fs_swap_saw_work_missing = 1;
			}
		}
		if (g_fs_fail_swap_rename)
			return FUN_PACKAGE_COPY_ERR_IO;
	}
	if (from_is_backup && g_fs_fail_backup_restore)
		return FUN_PACKAGE_COPY_ERR_IO;
	return g_fs_base->rename_path(from, from_length, to, to_length);
}

static FunPackageCopyError fake_write_marker(const char *path,
											 size_t path_length,
											 const char *bytes,
											 size_t bytes_length)
{
	if (g_fs_fail_write_marker)
		return FUN_PACKAGE_COPY_ERR_IO;
	return g_fs_base->write_marker_file(path, path_length, bytes, bytes_length);
}

static void test_fs_install_overrides(void)
{
	g_fs_ops.entry_kind = fake_entry_kind;
	g_fs_ops.create_directory = fake_create_directory;
	g_fs_ops.remove_tree = fake_remove_tree;
	g_fs_ops.rename_path = fake_rename_path;
	g_fs_ops.write_marker_file = fake_write_marker;
}

static FunPackageGitError test_install_fake(const FunDepSpec *spec,
											const char *name,
											FunPackageGitResult *result)
{
	return fun_package_install_git_at(spec, name, result, "vendor", 6,
									  &g_git_ops, &g_fs_ops, NULL);
}

static FunPackageGitError
test_install_fake_at(const FunDepSpec *spec, const char *name,
					 FunPackageGitResult *result, const char *vendor,
					 size_t vendor_length, const FunPackageGitLimits *limits)
{
	return fun_package_install_git_at(spec, name, result, vendor, vendor_length,
									  &g_git_ops, &g_fs_ops, limits);
}

static void test_expect_no_invocations(const char *label)
{
	test_check(g_git.invocation_count == 0, label,
			   "git was invoked unexpectedly");
}

static void test_expect_no_dot_fun_entries(const char *label)
{
	int found = 0;
	TestStatus status = test_platform_dir_has_prefix("vendor", ".fun-", &found);
	test_check(status == TEST_STATUS_OK && !found, label,
			   "staging or backup entry remains");
}

static void test_expect_result_commit(const FunPackageGitResult *result,
									  const char *expected, const char *label)
{
	test_check(test_streq(result->resolved_commit, expected), label,
			   result->resolved_commit);
}

static void test_expect_result_cleared(const FunPackageGitResult *result,
									   const char *label)
{
	test_check(result->resolved_commit[0] == '\0', label,
			   "result commit not cleared");
}

/* ─── Group: error messages and diagnostics ──────────────────────── */

static void test_git_messages_and_format_error(void)
{
	test_group_begin();
	const int code_count = 18;
	const char *messages[18];
	for (int i = 0; i < code_count; i++) {
		messages[i] = fun_package_git_error_message((FunPackageGitError)i);
		test_check(messages[i] != NULL && messages[i][0] != '\0',
				   "git message non-empty", "empty error message");
	}
	for (int i = 0; i < code_count; i++) {
		for (int j = i + 1; j < code_count; j++) {
			test_check(fun_string_compare(messages[i], messages[j]) != 0,
					   "git messages pairwise distinct",
					   "duplicate error message");
		}
	}

	char output[512];
	char sentinel[16];
	sentinel[0] = 'K';
	sentinel[1] = 'E';
	sentinel[2] = 'E';
	sentinel[3] = 'P';
	sentinel[4] = '\0';
	test_check(fun_package_git_format_error(FUN_PACKAGE_GIT_ERR_IO, NULL,
											output, sizeof(output)) ==
				   FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT,
			   "format_error null name rejected", "");
	test_check(fun_package_git_format_error(FUN_PACKAGE_GIT_ERR_IO, "lib", NULL,
											sizeof(output)) ==
				   FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT,
			   "format_error null output rejected", "");
	test_check(fun_package_git_format_error(FUN_PACKAGE_GIT_ERR_IO, "lib",
											output, 0) ==
				   FUN_PACKAGE_GIT_ERR_BUFFER_TOO_SMALL,
			   "format_error zero size rejected", "");

	(void)fun_string_copy(sentinel, output, sizeof(output));
	test_check(fun_package_git_format_error(FUN_PACKAGE_GIT_ERR_REFERENCE,
											"mylib", output, 4) ==
					   FUN_PACKAGE_GIT_ERR_BUFFER_TOO_SMALL &&
				   test_streq(output, "KEEP"),
			   "format_error too small writes nothing", output);

	char formatted[256];
	test_check(fun_package_git_format_error(
				   FUN_PACKAGE_GIT_ERR_REFERENCE, "mylib", formatted,
				   sizeof(formatted)) == FUN_PACKAGE_GIT_OK,
			   "format_error valid reference diagnostic", "");
	char expected[256];
	if (test_join(expected, sizeof(expected),
				  fun_package_git_error_message(FUN_PACKAGE_GIT_ERR_REFERENCE),
				  ": mylib"))
		test_check(test_streq(formatted, expected),
				   "format_error names dependency", formatted);

	char control_name[16];
	control_name[0] = 'a';
	control_name[1] = 0x01;
	control_name[2] = 'b';
	control_name[3] = '\r';
	control_name[4] = 'c';
	control_name[5] = 0x7F;
	control_name[6] = (char)0xC3;
	control_name[7] = (char)0xA9;
	control_name[8] = 'z';
	control_name[9] = '\0';
	test_check(fun_package_git_format_error(
				   FUN_PACKAGE_GIT_ERR_INVALID_NAME, control_name, formatted,
				   sizeof(formatted)) == FUN_PACKAGE_GIT_OK,
			   "format_error control name", "");
	char escaped_suffix[128];
	if (test_join(
			expected, sizeof(expected),
			fun_package_git_error_message(FUN_PACKAGE_GIT_ERR_INVALID_NAME),
			": a\\x01b\\x0Dc\\x7F") &&
		test_join(escaped_suffix, sizeof(escaped_suffix), expected,
				  "\xC3\xA9z"))
		test_check(test_streq(formatted, escaped_suffix),
				   "format_error escapes controls and preserves UTF-8",
				   formatted);
	test_group_end("Git error messages and diagnostics");
}

/* ─── Group: read-only cleanup (shared Windows backend) ──────────── */

static void test_readonly_tree_cleanup(void)
{
	test_group_begin();
	const FunPackageOps *ops = fun_package_default_ops();
	test_enter_case("work/readonly");
	test_check(test_platform_make_dirs("tree/nested/deeper") == TEST_STATUS_OK,
			   "make readonly tree", "mkdir failed");
	test_write_text("tree/root.txt", "root");
	test_write_text("tree/nested/one.txt", "one");
	test_write_text("tree/nested/deeper/two.txt", "two");
	test_check(test_platform_set_tree_readonly("tree") == TEST_STATUS_OK,
			   "set tree readonly fixture", "set readonly failed");
	FunPackageCopyError removed =
		ops->remove_tree("tree", (size_t)fun_string_length("tree"));
	test_check(removed == FUN_PACKAGE_COPY_OK,
			   "remove read-only nested tree succeeds",
			   fun_package_copy_error_message(removed));
	test_expect_kind("tree", TEST_PATH_MISSING, "read-only tree fully removed");

	TestCapability hold =
		test_platform_capability(TEST_CAP_DELETE_HOLD_FAILURE);
	if (hold.applicable) {
		test_check(hold.available != 0,
				   "Windows delete-share hold helper available", "");
		if (hold.available) {
			test_check(test_platform_make_dirs("held") == TEST_STATUS_OK,
					   "make held dir", "mkdir failed");
			test_write_text("held/keep.txt", "held");
			test_check(test_platform_hold_file_no_delete("held/keep.txt") ==
						   TEST_STATUS_OK,
					   "open file denying delete sharing", "");
			FunPackageCopyError held_error =
				ops->remove_tree("held", (size_t)fun_string_length("held"));
			test_check(held_error == FUN_PACKAGE_COPY_ERR_IO,
					   "remove_tree returns IO when entry held open",
					   fun_package_copy_error_message(held_error));
			test_platform_release_held_file();
			FunPackageCopyError after_release =
				ops->remove_tree("held", (size_t)fun_string_length("held"));
			test_check(after_release == FUN_PACKAGE_COPY_OK,
					   "remove_tree succeeds after handle released",
					   fun_package_copy_error_message(after_release));
		}
	}
	test_group_end("Read-only tree cleanup");
}

/* ─── Fixture text helpers ───────────────────────────────────────── */

static int test_repeat_text(char *out, size_t cap, const char *unit,
							size_t count)
{
	if (fun_error_is_error(fun_string_copy("", out, cap).error))
		return 0;
	char temp[8192];
	for (size_t i = 0; i < count; i++) {
		if (fun_error_is_error(fun_string_join(out, unit, temp, cap).error))
			return 0;
		if (fun_error_is_error(fun_string_copy(temp, out, cap).error))
			return 0;
	}
	return 1;
}

static void test_prepare_basic_install(void)
{
	test_fake_reset();
	test_fs_reset();
	test_fs_install_overrides();
	test_fake_set_commit(g_commit_a);
	test_fake_set_archive(g_tar_buffer, g_tar_length);
}

static int test_find_invocation(FakeKind kind, int occurrence)
{
	int seen = 0;
	for (int i = 0; i < g_git.invocation_count; i++) {
		if (g_git.kinds[i] == kind) {
			if (seen == occurrence)
				return i;
			seen++;
		}
	}
	return -1;
}

static void test_check_no_dash_c(const char *label)
{
	for (int i = 0; i < g_git.invocation_count; i++) {
		for (int j = 0; j < g_git.argc[i]; j++) {
			test_check(!test_arg_is(i, j, "-C"), label,
					   "git -C must not be used");
		}
	}
}

static void test_check_common_command_model(const char *source_arg,
											const char *selector,
											const char *label)
{
	int init_inv = test_find_invocation(FAKE_KIND_INIT, 0);
	int fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	int rev_inv = test_find_invocation(FAKE_KIND_REV_PARSE, 0);
	int archive_inv = test_find_invocation(FAKE_KIND_ARCHIVE, 0);
	test_check(init_inv >= 0, label, "missing init invocation");
	test_check(fetch_inv >= 0, label, "missing fetch invocation");
	test_check(rev_inv >= 0, label, "missing rev-parse invocation");
	test_check(archive_inv >= 0, label, "missing archive invocation");
	if (init_inv >= 0) {
		test_check(test_arg_is(init_inv, 0, "git") &&
					   test_arg_is(init_inv, 1, "init") &&
					   test_arg_is(init_inv, 2, "--quiet") &&
					   test_arg_is(init_inv, 3, "--") &&
					   g_git.argc[init_inv] == 5,
				   label, "init argv shape");
		test_check(test_arg_is(init_inv, 4, "") == 0, label,
				   "init work path missing");
	}
	if (fetch_inv >= 0) {
		test_check(test_arg_is(fetch_inv, 0, "git") &&
					   test_arg_starts_with(fetch_inv, 1, "--git-dir=") &&
					   test_arg_is(fetch_inv, 2, "fetch") &&
					   test_arg_is(fetch_inv, 3, "--quiet") &&
					   test_arg_is(fetch_inv, 4, "--depth") &&
					   test_arg_is(fetch_inv, 5, "1") &&
					   test_arg_is(fetch_inv, 6, "--") &&
					   g_git.argc[fetch_inv] == 9,
				   label, "fetch argv shape");
		test_check(test_arg_is(fetch_inv, 7, source_arg), label,
				   "fetch source argument");
		test_check(test_arg_is(fetch_inv, 8, selector), label,
				   "fetch selector argument");
	}
	if (rev_inv >= 0) {
		test_check(test_arg_is(rev_inv, 0, "git") &&
					   test_arg_starts_with(rev_inv, 1, "--git-dir=") &&
					   test_arg_is(rev_inv, 2, "rev-parse") &&
					   test_arg_is(rev_inv, 3, "--verify") &&
					   test_arg_is(rev_inv, 4, "--quiet") &&
					   test_arg_is(rev_inv, 5, "FETCH_HEAD^{commit}"),
				   label, "rev-parse argv shape");
	}
	if (archive_inv >= 0) {
		test_check(test_arg_is(archive_inv, 0, "git") &&
					   test_arg_starts_with(archive_inv, 1, "--git-dir=") &&
					   test_arg_is(archive_inv, 2, "-c") &&
					   test_arg_is(archive_inv, 3, "core.autocrlf=false") &&
					   test_arg_is(archive_inv, 4, "archive") &&
					   test_arg_is(archive_inv, 5, "--format=tar") &&
					   test_arg_starts_with(archive_inv, 6, "--output=") &&
					   test_arg_is(archive_inv, 7, "FETCH_HEAD"),
				   label, "archive argv shape");
	}
	test_check_no_dash_c(label);
}

/* ─── Group: schemes, raw paths, argv, vendor paths ──────────────── */

static void test_git_schemes_and_raw_paths(void)
{
	test_group_begin();
	test_enter_case("work/schemes");

	FunDepSpec spec;
	FunPackageGitResult result;

	/* https URL with commit pin. */
	char text[512];
	test_check(test_join(text, sizeof(text), "https://host/lib.git@",
						 g_commit_a),
			   "build https spec text", "");
	test_parse_spec(text, &spec, "parse https commit pin");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "https scheme installs");
	test_expect_result_commit(&result, g_commit_a, "https result commit");
	test_expect_version_file("vendor/lib/VERSION", g_commit_a, 40,
							 "https install writes resolved commit VERSION");
	test_check_common_command_model("https://host/lib.git", g_commit_a,
									"https argv");
	test_check(g_git.kind_counts[FAKE_KIND_LS_REMOTE] == 0,
			   "commit pin skips ls-remote", "");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup https vendor", "");

	/* http URL with absent reference -> HEAD. */
	test_parse_spec("http://host/lib", &spec, "parse http absent ref");
	test_prepare_basic_install();
	test_fake_push_ls_line(g_commit_a, "HEAD");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "http scheme installs");
	test_expect_result_commit(&result, g_commit_a, "http result commit");
	test_expect_version_file("vendor/lib/VERSION", g_commit_a, 40,
							 "http install writes resolved commit VERSION");
	test_check_common_command_model("http://host/lib", "HEAD", "http argv");
	int ls_inv = test_find_invocation(FAKE_KIND_LS_REMOTE, 0);
	if (ls_inv >= 0) {
		test_check(test_arg_is(ls_inv, 0, "git") &&
					   test_arg_is(ls_inv, 1, "ls-remote") &&
					   test_arg_is(ls_inv, 2, "--quiet") &&
					   test_arg_is(ls_inv, 3, "--") &&
					   test_arg_is(ls_inv, 4, "http://host/lib") &&
					   test_arg_is(ls_inv, 5, "HEAD"),
				   "ls-remote argv shape", "");
	}
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup http vendor", "");

	/* ssh URL with branch reference. */
	test_parse_spec("ssh://git@host/lib.git@main", &spec,
					"parse ssh branch ref");
	test_prepare_basic_install();
	test_fake_set_commit(g_commit_b);
	test_fake_push_ls_empty();
	test_fake_push_ls_line(g_commit_b, "refs/heads/main");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "ssh scheme installs");
	test_expect_result_commit(&result, g_commit_b, "ssh result commit");
	test_expect_version_file("vendor/lib/VERSION", g_commit_b, 40,
							 "ssh install writes resolved commit VERSION");
	test_check_common_command_model("ssh://git@host/lib.git", "refs/heads/main",
									"ssh argv");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup ssh vendor", "");

	/* git URL with absent reference. */
	test_parse_spec("git://host/lib.git", &spec, "parse git absent ref");
	test_prepare_basic_install();
	test_fake_push_ls_line(g_commit_a, "HEAD");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "git scheme installs");
	test_expect_result_commit(&result, g_commit_a, "git result commit");
	test_check_common_command_model("git://host/lib.git", "HEAD", "git argv");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup git vendor", "");

	/* git+file relative raw path with branch reference. */
	test_parse_spec("git+file://../lib@main", &spec,
					"parse git+file branch ref");
	test_prepare_basic_install();
	test_fake_set_commit(g_commit_b);
	test_fake_push_ls_empty();
	test_fake_push_ls_line(g_commit_b, "refs/heads/main");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "git+file scheme installs");
	test_expect_result_commit(&result, g_commit_b, "git+file result commit");
	test_expect_version_file("vendor/lib/VERSION", g_commit_b, 40,
							 "git+file install writes resolved commit VERSION");
	test_check_common_command_model("../lib", "refs/heads/main",
									"git+file argv");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup git+file vendor", "");

	/* Local raw paths preserved verbatim. */
	const char *raw_source_texts[] = {
		"git+file://../repo dir@0123456789abcdef0123456789abcdef01234567",
		"git+file:///abs/repo dir@0123456789abcdef0123456789abcdef01234567",
		"git+file://C:/work/repo dir@0123456789abcdef0123456789abcdef01234567",
		"git+file://C:\\work\\repo dir@0123456789abcdef0123456789abcdef01234567",
		"git+file://\\\\server\\share\\repo dir@0123456789abcdef0123456789abcdef01234567",
		"git+file://..%20literal/repo@0123456789abcdef0123456789abcdef01234567",
		"git+file://foo:bar\\baz@0123456789abcdef0123456789abcdef01234567"
	};
	const char *raw_expected[] = { "../repo dir",
								   "/abs/repo dir",
								   "C:/work/repo dir",
								   "C:\\work\\repo dir",
								   "\\\\server\\share\\repo dir",
								   "..%20literal/repo",
								   "foo:bar\\baz" };
	TestRawPathExpectation colon_backslash =
		test_platform_colon_backslash_raw_path_expectation();
	for (size_t i = 0;
		 i < sizeof(raw_source_texts) / sizeof(raw_source_texts[0]); i++) {
		test_parse_spec(raw_source_texts[i], &spec, "parse raw path spec");
		if (i == 6 &&
			colon_backslash == TEST_RAW_PATH_COLON_BACKSLASH_INVALID) {
			test_prepare_basic_install();
			test_expect_git(test_install_fake(&spec, "lib", &result),
							FUN_PACKAGE_GIT_ERR_INVALID_PATH,
							"Windows colon/backslash raw path invalid");
			test_expect_no_invocations(
				"Windows colon/backslash raw path rejected before git");
			continue;
		}
		test_prepare_basic_install();
		test_expect_git(test_install_fake(&spec, "lib", &result),
						FUN_PACKAGE_GIT_OK, "raw path installs");
		int fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
		test_check(fetch_inv >= 0 && test_arg_is(fetch_inv, 7, raw_expected[i]),
				   "raw path delivered verbatim", raw_expected[i]);
		test_expect_result_commit(&result, g_commit_a, "raw path pin result");
		test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
				   "cleanup raw path vendor", "");
	}
	if (colon_backslash == TEST_RAW_PATH_COLON_BACKSLASH_ACCEPTED) {
		/* Completed in loop above with verbatim check. */
		test_check(1, "Linux colon/backslash raw path accepted", "");
	}

	/* Raw path with spaces/metacharacters; URL with spaces/metacharacters. */
	test_parse_spec(
		"git+file://repo '$;& dir@0123456789abcdef0123456789abcdef01234567",
		&spec, "parse metachar raw path");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "metachar raw path installs");
	test_check_common_command_model("repo '$;& dir", g_commit_a,
									"metachar raw argv");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup metachar raw vendor", "");
	test_parse_spec(
		"https://host/lib '$;&\"name.git@0123456789abcdef0123456789abcdef01234567",
		&spec, "parse metachar URL");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "metachar URL installs");
	int meta_fetch = test_find_invocation(FAKE_KIND_FETCH, 0);
	test_check(meta_fetch >= 0 &&
				   test_arg_is(meta_fetch, 7,
							   "https://host/lib '$;&\"name.git"),
			   "URL metacharacters delivered verbatim", "");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup metachar URL vendor", "");

	/* Allowed reference characters verbatim. */
	test_parse_spec("https://host/lib@feature/x-1.2_3+4", &spec,
					"parse ref with allowed characters");
	test_prepare_basic_install();
	test_fake_set_commit(g_commit_b);
	test_fake_push_ls_empty();
	test_fake_push_ls_line(g_commit_b, "refs/heads/feature/x-1.2_3+4");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "reference characters install");
	test_check_common_command_model("https://host/lib",
									"refs/heads/feature/x-1.2_3+4",
									"reference chars argv");
	int ls_tag = test_find_invocation(FAKE_KIND_LS_REMOTE, 0);
	int ls_branch = test_find_invocation(FAKE_KIND_LS_REMOTE, 1);
	test_check(ls_tag >= 0 &&
				   test_arg_is(ls_tag, 5, "refs/tags/feature/x-1.2_3+4") &&
				   ls_branch >= 0 &&
				   test_arg_is(ls_branch, 5, "refs/heads/feature/x-1.2_3+4"),
			   "reference chars passed verbatim to ls-remote", "");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup ref chars vendor", "");

	/* _at vendor path with spaces and cross-platform metacharacters. */
	const char *meta_vendor = "vendor '$;& dir";
	test_enter_case("work/vendor_meta");
	(void)fun_string_copy(
		"https://host/lib@0123456789abcdef0123456789abcdef01234567", text,
		sizeof(text));
	test_parse_spec(text, &spec, "parse spec for metachar vendor");
	test_prepare_basic_install();
	test_expect_git(test_install_fake_at(&spec, "lib", &result, meta_vendor,
										 (size_t)fun_string_length(meta_vendor),
										 NULL),
					FUN_PACKAGE_GIT_OK, "metachar vendor installs");
	char hash_hex[16];
	fun_package_name_hash_hex("lib", 3, hash_hex);
	char staging[4096];
	size_t staging_len = 0;
	test_check(fun_package_compose_candidate(
				   staging, &staging_len, meta_vendor,
				   (size_t)fun_string_length(meta_vendor), ".fun-stage-", 11,
				   hash_hex, 0) == FUN_PACKAGE_COPY_OK,
			   "compose metachar staging path", "");
	char expected_work[4096];
	test_check(test_join(expected_work, sizeof(expected_work), staging,
						 "/.fun-git"),
			   "compose expected work path", "");
	char expected_gitdir[4200];
	test_check(test_join3(expected_gitdir, sizeof(expected_gitdir),
						  "--git-dir=", expected_work, "/.git"),
			   "compose expected git-dir arg", "");
	char expected_archive_output[4200];
	test_check(test_join3(expected_archive_output,
						  sizeof(expected_archive_output),
						  "--output=", expected_work, "/export.tar"),
			   "compose expected archive output", "");
	int init_inv = test_find_invocation(FAKE_KIND_INIT, 0);
	int fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	int arc_inv = test_find_invocation(FAKE_KIND_ARCHIVE, 0);
	test_check(init_inv >= 0 && test_arg_is(init_inv, 3, "--") &&
				   test_arg_is(init_inv, 4, expected_work),
			   "metachar vendor init argv single verbatim", "");
	test_check(fetch_inv >= 0 && test_arg_is(fetch_inv, 1, expected_gitdir),
			   "metachar vendor fetch --git-dir verbatim", "");
	test_check(arc_inv >= 0 && test_arg_is(arc_inv, 6, expected_archive_output),
			   "metachar vendor archive --output verbatim", "");
	test_expect_file_equals("vendor '$;& dir/lib/arch/x.c", "arch",
							"metachar vendor installed file");

	/* Leading-dash _at vendor path accepted with option termination. */
	test_enter_case("work/vendor_dash");
	test_parse_spec(text, &spec, "parse spec for dash vendor");
	test_prepare_basic_install();
	test_expect_git(test_install_fake_at(&spec, "lib", &result, "-vendor", 7,
										 NULL),
					FUN_PACKAGE_GIT_OK, "leading-dash vendor installs");
	fun_package_name_hash_hex("lib", 3, hash_hex);
	char dash_staging[4096];
	size_t dash_staging_len = 0;
	test_check(fun_package_compose_candidate(
				   dash_staging, &dash_staging_len, "-vendor", 7, ".fun-stage-",
				   11, hash_hex, 0) == FUN_PACKAGE_COPY_OK,
			   "compose dash staging path", "");
	char dash_work[4096];
	test_check(test_join(dash_work, sizeof(dash_work), dash_staging,
						 "/.fun-git"),
			   "compose dash work path", "");
	char dash_gitdir[4200];
	test_check(test_join3(dash_gitdir, sizeof(dash_gitdir),
						  "--git-dir=", dash_work, "/.git"),
			   "compose dash git-dir", "");
	char dash_output[4200];
	test_check(test_join3(dash_output, sizeof(dash_output),
						  "--output=", dash_work, "/export.tar"),
			   "compose dash output", "");
	init_inv = test_find_invocation(FAKE_KIND_INIT, 0);
	fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	arc_inv = test_find_invocation(FAKE_KIND_ARCHIVE, 0);
	test_check(init_inv >= 0 && test_arg_is(init_inv, 3, "--") &&
				   test_arg_is(init_inv, 4, dash_work),
			   "dash vendor init uses -- termination", "");
	test_check(fetch_inv >= 0 && test_arg_is(fetch_inv, 1, dash_gitdir) &&
				   test_arg_is(fetch_inv, 6, "--"),
			   "dash vendor fetch uses option=value and --", "");
	test_check(arc_inv >= 0 && test_arg_is(arc_inv, 6, dash_output),
			   "dash vendor archive uses option=value", "");
	test_expect_file_equals("-vendor/lib/arch/x.c", "arch",
							"dash vendor installed file");

	/* Reserved device name component is allowed in raw path validation. */
	test_enter_case("work/reserved_path");
	test_parse_spec(
		"git+file://dir/CON@0123456789abcdef0123456789abcdef01234567", &spec,
		"parse reserved-name raw path");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK,
					"reserved-name raw path accepted by path rules");
	fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	test_check(fetch_inv >= 0 && test_arg_is(fetch_inv, 7, "dir/CON"),
			   "reserved-name raw path delivered verbatim", "");

	test_group_end("Git schemes, raw paths, argv, and vendor paths");
}

/* ─── Group: raw-path rules and URL locator limits ────────────────── */

static void test_git_raw_path_rules_and_limits(void)
{
	test_group_begin();
	test_enter_case("work/rawrules");
	FunPackageGitResult result;

	const char *invalid_paths[] = {
		"git+file://-repo",
		"git+file://--upload-pack=evil",
		"git+file://caf\xC3\xA9/repo",
		"git+file://bad\xFFpath",
	};
	for (size_t i = 0; i < sizeof(invalid_paths) / sizeof(invalid_paths[0]);
		 i++) {
		FunDepSpec spec;
		test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_GIT_FILE,
							  FUN_DEP_SPEC_TRANSPORT_GIT, invalid_paths[i],
							  (size_t)fun_string_length(invalid_paths[i]), 0,
							  NULL, 0, 0, NULL);
		test_prepare_basic_install();
		test_expect_git(test_install_fake(&spec, "lib", &result),
						FUN_PACKAGE_GIT_ERR_INVALID_PATH,
						"invalid raw path rejected");
		test_expect_no_invocations("invalid raw path makes no invocations");
		test_expect_kind("vendor", TEST_PATH_MISSING,
						 "invalid raw path creates no vendor");
	}

	/* Embedded NUL in raw path -> invalid-path. */
	char nul_source[32];
	(void)fun_string_copy("git+file://a", nul_source, sizeof(nul_source));
	nul_source[12] = '\0';
	nul_source[13] = 'b';
	nul_source[14] = '\0';
	FunDepSpec nul_spec;
	test_make_direct_spec(&nul_spec, FUN_DEP_SPEC_SCHEME_GIT_FILE,
						  FUN_DEP_SPEC_TRANSPORT_GIT, nul_source, 14, 0, NULL,
						  0, 0, NULL);
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&nul_spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_PATH,
					"raw path embedded NUL rejected");
	test_expect_no_invocations("raw NUL makes no invocations");

	/* Oversized raw payload 4096 -> path-too-long before git. */
	char payload[4200];
	char source[4200];
	char text[4200];
	test_check(test_repeat_text(payload, sizeof(payload), "a", 4096),
			   "build oversized raw payload", "");
	test_check(test_join(source, sizeof(source), "git+file://", payload),
			   "build oversized raw source", "");
	FunDepSpec large_spec;
	test_make_direct_spec(&large_spec, FUN_DEP_SPEC_SCHEME_GIT_FILE,
						  FUN_DEP_SPEC_TRANSPORT_GIT, source,
						  (size_t)fun_string_length(source), 0, NULL, 0, 0,
						  NULL);
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&large_spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG,
					"oversized raw path rejected");
	test_expect_no_invocations("oversized raw path makes no invocations");

	/* Oversized raw path with Windows-invalid syntax still length error. */
	char syntax_payload[4200];
	test_check(test_repeat_text(syntax_payload, sizeof(syntax_payload), "a",
								4096),
			   "build oversized syntax payload", "");
	syntax_payload[20] = '<';
	test_check(test_join(source, sizeof(source), "git+file://", syntax_payload),
			   "build oversized syntax source", "");
	test_make_direct_spec(&large_spec, FUN_DEP_SPEC_SCHEME_GIT_FILE,
						  FUN_DEP_SPEC_TRANSPORT_GIT, source,
						  (size_t)fun_string_length(source), 0, NULL, 0, 0,
						  NULL);
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&large_spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG,
					"length checked before platform syntax");
	test_expect_no_invocations("oversized syntax path makes no invocations");

	/* Component over 255 bytes -> path-too-long. */
	char component[4200];
	test_check(test_repeat_text(component, sizeof(component), "a", 256),
			   "build oversized component", "");
	test_check(test_join(source, sizeof(source), "git+file://", component),
			   "build oversized component source", "");
	test_make_direct_spec(&large_spec, FUN_DEP_SPEC_SCHEME_GIT_FILE,
						  FUN_DEP_SPEC_TRANSPORT_GIT, source,
						  (size_t)fun_string_length(source), 0, NULL, 0, 0,
						  NULL);
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&large_spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG,
					"overlong raw path component rejected");
	test_expect_no_invocations("overlong component makes no invocations");

	/* Module defects precede shared length checks. */
	char dash_payload[4200];
	test_check(test_repeat_text(dash_payload, sizeof(dash_payload), "a", 4095),
			   "build leading-dash oversized payload", "");
	dash_payload[0] = '-';
	test_check(test_join(source, sizeof(source), "git+file://", dash_payload),
			   "build leading-dash oversized source", "");
	test_make_direct_spec(&large_spec, FUN_DEP_SPEC_SCHEME_GIT_FILE,
						  FUN_DEP_SPEC_TRANSPORT_GIT, source,
						  (size_t)fun_string_length(source), 0, NULL, 0, 0,
						  NULL);
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&large_spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_PATH,
					"leading dash precedes raw length check");
	test_expect_no_invocations("leading-dash oversized no invocations");

	char utf8_payload[4200];
	test_check(test_repeat_text(utf8_payload, sizeof(utf8_payload), "a", 4096),
			   "build non-ASCII oversized payload", "");
	utf8_payload[12] = (char)0xC3;
	utf8_payload[13] = (char)0xA9;
	test_check(test_join(source, sizeof(source), "git+file://", utf8_payload),
			   "build non-ASCII oversized source", "");
	test_make_direct_spec(&large_spec, FUN_DEP_SPEC_SCHEME_GIT_FILE,
						  FUN_DEP_SPEC_TRANSPORT_GIT, source,
						  (size_t)fun_string_length(source), 0, NULL, 0, 0,
						  NULL);
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&large_spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_PATH,
					"non-ASCII raw path precedes length check");
	test_expect_no_invocations("non-ASCII oversized no invocations");

	/* Windows-specific raw path syntax rejection. */
	TestExpectation win_syntax =
		test_platform_expect(TEST_EXPECT_RAW_WINDOWS_SYNTAX);
	if (win_syntax.applicable) {
		const char *win_invalid[] = { "git+file://bad\x01path",
									  "git+file://bad<path",
									  "git+file://bad>path",
									  "git+file://bad\"path",
									  "git+file://bad|path",
									  "git+file://bad?path",
									  "git+file://bad*path",
									  "git+file://foo:bar",
									  "git+file://\\\\?\\C:\\x",
									  "git+file://\\\\?\\UNC\\server\\share\\x",
									  "git+file://\\\\.\\pipe\\x" };
		for (size_t i = 0; i < sizeof(win_invalid) / sizeof(win_invalid[0]);
			 i++) {
			FunDepSpec win_spec;
			test_make_direct_spec(&win_spec, FUN_DEP_SPEC_SCHEME_GIT_FILE,
								  FUN_DEP_SPEC_TRANSPORT_GIT, win_invalid[i],
								  (size_t)fun_string_length(win_invalid[i]), 0,
								  NULL, 0, 0, NULL);
			test_prepare_basic_install();
			test_expect_git(test_install_fake(&win_spec, "lib", &result),
							win_syntax.expected, "Windows raw syntax rejected");
			test_expect_no_invocations(
				"Windows raw syntax makes no invocations");
		}
	}

	/* Non-ASCII URL locator and vendor path rejected. */
	FunDepSpec spec;
	test_parse_spec("https://host/caf\xC3\xA9", &spec, "parse non-ASCII URL");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_PATH,
					"non-ASCII URL locator rejected");
	test_expect_no_invocations("non-ASCII URL makes no invocations");

	char url_utf8[4200];
	test_check(test_repeat_text(url_utf8, sizeof(url_utf8), "a", 4096),
			   "build oversized non-ASCII URL buffer", "");
	(void)fun_string_copy("https://host/", url_utf8, sizeof(url_utf8));
	url_utf8[13] = (char)0xC3;
	url_utf8[14] = (char)0xA9;
	FunDepSpec url_spec;
	test_make_direct_spec(&url_spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, url_utf8, 4096, 0, NULL,
						  0, 0, NULL);
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&url_spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_PATH,
					"non-ASCII URL precedes length check");
	test_expect_no_invocations("non-ASCII oversized URL no invocations");

	/* URL locator 4096 -> path-too-long; 4095 accepted with commit pin. */
	char fill_4096[4300];
	test_check(test_repeat_text(fill_4096, sizeof(fill_4096), "a", 4083),
			   "build 4096 URL fill", "");
	char url_4096[4300];
	test_check(test_join(url_4096, sizeof(url_4096), "https://host/",
						 fill_4096),
			   "build 4096 URL locator", "");
	test_check(fun_string_length(url_4096) == 4096, "4096 locator length", "");
	test_check(test_join(text, sizeof(text), url_4096, "@") &&
				   test_join(text, sizeof(text), text, g_commit_a),
			   "build 4096 URL input", "");
	FunDepSpec url_4096_spec;
	test_parse_spec(text, &url_4096_spec, "parse 4096 URL locator");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&url_4096_spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG,
					"4096-byte URL locator rejected");
	test_expect_no_invocations("4096 URL makes no invocations");

	char fill_4095[4300];
	test_check(test_repeat_text(fill_4095, sizeof(fill_4095), "a", 4082),
			   "build 4095 URL fill", "");
	char url_4095[4300];
	test_check(test_join(url_4095, sizeof(url_4095), "https://host/",
						 fill_4095),
			   "build 4095 URL locator", "");
	test_check(fun_string_length(url_4095) == 4095, "4095 locator length", "");
	test_check(test_join(text, sizeof(text), url_4095, "@") &&
				   test_join(text, sizeof(text), text, g_commit_a),
			   "build 4095 URL input", "");
	FunDepSpec url_4095_spec;
	test_parse_spec(text, &url_4095_spec, "parse 4095 URL locator");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&url_4095_spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "4095-byte URL locator accepted");
	int fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	test_check(fetch_inv >= 0 &&
				   fun_string_length(test_fake_arg(fetch_inv, 7)) == 4095 &&
				   fun_memory_compare((void *)test_fake_arg(fetch_inv, 7),
									  (void *)url_4095, 4095)
						   .value == 0,
			   "4095-byte URL delivered verbatim", "");
	test_expect_result_commit(&result, g_commit_a, "4095 URL commit result");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup 4095 URL vendor", "");

	/* Non-ASCII and oversized vendor path checks. */
	const char *non_ascii_vendor = "vendor caf\xC3\xA9";
	test_parse_spec("https://host/lib@0123456789abcdef0123456789abcdef01234567",
					&spec, "parse spec for vendor path validation");
	test_prepare_basic_install();
	test_expect_git(
		test_install_fake_at(&spec, "lib", &result, non_ascii_vendor,
							 (size_t)fun_string_length(non_ascii_vendor), NULL),
		FUN_PACKAGE_GIT_ERR_INVALID_PATH, "non-ASCII vendor path rejected");
	test_expect_no_invocations("non-ASCII vendor makes no invocations");

	char bad_vendor[4300];
	test_check(test_repeat_text(bad_vendor, sizeof(bad_vendor), "v", 4100),
			   "build oversized vendor buffer", "");
	bad_vendor[10] = (char)0xC3;
	test_prepare_basic_install();
	test_expect_git(test_install_fake_at(&spec, "lib", &result, bad_vendor,
										 4100, NULL),
					FUN_PACKAGE_GIT_ERR_INVALID_PATH,
					"non-ASCII vendor precedes length check");
	test_expect_no_invocations("non-ASCII oversized vendor no invocations");
	test_check(test_repeat_text(bad_vendor, sizeof(bad_vendor), "v", 4100),
			   "rebuild ASCII oversized vendor", "");
	test_prepare_basic_install();
	test_expect_git(
		test_install_fake_at(&spec, "lib", &result, bad_vendor, 4100, NULL),
		FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG, "oversized vendor path rejected");
	test_expect_no_invocations("oversized vendor makes no invocations");

	test_group_end("Git raw-path rules and URL locator limits");
}

/* ─── Group: destination checks and composed path overflow ───────── */

static void test_git_destination_and_order(void)
{
	test_group_begin();
	FunDepSpec spec;
	FunPackageGitResult result;

	/* Invalid name precedes non-directory destination. */
	test_enter_case("work/order_name_dest");
	test_prepare_basic_install();
	test_parse_spec("https://host/lib@0123456789abcdef0123456789abcdef01234567",
					&spec, "parse spec for name/destination order");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "make vendor for order test", "");
	test_write_text("vendor/.fun-x", "keep");
	test_expect_git(test_install_fake(&spec, ".fun-x", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_NAME,
					"invalid name precedes destination check");
	test_expect_no_invocations("name/destination order no invocations");
	test_expect_file_equals("vendor/.fun-x", "keep",
							"destination entry untouched on name error");

	/* Vendor itself is a regular file. */
	test_enter_case("work/dest_vendor_file");
	test_prepare_basic_install();
	test_parse_spec("https://host/lib", &spec, "parse abs spec dest file");
	test_write_text("vendor", "notdir");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION,
					"vendor regular file invalid destination");
	test_expect_no_invocations("vendor file checked before resolution");
	test_expect_file_equals("vendor", "notdir", "vendor file untouched");
	test_expect_result_cleared(&result, "destination failure clears result");

	/* Destination exists as regular file. */
	test_enter_case("work/dest_regular_file");
	test_prepare_basic_install();
	test_parse_spec("https://host/lib", &spec, "parse abs spec dest regular");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "make vendor dir", "");
	test_write_text("vendor/lib", "oldfile");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION,
					"regular file destination rejected");
	test_expect_no_invocations("destination file checked before resolution");
	test_expect_file_equals("vendor/lib", "oldfile",
							"destination file untouched");
	test_expect_no_dot_fun_entries("no staging on destination rejection");

	/* Destination is a directory link (symlink or junction). */
	test_enter_case("work/dest_link");
	test_prepare_basic_install();
	test_parse_spec("https://host/lib", &spec, "parse abs spec dest link");
	test_check(test_platform_make_dirs("link-target") == TEST_STATUS_OK,
			   "make link target", "");
	test_write_text("link-target/target.txt", "target");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "make vendor for link", "");
	TestCreateResult link_result =
		test_platform_create_dir_link("vendor/lib", "link-target");
	test_check(link_result.status == TEST_STATUS_OK,
			   "create destination directory link", "");
	if (link_result.status == TEST_STATUS_OK) {
		test_expect_git(test_install_fake(&spec, "lib", &result),
						FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION,
						"directory link destination rejected");
		test_expect_no_invocations(
			"link destination checked before resolution");
		test_expect_kind("vendor/lib", TEST_PATH_SYMLINK_OR_REPARSE,
						 "destination link untouched");
		test_expect_file_equals("link-target/target.txt", "target",
								"link target untouched");
		test_expect_no_dot_fun_entries("no staging on link rejection");
	}

	/* Vendor itself is a directory link. */
	test_enter_case("work/vendor_link");
	test_prepare_basic_install();
	test_parse_spec("https://host/lib", &spec, "parse abs spec vendor link");
	test_check(test_platform_make_dirs("link-target") == TEST_STATUS_OK,
			   "make vendor link target", "");
	test_write_text("link-target/target.txt", "target");
	link_result = test_platform_create_dir_link("vendor", "link-target");
	test_check(link_result.status == TEST_STATUS_OK,
			   "create vendor directory link", "");
	if (link_result.status == TEST_STATUS_OK) {
		test_expect_git(test_install_fake(&spec, "lib", &result),
						FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION,
						"linked vendor rejected");
		test_expect_no_invocations("linked vendor checked before resolution");
		test_expect_kind("vendor", TEST_PATH_SYMLINK_OR_REPARSE,
						 "vendor link untouched");
		test_expect_file_equals("link-target/target.txt", "target",
								"vendor link target untouched");
	}

	/* Fake FUN_PACKAGE_ENTRY_OTHER for vendor and destination. */
	test_enter_case("work/dest_other_vendor");
	test_prepare_basic_install();
	test_parse_spec("https://host/lib", &spec, "parse abs spec other vendor");
	g_fs_entry_force = 1;
	(void)fun_string_copy("vendor", g_fs_entry_path, sizeof(g_fs_entry_path));
	g_fs_entry_kind = FUN_PACKAGE_ENTRY_OTHER;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION,
					"vendor OTHER entry rejected");
	test_expect_no_invocations("vendor OTHER checked before resolution");
	test_expect_kind("vendor", TEST_PATH_MISSING, "vendor OTHER no mutation");

	test_enter_case("work/dest_other_dest");
	test_prepare_basic_install();
	test_parse_spec("https://host/lib", &spec, "parse abs spec other dest");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "make vendor for OTHER dest", "");
	g_fs_entry_force = 1;
	(void)fun_string_copy("vendor/lib", g_fs_entry_path,
						  sizeof(g_fs_entry_path));
	g_fs_entry_kind = FUN_PACKAGE_ENTRY_OTHER;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_DESTINATION,
					"destination OTHER entry rejected");
	test_expect_no_invocations("destination OTHER checked before resolution");
	test_expect_kind("vendor/lib", TEST_PATH_MISSING,
					 "destination OTHER leaves entry absent");
	test_expect_no_dot_fun_entries("destination OTHER no staging");

	/* Maximum module-composed temp child path overflow. */
	test_enter_case("work/max_child_overflow");
	test_prepare_basic_install();
	test_parse_spec("https://host/lib@0123456789abcdef0123456789abcdef01234567",
					&spec, "parse spec for max child overflow");
	char segment[256];
	test_check(test_repeat_text(segment, sizeof(segment), "a", 100),
			   "build 100-byte vendor segment", "");
	char vendor_path[4300];
	(void)fun_string_copy("", vendor_path, sizeof(vendor_path));
	for (int i = 0; i < 40; i++) {
		char temp_vendor[4300];
		if (!test_join(temp_vendor, sizeof(temp_vendor), vendor_path,
					   segment) ||
			!test_join(temp_vendor, sizeof(temp_vendor), temp_vendor, "/"))
			break;
		(void)fun_string_copy(temp_vendor, vendor_path, sizeof(vendor_path));
	}
	char tail[32];
	test_check(test_repeat_text(tail, sizeof(tail), "b", 10),
			   "build vendor tail", "");
	test_check(test_join(vendor_path, sizeof(vendor_path), vendor_path, tail),
			   "build 4050-byte vendor path", "");
	test_check(fun_string_length(vendor_path) == 4050,
			   "vendor path length 4050", "");
	test_expect_git(test_install_fake_at(&spec, "mylib", &result, vendor_path,
										 (size_t)fun_string_length(vendor_path),
										 NULL),
					FUN_PACKAGE_GIT_ERR_PATH_TOO_LONG,
					"max composed temp child overflow rejected");
	test_expect_no_invocations("max child overflow makes no invocations");
	int vendor_entry_found = 0;
	TestStatus vendor_dir_status =
		test_platform_dir_has_prefix(".", "a", &vendor_entry_found);
	test_check(vendor_dir_status == TEST_STATUS_OK && !vendor_entry_found,
			   "max child overflow creates no vendor", "");

	test_group_end("Git destination checks and composed path overflow");
}

/* ─── Group: reference resolution ────────────────────────────────── */

static void test_git_resolution(void)
{
	test_group_begin();
	test_enter_case("work/resolve");
	FunDepSpec spec;
	FunPackageGitResult result;

	/* Absent reference resolves HEAD. */
	test_parse_spec("https://host/lib", &spec, "parse absent ref");
	test_prepare_basic_install();
	test_fake_push_ls_line(g_commit_a, "HEAD");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "absent reference resolves HEAD");
	test_expect_result_commit(&result, g_commit_a, "absent ref commit");
	test_check_common_command_model("https://host/lib", "HEAD",
									"absent ref argv");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup absent ref vendor", "");

	/* Commit pin lowercase and uppercase, no lookup. */
	test_parse_spec("https://host/lib@0123456789abcdef0123456789abcdef01234567",
					&spec, "parse lowercase commit pin");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "lowercase commit pin installs");
	test_expect_result_commit(&result, g_commit_a, "lowercase pin commit");
	test_check(g_git.kind_counts[FAKE_KIND_LS_REMOTE] == 0,
			   "lowercase pin skips ls-remote", "");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup lowercase pin vendor", "");

	char pin_text[128];
	test_check(test_join(pin_text, sizeof(pin_text), "https://host/lib@",
						 g_commit_upper),
			   "build uppercase pin spec", "");
	test_parse_spec(pin_text, &spec, "parse uppercase commit pin");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "uppercase commit pin installs");
	test_expect_result_commit(&result, g_commit_a,
							  "uppercase pin normalized lowercase");
	test_check(g_git.kind_counts[FAKE_KIND_LS_REMOTE] == 0,
			   "uppercase pin skips ls-remote", "");
	int fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	test_check(fetch_inv >= 0 && test_arg_is(fetch_inv, 8, g_commit_a),
			   "uppercase pin fetch selector lowercase", "");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup uppercase pin vendor", "");

	/* Lightweight tag (tag query then empty peel query). */
	test_parse_spec("https://host/lib@v1-light", &spec,
					"parse lightweight tag spec");
	test_prepare_basic_install();
	test_fake_push_ls_line(g_commit_a, "refs/tags/v1-light");
	test_fake_push_ls_empty();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "lightweight tag installs");
	test_expect_result_commit(&result, g_commit_a, "lightweight tag commit");
	test_check(g_git.kind_counts[FAKE_KIND_LS_REMOTE] == 2,
			   "lightweight tag runs tag and peel lookups", "");
	int ls0 = test_find_invocation(FAKE_KIND_LS_REMOTE, 0);
	int ls1 = test_find_invocation(FAKE_KIND_LS_REMOTE, 1);
	test_check(ls0 >= 0 && test_arg_is(ls0, 5, "refs/tags/v1-light") &&
				   ls1 >= 0 && test_arg_is(ls1, 5, "refs/tags/v1-light^{}"),
			   "lightweight tag lookup patterns", "");
	fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	test_check(fetch_inv >= 0 &&
				   test_arg_is(fetch_inv, 8, "refs/tags/v1-light"),
			   "lightweight tag fetch selector", "");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup lightweight tag vendor", "");

	/* Annotated tag peeled to target commit. */
	test_parse_spec("https://host/lib@v1-ann", &spec,
					"parse annotated tag spec");
	test_prepare_basic_install();
	test_fake_push_ls_line(g_commit_c, "refs/tags/v1-ann");
	test_fake_push_ls_line(g_commit_a, "refs/tags/v1-ann^{}");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "annotated tag installs");
	test_expect_result_commit(&result, g_commit_a, "annotated tag peeled");
	ls0 = test_find_invocation(FAKE_KIND_LS_REMOTE, 0);
	ls1 = test_find_invocation(FAKE_KIND_LS_REMOTE, 1);
	test_check(ls0 >= 0 && test_arg_is(ls0, 5, "refs/tags/v1-ann") &&
				   ls1 >= 0 && test_arg_is(ls1, 5, "refs/tags/v1-ann^{}"),
			   "annotated tag peel pattern", "");
	fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	test_check(fetch_inv >= 0 && test_arg_is(fetch_inv, 8, "refs/tags/v1-ann"),
			   "annotated tag fetch selector", "");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup annotated tag vendor", "");

	/* Branch-only resolution after empty tag query. */
	test_parse_spec("https://host/lib@feature/x", &spec, "parse branch spec");
	test_prepare_basic_install();
	test_fake_set_commit(g_commit_b);
	test_fake_push_ls_empty();
	test_fake_push_ls_line(g_commit_b, "refs/heads/feature/x");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "branch installs");
	test_expect_result_commit(&result, g_commit_b, "branch commit");
	ls0 = test_find_invocation(FAKE_KIND_LS_REMOTE, 0);
	ls1 = test_find_invocation(FAKE_KIND_LS_REMOTE, 1);
	test_check(ls0 >= 0 && test_arg_is(ls0, 5, "refs/tags/feature/x") &&
				   ls1 >= 0 && test_arg_is(ls1, 5, "refs/heads/feature/x"),
			   "branch lookup patterns", "");
	fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	test_check(fetch_inv >= 0 &&
				   test_arg_is(fetch_inv, 8, "refs/heads/feature/x"),
			   "branch fetch selector", "");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup branch vendor", "");

	/* Tag wins over branch. */
	test_parse_spec("https://host/lib@both", &spec, "parse tag precedence");
	test_prepare_basic_install();
	test_fake_set_commit(g_commit_c);
	test_fake_push_ls_line(g_commit_c, "refs/tags/both");
	test_fake_push_ls_empty();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "tag precedence installs");
	test_expect_result_commit(&result, g_commit_c, "tag precedence commit");
	test_check(g_git.kind_counts[FAKE_KIND_LS_REMOTE] == 2,
			   "tag precedence skips branch lookup", "");
	fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	test_check(fetch_inv >= 0 && test_arg_is(fetch_inv, 8, "refs/tags/both"),
			   "tag precedence fetch selector", "");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup tag precedence vendor", "");

	/* Missing reference with exit 0 empty output preserves destination. */
	test_enter_case("work/resolve_missing");
	test_prepare_basic_install();
	test_check(test_platform_make_dirs("vendor/mylib") == TEST_STATUS_OK,
			   "make existing dest for missing ref", "");
	test_write_text("vendor/mylib/keep.txt", "keep");
	test_parse_spec("https://host/lib@missing", &spec,
					"parse missing ref spec");
	test_fake_push_ls_empty();
	test_fake_push_ls_empty();
	test_expect_git(test_install_fake(&spec, "mylib", &result),
					FUN_PACKAGE_GIT_ERR_REFERENCE,
					"missing reference is resolution error");
	test_expect_result_cleared(&result, "missing ref clears result");
	test_check(g_git.kind_counts[FAKE_KIND_LS_REMOTE] == 2,
			   "missing ref query count", "");
	test_expect_file_equals("vendor/mylib/keep.txt", "keep",
							"missing ref preserves destination");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup resolve_missing vendor", "");
	test_enter_case("work/resolve");

	/* Non-hex 40-character reference resolved as name. */
	char long_name[64];
	test_check(test_repeat_text(long_name, sizeof(long_name), "g", 40),
			   "build 40-char non-hex ref", "");
	test_check(test_join(pin_text, sizeof(pin_text), "https://host/lib@",
						 long_name),
			   "build non-hex 40 ref spec", "");
	test_parse_spec(pin_text, &spec, "parse non-hex 40-char ref");
	char expected_branch[128];
	test_check(test_join(expected_branch, sizeof(expected_branch),
						 "refs/heads/", long_name),
			   "build expected non-hex branch", "");
	test_prepare_basic_install();
	test_fake_set_commit(g_commit_b);
	test_fake_push_ls_empty();
	test_fake_push_ls_line(g_commit_b, expected_branch);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "non-hex 40-char ref resolved as name");
	test_expect_result_commit(&result, g_commit_b,
							  "non-hex 40-char ref commit");
	fetch_inv = test_find_invocation(FAKE_KIND_FETCH, 0);
	test_check(fetch_inv >= 0 && test_arg_is(fetch_inv, 8, expected_branch),
			   "non-hex 40-char fetch selector", "");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup non-hex 40 vendor", "");

	/* Malformed ls-remote outputs -> reference error. */
	char line[256];
	test_parse_spec("https://host/lib@v1", &spec, "parse ref for malformed");
	struct {
		const char *label;
		int mode;
	} malformed_cases[] = {
		{ "ls-remote CR rejected", 0 },
		{ "ls-remote missing LF rejected", 1 },
		{ "ls-remote extra line rejected", 2 },
		{ "ls-remote wrong refname rejected", 3 },
	};
	for (size_t i = 0; i < sizeof(malformed_cases) / sizeof(malformed_cases[0]);
		 i++) {
		test_prepare_basic_install();
		if (malformed_cases[i].mode == 0) {
			test_check(test_join(line, sizeof(line), g_commit_a,
								 "\trefs/tags/v1\r\n"),
					   "build CR ls output", "");
			test_fake_push_ls_text(line);
		} else if (malformed_cases[i].mode == 1) {
			test_check(test_join(line, sizeof(line), g_commit_a,
								 "\trefs/tags/v1"),
					   "build no-LF ls output", "");
			test_fake_push_ls_text(line);
		} else if (malformed_cases[i].mode == 2) {
			char one_line[128];
			test_check(test_join(one_line, sizeof(one_line), g_commit_a,
								 "\trefs/tags/v1\n") &&
						   test_join(line, sizeof(line), one_line, one_line),
					   "build extra-line ls output", "");
			test_fake_push_ls_text(line);
		} else {
			test_check(test_join(line, sizeof(line), g_commit_a,
								 "\trefs/heads/v1\n"),
					   "build wrong-ref ls output", "");
			test_fake_push_ls_text(line);
		}
		test_expect_git(test_install_fake(&spec, "lib", &result),
						FUN_PACKAGE_GIT_ERR_REFERENCE,
						malformed_cases[i].label);
		test_expect_result_cleared(&result, "malformed output clears result");
		test_expect_kind("vendor", TEST_PATH_MISSING,
						 "malformed output leaves vendor absent");
	}

	/* Nonzero ls-remote exit -> reference error. */
	test_prepare_basic_install();
	test_fake_push_ls_exit(1);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_REFERENCE,
					"ls-remote nonzero exit rejected");
	test_expect_result_cleared(&result, "ls-remote exit clears result");

	test_group_end("Git reference resolution");
}

/* ─── Group: per-phase error mapping and rev-parse verification ──── */

static void test_git_phase_errors(void)
{
	test_group_begin();
	test_enter_case("work/phases");
	FunDepSpec pin_spec;
	FunDepSpec abs_spec;
	test_parse_spec("https://host/lib@0123456789abcdef0123456789abcdef01234567",
					&pin_spec, "parse pin spec for phase errors");
	test_parse_spec("https://host/lib", &abs_spec,
					"parse abs spec for phase errors");
	FunPackageGitResult result;

	struct {
		const char *label;
		FunPackageGitError injected;
		int exit_code;
		FunPackageGitError expected_reference;
		FunPackageGitError expected_fetch;
		FunPackageGitError expected_archive;
	} cases[] = {
		{ "GIT_NOT_FOUND preserved", FUN_PACKAGE_GIT_ERR_GIT_NOT_FOUND, 0,
		  FUN_PACKAGE_GIT_ERR_GIT_NOT_FOUND, FUN_PACKAGE_GIT_ERR_GIT_NOT_FOUND,
		  FUN_PACKAGE_GIT_ERR_GIT_NOT_FOUND },
		{ "ops IO mapped to phase category", FUN_PACKAGE_GIT_ERR_IO, 0,
		  FUN_PACKAGE_GIT_ERR_REFERENCE, FUN_PACKAGE_GIT_ERR_FETCH,
		  FUN_PACKAGE_GIT_ERR_ARCHIVE },
		{ "OUT_OF_MEMORY preserved", FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY, 0,
		  FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY, FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY,
		  FUN_PACKAGE_GIT_ERR_OUT_OF_MEMORY },
		{ "nonzero exit mapped to phase category", FUN_PACKAGE_GIT_OK, 1,
		  FUN_PACKAGE_GIT_ERR_REFERENCE, FUN_PACKAGE_GIT_ERR_FETCH,
		  FUN_PACKAGE_GIT_ERR_ARCHIVE },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		/* ls-remote phase (absent reference). */
		test_prepare_basic_install();
		if (cases[i].injected != FUN_PACKAGE_GIT_OK)
			test_fake_push_ls_error(cases[i].injected);
		else
			test_fake_push_ls_exit(cases[i].exit_code);
		test_expect_git(test_install_fake(&abs_spec, "lib", &result),
						cases[i].expected_reference, cases[i].label);
		test_expect_result_cleared(&result, "ls phase failure clears result");
		test_expect_kind("vendor", TEST_PATH_MISSING,
						 "ls phase failure leaves vendor absent");

		/* init phase. */
		test_prepare_basic_install();
		if (cases[i].injected != FUN_PACKAGE_GIT_OK)
			g_git.kind_error[FAKE_KIND_INIT] = cases[i].injected;
		else
			g_git.kind_exit[FAKE_KIND_INIT] = cases[i].exit_code;
		test_expect_git(test_install_fake(&pin_spec, "lib", &result),
						cases[i].expected_archive, cases[i].label);
		test_expect_result_cleared(&result, "init failure clears result");
		test_expect_kind("vendor", TEST_PATH_MISSING,
						 "init failure cleanup removes vendor");

		/* fetch phase. */
		test_prepare_basic_install();
		if (cases[i].injected != FUN_PACKAGE_GIT_OK)
			g_git.kind_error[FAKE_KIND_FETCH] = cases[i].injected;
		else
			g_git.kind_exit[FAKE_KIND_FETCH] = cases[i].exit_code;
		test_expect_git(test_install_fake(&pin_spec, "lib", &result),
						cases[i].expected_fetch, cases[i].label);
		test_expect_result_cleared(&result, "fetch failure clears result");
		test_expect_kind("vendor", TEST_PATH_MISSING,
						 "fetch failure cleanup removes vendor");

		/* rev-parse phase. */
		test_prepare_basic_install();
		if (cases[i].injected != FUN_PACKAGE_GIT_OK)
			g_git.kind_error[FAKE_KIND_REV_PARSE] = cases[i].injected;
		else
			g_git.kind_exit[FAKE_KIND_REV_PARSE] = cases[i].exit_code;
		test_expect_git(test_install_fake(&pin_spec, "lib", &result),
						cases[i].expected_fetch, cases[i].label);
		test_expect_result_cleared(&result, "rev failure clears result");
		test_expect_kind("vendor", TEST_PATH_MISSING,
						 "rev failure cleanup removes vendor");

		/* archive phase. */
		test_prepare_basic_install();
		if (cases[i].injected != FUN_PACKAGE_GIT_OK)
			g_git.kind_error[FAKE_KIND_ARCHIVE] = cases[i].injected;
		else
			g_git.kind_exit[FAKE_KIND_ARCHIVE] = cases[i].exit_code;
		test_expect_git(test_install_fake(&pin_spec, "lib", &result),
						cases[i].expected_archive, cases[i].label);
		test_expect_result_cleared(&result, "archive failure clears result");
		test_expect_kind("vendor", TEST_PATH_MISSING,
						 "archive failure cleanup removes vendor");
	}

	/* rev-parse uppercase normalized and compared to resolved commit. */
	test_prepare_basic_install();
	g_git.rev_override = 1;
	test_check(test_join(g_git.rev_data, sizeof(g_git.rev_data), g_commit_upper,
						 "\n"),
			   "build uppercase rev-parse output", "");
	g_git.rev_length = 41;
	test_expect_git(test_install_fake(&pin_spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "rev-parse uppercase normalized match");
	test_expect_result_commit(&result, g_commit_a,
							  "rev-parse uppercase result commit");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup rev uppercase vendor", "");

	/* rev-parse mismatch -> fetch error, no extraction. */
	test_prepare_basic_install();
	test_check(test_platform_make_dirs("vendor/mylib") == TEST_STATUS_OK,
			   "make dest for rev mismatch", "");
	test_write_text("vendor/mylib/keep.txt", "keep");
	g_git.rev_override = 1;
	test_check(test_join(g_git.rev_data, sizeof(g_git.rev_data), g_commit_b,
						 "\n"),
			   "build mismatch rev output", "");
	g_git.rev_length = 41;
	test_expect_git(test_install_fake(&pin_spec, "mylib", &result),
					FUN_PACKAGE_GIT_ERR_FETCH,
					"rev-parse mismatch rejected as fetch error");
	test_expect_result_cleared(&result, "rev mismatch clears result");
	test_expect_file_equals("vendor/mylib/keep.txt", "keep",
							"rev mismatch preserves destination");
	test_expect_no_dot_fun_entries("rev mismatch cleans staging");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup rev mismatch vendor", "");

	const char *malformed_rev[] = {
		"short\n",
		"0123456789abcdef0123456789abcdef01234567\r\n",
		"0123456789abcdef0123456789abcdef01234567",
	};
	const size_t malformed_rev_lengths[] = { 6, 42, 40 };
	for (size_t i = 0; i < sizeof(malformed_rev) / sizeof(malformed_rev[0]);
		 i++) {
		test_prepare_basic_install();
		g_git.rev_override = 1;
		(void)fun_memory_copy((void *)malformed_rev[i], g_git.rev_data,
							  malformed_rev_lengths[i]);
		g_git.rev_data[malformed_rev_lengths[i]] = '\0';
		g_git.rev_length = malformed_rev_lengths[i];
		test_expect_git(test_install_fake(&pin_spec, "lib", &result),
						FUN_PACKAGE_GIT_ERR_FETCH,
						"malformed rev-parse output rejected");
		test_expect_kind("vendor", TEST_PATH_MISSING,
						 "malformed rev output cleanup");
	}

	/* Simulated git-internal path overflow: failure after staging maps to
	 * the phase error and cleans staging/vendor. */
	test_prepare_basic_install();
	g_git.kind_exit[FAKE_KIND_INIT] = 1;
	test_expect_git(test_install_fake(&pin_spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_ARCHIVE,
					"git-internal path failure maps to phase error");
	test_expect_result_cleared(&result, "internal path failure clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "git-internal path failure cleans staging and vendor");

	test_group_end("Git per-phase error mapping and rev-parse verification");
}

/* ─── Real local git fixtures ────────────────────────────────────── */

static int test_git_exec(const char *const *args, char *out, size_t out_cap,
						 size_t *out_len, char *err, size_t err_cap)
{
	ProcessResult proc;
	proc._handle = NULL;
	proc.stdout_data = out;
	proc.stdout_capacity = out_cap;
	proc.stdout_length = 0;
	proc.stderr_data = err;
	proc.stderr_capacity = err_cap;
	proc.stderr_length = 0;
	proc.exit_code = 0;
	AsyncResult spawned =
		fun_process_spawn(args[0], (const char **)args, NULL, &proc);
	fun_async_await(&spawned, -1);
	int ok = !fun_error_is_error(spawned.error) &&
			 spawned.status == ASYNC_COMPLETED;
	int exit_code = ok ? proc.exit_code : -1;
	if (out != NULL && out_cap > 0) {
		if (ok && proc.stdout_length >= out_cap)
			out[out_cap - 1] = '\0';
		else if (ok)
			out[proc.stdout_length] = '\0';
		else
			out[0] = '\0';
	}
	if (out_len != NULL)
		*out_len = ok ? proc.stdout_length : 0;
	if (err != NULL && err_cap > 0) {
		if (ok) {
			if (proc.stderr_length >= err_cap)
				err[err_cap - 1] = '\0';
			else
				err[proc.stderr_length] = '\0';
		} else if (spawned.error.message != NULL) {
			(void)fun_string_copy(spawned.error.message, err, err_cap);
		} else {
			err[0] = '\0';
		}
	}
	(void)fun_process_free(&proc);
	return ok && exit_code == 0;
}

static int test_git_available(void)
{
	char out[128];
	char err[128];
	const char *args[] = { "git", "--version", NULL };
	return test_git_exec(args, out, sizeof(out), NULL, err, sizeof(err));
}

static void test_git_expect_exec(const char *const *args, const char *label)
{
	char out[256];
	char err[256];
	int ok = test_git_exec(args, out, sizeof(out), NULL, err, sizeof(err));
	test_check(ok, label, err);
}

static int test_git_capture_commit(const char *const *args, char commit[41],
								   const char *label)
{
	char out[256];
	char err[256];
	size_t length = 0;
	int ok = test_git_exec(args, out, sizeof(out), &length, err, sizeof(err));
	if (!ok) {
		test_check(0, label, err);
		return 0;
	}
	size_t text_length = (size_t)fun_string_length(out);
	int valid = text_length >= 40;
	for (size_t i = 0; valid && i < 40; i++) {
		char c = out[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
			  (c >= 'A' && c <= 'F')))
			valid = 0;
	}
	if (valid && text_length == 41 && out[40] != '\n')
		valid = 0;
	if (valid && text_length == 42 && !(out[40] == '\r' && out[41] == '\n'))
		valid = 0;
	if (valid && text_length != 40 && text_length != 41 && text_length != 42)
		valid = 0;
	test_check(valid, label, valid ? "" : out);
	if (!valid)
		return 0;
	for (size_t i = 0; i < 40; i++) {
		char c = out[i];
		if (c >= 'A' && c <= 'F')
			c = (char)(c - 'A' + 'a');
		commit[i] = c;
	}
	commit[40] = '\0';
	return 1;
}

static void test_write_fixture_file(const char *path, const char *text,
									const char *label)
{
	test_check(test_platform_write_file(path, text,
										(size_t)fun_string_length(text)) ==
				   TEST_STATUS_OK,
			   label, path);
}

static void test_git_fixture_create(const char *repo_dir, char head_commit[41],
									char first_commit[41])
{
	test_check(test_platform_make_dirs(repo_dir) == TEST_STATUS_OK,
			   "create real git repo dir", repo_dir);
	char path[2048];
	test_check(test_join(path, sizeof(path), repo_dir, "/arch") &&
				   test_platform_make_dirs(path) == TEST_STATUS_OK,
			   "create repo arch dir", "");
	test_check(test_join(path, sizeof(path), repo_dir, "/include") &&
				   test_platform_make_dirs(path) == TEST_STATUS_OK,
			   "create repo include dir", "");
	test_check(test_join(path, sizeof(path), repo_dir, "/src") &&
				   test_platform_make_dirs(path) == TEST_STATUS_OK,
			   "create repo src dir", "");
	test_check(test_join(path, sizeof(path), repo_dir, "/docs") &&
				   test_platform_make_dirs(path) == TEST_STATUS_OK,
			   "create repo docs dir", "");
	test_check(test_join(path, sizeof(path), repo_dir, "/arch/x.c"),
			   "compose fixture arch path", "");
	test_write_fixture_file(path, "arch\n", "write fixture arch/x.c");
	test_check(test_join(path, sizeof(path), repo_dir, "/include/h.h"),
			   "compose fixture include path", "");
	test_write_fixture_file(path, "head\n", "write fixture include/h.h");
	test_check(test_join(path, sizeof(path), repo_dir, "/src/s.c"),
			   "compose fixture src path", "");
	test_write_fixture_file(path, "src\n", "write fixture src/s.c");
	test_check(test_join(path, sizeof(path), repo_dir, "/src/lf.txt"),
			   "compose fixture lf path", "");
	test_write_fixture_file(path, "line1\nline2\n", "write fixture lf.txt");
	test_check(test_join(path, sizeof(path), repo_dir, "/docs/readme.txt"),
			   "compose fixture docs path", "");
	test_write_fixture_file(path, "docs\n", "write fixture docs/readme.txt");
	test_check(test_join(path, sizeof(path), repo_dir, "/README.md"),
			   "compose fixture README path", "");
	test_write_fixture_file(path, "root\n", "write fixture README.md");

	const char *init_args[] = { "git", "-C", repo_dir, "init", "--quiet", NULL };
	test_git_expect_exec(init_args, "git init fixture");
	const char *config_false[] = { "git",			"-C",	 repo_dir, "config",
								   "core.autocrlf", "false", NULL };
	test_git_expect_exec(config_false, "fixture core.autocrlf false");
	const char *add_initial[] = { "git", "-C", repo_dir, "add", "-A", NULL };
	test_git_expect_exec(add_initial, "git add fixture initial");
	const char *commit_initial[] = { "git",
									 "-C",
									 repo_dir,
									 "-c",
									 "user.name=Test",
									 "-c",
									 "user.email=test@example.com",
									 "-c",
									 "commit.gpgsign=false",
									 "commit",
									 "--quiet",
									 "-m",
									 "initial",
									 NULL };
	test_git_expect_exec(commit_initial, "git commit fixture initial");
	const char *tag_light[] = { "git", "-C", repo_dir, "tag", "v1-light", NULL };
	test_git_expect_exec(tag_light, "git tag lightweight");
	const char *tag_ann[] = { "git",
							  "-C",
							  repo_dir,
							  "-c",
							  "user.name=Test",
							  "-c",
							  "user.email=test@example.com",
							  "tag",
							  "-a",
							  "v1-ann",
							  "-m",
							  "annotated",
							  NULL };
	test_git_expect_exec(tag_ann, "git tag annotated");
	const char *branch_args[] = { "git",	"-C",		 repo_dir,
								  "branch", "feature/x", NULL };
	test_git_expect_exec(branch_args, "git branch feature/x");

	test_check(test_join(path, sizeof(path), repo_dir, "/src/second.txt"),
			   "compose fixture second path", "");
	test_write_fixture_file(path, "second\n", "write fixture second file");
	const char *add_second[] = { "git", "-C", repo_dir, "add", "-A", NULL };
	test_git_expect_exec(add_second, "git add fixture second");
	const char *commit_second[] = { "git",
									"-C",
									repo_dir,
									"-c",
									"user.name=Test",
									"-c",
									"user.email=test@example.com",
									"-c",
									"commit.gpgsign=false",
									"commit",
									"--quiet",
									"-m",
									"second",
									NULL };
	test_git_expect_exec(commit_second, "git commit fixture second");
	const char *config_true[] = { "git",		   "-C",   repo_dir, "config",
								  "core.autocrlf", "true", NULL };
	test_git_expect_exec(config_true, "fixture core.autocrlf true");

	const char *rev_light[] = {
		"git", "-C", repo_dir, "rev-parse", "v1-light^{commit}", NULL
	};
	test_git_capture_commit(rev_light, first_commit,
							"capture lightweight tag commit");
	const char *rev_ann[] = {
		"git", "-C", repo_dir, "rev-parse", "v1-ann^{commit}", NULL
	};
	char ann_commit[41];
	ann_commit[0] = '\0';
	test_git_capture_commit(rev_ann, ann_commit,
							"capture annotated tag commit");
	test_check(test_streq(ann_commit, first_commit),
			   "annotated tag peels to first commit", ann_commit);
	const char *rev_branch[] = {
		"git", "-C", repo_dir, "rev-parse", "feature/x^{commit}", NULL
	};
	char branch_commit[41];
	branch_commit[0] = '\0';
	test_git_capture_commit(rev_branch, branch_commit, "capture branch commit");
	test_check(test_streq(branch_commit, first_commit),
			   "branch points at first commit", branch_commit);
	const char *rev_head[] = {
		"git", "-C", repo_dir, "rev-parse", "HEAD", NULL
	};
	test_git_capture_commit(rev_head, head_commit, "capture HEAD commit");
	test_check(!test_streq(head_commit, first_commit),
			   "fixture HEAD differs from tagged first commit", head_commit);
}

static void test_build_git_file_spec(const char *raw_path, const char *ref,
									 FunDepSpec *spec, const char *label)
{
	char url[2048];
	test_check(test_join(url, sizeof(url), "git+file://", raw_path),
			   "compose git+file spec url", "");
	char text[2200];
	if (ref != NULL) {
		test_check(test_join(text, sizeof(text), url, "@") &&
					   test_join(text, sizeof(text), text, ref),
				   "compose git+file spec text", "");
	} else {
		(void)fun_string_copy(url, text, sizeof(text));
	}
	test_parse_spec(text, spec, label);
}

static void test_expect_real_tree(const char *name, const char *expected_commit,
								  int has_second, const char *label)
{
	char base[256];
	char file_path[512];
	test_check(test_join(base, sizeof(base), "vendor/", name), label,
			   "compose destination base");
	test_check(test_join(file_path, sizeof(file_path), base, "/VERSION"), label,
			   "compose version path");
	test_expect_version_file(file_path, expected_commit, 40, label);
	test_check(test_join(file_path, sizeof(file_path), base, "/arch/x.c"),
			   label, "compose arch path");
	test_expect_file_equals(file_path, "arch\n", label);
	test_check(test_join(file_path, sizeof(file_path), base, "/include/h.h"),
			   label, "compose include path");
	test_expect_file_equals(file_path, "head\n", label);
	test_check(test_join(file_path, sizeof(file_path), base, "/src/s.c"), label,
			   "compose src path");
	test_expect_file_equals(file_path, "src\n", label);
	test_check(test_join(file_path, sizeof(file_path), base, "/src/lf.txt"),
			   label, "compose lf path");
	test_expect_file_equals(file_path, "line1\nline2\n", label);
	test_check(test_join(file_path, sizeof(file_path), base, "/src/second.txt"),
			   label, "compose second path");
	if (has_second)
		test_expect_file_equals(file_path, "second\n", label);
	else
		test_expect_kind(file_path, TEST_PATH_MISSING, label);
	test_check(test_join(file_path, sizeof(file_path), base,
						 "/docs/readme.txt"),
			   label, "compose docs path");
	test_expect_kind(file_path, TEST_PATH_MISSING, label);
	test_check(test_join(file_path, sizeof(file_path), base, "/README.md"),
			   label, "compose readme path");
	test_expect_kind(file_path, TEST_PATH_MISSING, label);
	test_check(test_join(file_path, sizeof(file_path), base, "/.git"), label,
			   "compose .git path");
	test_expect_kind(file_path, TEST_PATH_MISSING, label);
	test_check(test_join(file_path, sizeof(file_path), base, "/.fun-git"),
			   label, "compose temp work path");
	test_expect_kind(file_path, TEST_PATH_MISSING, label);
	test_check(test_join(file_path, sizeof(file_path), base, "/export.tar"),
			   label, "compose tar path");
	test_expect_kind(file_path, TEST_PATH_MISSING, label);
	test_expect_no_dot_fun_entries(label);
}

static FunPackageGitError
test_fail_archive_run(const char *const *args, char *stdout_data,
					  size_t stdout_capacity, size_t *stdout_length,
					  char *stderr_data, size_t stderr_capacity,
					  size_t *stderr_length, int *exit_code)
{
	const FunPackageGitOps *base = fun_package_git_default_ops();
	int is_archive = args[1] != NULL && args[2] != NULL &&
					 fun_string_compare(args[2], "-c") == 0 &&
					 args[4] != NULL &&
					 fun_string_compare(args[4], "archive") == 0;
	if (is_archive) {
		(void)base->run(args, stdout_data, stdout_capacity, stdout_length,
						stderr_data, stderr_capacity, stderr_length, exit_code);
		return FUN_PACKAGE_GIT_ERR_IO;
	}
	return base->run(args, stdout_data, stdout_capacity, stdout_length,
					 stderr_data, stderr_capacity, stderr_length, exit_code);
}

static void test_git_real_fixtures(void)
{
	test_group_begin();
	if (!test_git_available()) {
		fun_console_write_line(
			"SKIP: Real local git fixtures (git unavailable)");
		test_group_end("Real local git fixtures (skipped: git unavailable)");
		return;
	}
	char temp_dir[1024];
	test_check(test_platform_get_temp_dir(temp_dir, sizeof(temp_dir)) ==
				   TEST_STATUS_OK,
			   "get temp directory for real fixtures", "");
	char real_root[2048];
	test_check(test_join(real_root, sizeof(real_root), temp_dir,
						 "/fun-git-dependency-real") &&
				   test_platform_remove_tree(real_root) == TEST_STATUS_OK,
			   "prepare real fixture root", real_root);
	test_check(test_platform_make_dirs(real_root) == TEST_STATUS_OK,
			   "create real fixture root", real_root);
	test_check(test_platform_set_cwd(real_root) == TEST_STATUS_OK,
			   "enter real fixture root", "");
	char head_commit[41];
	char first_commit[41];
	test_git_fixture_create("repo dir", head_commit, first_commit);
	test_check(test_platform_make_dirs("project") == TEST_STATUS_OK,
			   "create real project dir", "");
	test_check(test_platform_set_cwd("project") == TEST_STATUS_OK,
			   "enter real project dir", "");

	FunDepSpec spec;
	FunPackageGitResult result;

	/* Relative spaced raw path, absent reference -> HEAD, filtered tree,
	 * LF preserved with repo-local core.autocrlf=true. */
	test_build_git_file_spec("../repo dir", NULL, &spec,
							 "build real relative HEAD spec");
	test_expect_git(fun_package_install_git(&spec, "dep-head", &result),
					FUN_PACKAGE_GIT_OK, "real git relative HEAD install");
	test_expect_result_commit(&result, head_commit, "real HEAD commit");
	test_expect_real_tree("dep-head", head_commit, 1, "real HEAD tree");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup real HEAD vendor", "");

	/* Absolute spaced raw path, lightweight tag. */
	char abs_raw[2048];
	test_check(test_platform_get_absolute("../repo dir", abs_raw,
										  sizeof(abs_raw)) == TEST_STATUS_OK,
			   "build absolute raw path", "");
	test_build_git_file_spec(abs_raw, "v1-light", &spec,
							 "build real absolute tag spec");
	test_expect_git(fun_package_install_git(&spec, "dep-tag", &result),
					FUN_PACKAGE_GIT_OK, "real git absolute tag install");
	test_expect_result_commit(&result, first_commit, "real tag commit");
	test_expect_real_tree("dep-tag", first_commit, 0, "real tag tree");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup real tag vendor", "");

	/* Relative spaced raw path, annotated tag. */
	test_build_git_file_spec("../repo dir", "v1-ann", &spec,
							 "build real annotated tag spec");
	test_expect_git(fun_package_install_git(&spec, "dep-ann", &result),
					FUN_PACKAGE_GIT_OK, "real git annotated tag install");
	test_expect_result_commit(&result, first_commit,
							  "real annotated tag commit");
	test_expect_real_tree("dep-ann", first_commit, 0,
						  "real annotated tag tree");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup real annotated tag vendor", "");

	/* Absolute spaced raw path, branch. */
	test_build_git_file_spec(abs_raw, "feature/x", &spec,
							 "build real branch spec");
	test_expect_git(fun_package_install_git(&spec, "dep-branch", &result),
					FUN_PACKAGE_GIT_OK, "real git branch install");
	test_expect_result_commit(&result, first_commit, "real branch commit");
	test_expect_real_tree("dep-branch", first_commit, 0, "real branch tree");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup real branch vendor", "");

	/* Lowercase and uppercase commit pins. */
	test_build_git_file_spec("../repo dir", first_commit, &spec,
							 "build real lower pin spec");
	test_expect_git(fun_package_install_git(&spec, "dep-pin", &result),
					FUN_PACKAGE_GIT_OK, "real git lowercase pin install");
	test_expect_result_commit(&result, first_commit, "real lower pin commit");
	test_expect_real_tree("dep-pin", first_commit, 0, "real lower pin tree");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup real lower pin vendor", "");

	char upper_commit[41];
	for (size_t i = 0; i < 40; i++) {
		char c = first_commit[i];
		if (c >= 'a' && c <= 'f')
			c = (char)(c - 'a' + 'A');
		upper_commit[i] = c;
	}
	upper_commit[40] = '\0';
	test_build_git_file_spec(abs_raw, upper_commit, &spec,
							 "build real upper pin spec");
	test_expect_git(fun_package_install_git(&spec, "dep-upper", &result),
					FUN_PACKAGE_GIT_OK, "real git uppercase pin install");
	test_expect_result_commit(&result, first_commit,
							  "real upper pin reports lowercase commit");
	test_expect_real_tree("dep-upper", first_commit, 0, "real upper pin tree");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup real upper pin vendor", "");

	/* Windows drive-rooted raw path with spaces. */
	TestCapability drive = test_platform_capability(TEST_CAP_DRIVE_PATHS);
	if (drive.applicable && drive.available) {
		char drive_raw[2048];
		test_check(test_platform_build_drive_raw_path("../repo dir", drive_raw,
													  sizeof(drive_raw)) ==
					   TEST_STATUS_OK,
				   "build drive-rooted raw path", "");
		test_build_git_file_spec(drive_raw, NULL, &spec,
								 "build real drive raw spec");
		test_expect_git(fun_package_install_git(&spec, "dep-drive", &result),
						FUN_PACKAGE_GIT_OK,
						"real git drive-rooted raw path install");
		test_expect_result_commit(&result, head_commit,
								  "real drive raw path commit");
		test_expect_real_tree("dep-drive", head_commit, 1,
							  "real drive raw path tree");
		test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
				   "cleanup real drive vendor", "");
	}

	/* Windows loopback UNC raw path when the host share is accessible. */
	TestCapability unc = test_platform_capability(TEST_CAP_UNC_LOOPBACK);
	if (unc.applicable) {
		if (unc.available) {
			char unc_raw[2048];
			test_check(test_platform_build_unc_loopback_path(
						   "../repo dir", unc_raw, sizeof(unc_raw)) ==
						   TEST_STATUS_OK,
					   "build loopback UNC raw path", "");
			test_build_git_file_spec(unc_raw, "v1-light", &spec,
									 "build real UNC raw spec");
			test_expect_git(fun_package_install_git(&spec, "dep-unc", &result),
							FUN_PACKAGE_GIT_OK,
							"real git UNC raw path install");
			test_expect_result_commit(&result, first_commit,
									  "real UNC raw path commit");
			test_expect_real_tree("dep-unc", first_commit, 0,
								  "real UNC raw path tree");
			test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
					   "cleanup real UNC vendor", "");
		} else {
			fun_console_write_line(
				"SKIP: loopback UNC raw path (host share inaccessible)");
		}
	}

	/* Leading-dash raw path rejected before git even by default installer.
	 */
	test_build_git_file_spec("-repo", NULL, &spec,
							 "build real leading-dash raw spec");
	result.resolved_commit[0] = 'X';
	result.resolved_commit[1] = '\0';
	test_expect_git(fun_package_install_git(&spec, "dep-bad", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_PATH,
					"real leading-dash raw path rejected before git");
	test_expect_result_cleared(&result, "leading-dash real clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "leading-dash real leaves no vendor");

	/* Failure after real git created temp repo: cleanup removes staging and
	 * temp repository (including Windows read-only loose objects). */
	FunPackageGitOps fail_ops = { test_fail_archive_run };
	FunDepSpec fail_spec;
	test_build_git_file_spec("../repo dir", NULL, &fail_spec,
							 "build real failure spec");
	result.resolved_commit[0] = 'X';
	result.resolved_commit[1] = '\0';
	test_expect_git(fun_package_install_git_at(&fail_spec, "dep-fail", &result,
											   "vendor", 6, &fail_ops,
											   fun_package_default_ops(), NULL),
					FUN_PACKAGE_GIT_ERR_ARCHIVE,
					"real failure after staging returns archive error");
	test_expect_result_cleared(&result, "real failure clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "real failure removes created vendor");
	int staging_found = 0;
	test_check(test_platform_dir_has_prefix(".", ".fun-", &staging_found) ==
					   TEST_STATUS_OK &&
				   !staging_found,
			   "real failure leaves no staging directory", "");

	test_base_cwd();
	test_check(test_platform_remove_tree(real_root) == TEST_STATUS_OK,
			   "cleanup real fixture root", real_root);
	test_group_end("Real local git fixtures");
}

/* ─── Group: archive, staging cleanup, swap, rollback, manifest ─── */

static void test_git_archive_cleanup_and_manifest(void)
{
	test_group_begin();
	FunDepSpec spec;
	FunPackageGitResult result;
	const char *pin_text =
		"https://host/lib@0123456789abcdef0123456789abcdef01234567";

	/* Extraction filter, symlink skipping, clean tree, temp removed pre-swap.
	 */
	test_enter_case("work/archive_extract");
	test_parse_spec(pin_text, &spec, "parse archive extract spec");
	test_prepare_basic_install();
	g_fs_check_work_missing_at_swap = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "basic archive installs");
	test_expect_result_commit(&result, g_commit_a, "basic archive result");
	test_expect_version_file("vendor/lib/VERSION", g_commit_a, 40,
							 "basic archive writes resolved commit VERSION");
	test_expect_file_equals("vendor/lib/arch/x.c", "arch", "arch extracted");
	test_expect_file_equals("vendor/lib/include/h.h", "head",
							"include extracted");
	test_expect_file_equals("vendor/lib/src/s.c", "src", "src extracted");
	test_expect_kind("vendor/lib/docs/readme.txt", TEST_PATH_MISSING,
					 "docs ignored");
	test_expect_kind("vendor/lib/README.md", TEST_PATH_MISSING,
					 "root file ignored");
	test_expect_kind("vendor/lib/src/link", TEST_PATH_MISSING,
					 "symlink skipped");
	test_expect_kind("vendor/lib/src/weird", TEST_PATH_MISSING,
					 "special entry skipped");
	test_expect_kind("vendor/lib/.git", TEST_PATH_MISSING, "no .git installed");
	test_expect_kind("vendor/lib/export.tar", TEST_PATH_MISSING,
					 "no export tar installed");
	test_expect_kind("vendor/lib/.fun-git", TEST_PATH_MISSING,
					 "no temp work installed");
	test_expect_no_dot_fun_entries("no staging after success");
	test_check(g_fs_swap_saw_work_missing != 0, "temp work removed before swap",
			   "");

	/* Outside-prefix traversal ignored by filter. */
	test_enter_case("work/archive_outside");
	FixtureEntry outside_entries[] = {
		{ "../evil", "evil", 4, '0' },
		{ "arch/x.c", "arch", 4, '0' },
	};
	g_alt_tar_length =
		test_tar_build(g_alt_tar, sizeof(g_alt_tar), outside_entries,
					   sizeof(outside_entries) / sizeof(outside_entries[0]));
	test_check(g_alt_tar_length > 0, "outside traversal tar built", "");
	test_parse_spec(pin_text, &spec, "parse outside traversal spec");
	test_prepare_basic_install();
	test_fake_set_archive(g_alt_tar, g_alt_tar_length);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "outside traversal ignored");
	test_expect_file_equals("vendor/lib/arch/x.c", "arch",
							"selected entry extracted with outside traversal");
	test_expect_kind("vendor/evil", TEST_PATH_MISSING,
					 "outside traversal wrote nothing");
	test_expect_kind("evil", TEST_PATH_MISSING,
					 "outside traversal wrote nothing in test dir");

	/* Selected-prefix traversal rejected, destination preserved. */
	test_enter_case("work/archive_traversal");
	FixtureEntry unsafe_entries[] = {
		{ "src/../../evil", "evil", 4, '0' },
		{ "arch/x.c", "arch", 4, '0' },
	};
	g_alt_tar_length =
		test_tar_build(g_alt_tar, sizeof(g_alt_tar), unsafe_entries,
					   sizeof(unsafe_entries) / sizeof(unsafe_entries[0]));
	test_check(g_alt_tar_length > 0, "unsafe traversal tar built", "");
	test_parse_spec(pin_text, &spec, "parse unsafe traversal spec");
	test_prepare_basic_install();
	test_fake_set_archive(g_alt_tar, g_alt_tar_length);
	test_check(test_platform_make_dirs("vendor/mylib") == TEST_STATUS_OK,
			   "make existing dest for traversal", "");
	test_write_text("vendor/mylib/keep.txt", "keep");
	test_write_text("vendor/mylib/VERSION", "oldver\n");
	test_expect_git(test_install_fake(&spec, "mylib", &result),
					FUN_PACKAGE_GIT_ERR_ARCHIVE_INVALID,
					"selected traversal rejected as archive-invalid");
	test_expect_result_cleared(&result, "traversal error clears result");
	test_expect_file_equals("vendor/mylib/keep.txt", "keep",
							"traversal rejection preserves destination");
	test_expect_file_equals("vendor/mylib/VERSION", "oldver\n",
							"traversal rejection preserves old VERSION");
	test_expect_no_dot_fun_entries("traversal rejection cleans staging");

	/* Missing export after archive success -> IO, destination preserved. */
	test_enter_case("work/archive_missing");
	test_parse_spec(pin_text, &spec, "parse missing export spec");
	test_prepare_basic_install();
	g_git.archive_behavior = FAKE_ARCHIVE_NONE;
	test_check(test_platform_make_dirs("vendor/mylib") == TEST_STATUS_OK,
			   "make dest for missing export", "");
	test_write_text("vendor/mylib/keep.txt", "keep");
	test_expect_git(test_install_fake(&spec, "mylib", &result),
					FUN_PACKAGE_GIT_ERR_IO, "missing export maps to IO");
	test_expect_result_cleared(&result, "missing export clears result");
	test_expect_file_equals("vendor/mylib/keep.txt", "keep",
							"missing export preserves destination");
	test_expect_no_dot_fun_entries("missing export cleans staging");

	/* Export path is a directory -> IO. */
	test_enter_case("work/archive_dir");
	test_parse_spec(pin_text, &spec, "parse directory export spec");
	test_prepare_basic_install();
	g_git.archive_behavior = FAKE_ARCHIVE_DIRECTORY;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_IO, "directory export path maps to IO");
	test_expect_result_cleared(&result, "directory export clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "directory export cleanup removes vendor");

	/* Unreadable regular-file export -> IO, destination preserved. */
	TestCapability unreadable =
		test_platform_capability(TEST_CAP_UNREADABLE_FILE);
	if (unreadable.applicable && unreadable.available) {
		test_enter_case("work/archive_unreadable");
		test_parse_spec(pin_text, &spec, "parse unreadable export spec");
		test_prepare_basic_install();
		g_git.archive_behavior = FAKE_ARCHIVE_UNREADABLE;
		test_check(test_platform_make_dirs("vendor/mylib") == TEST_STATUS_OK,
				   "make dest for unreadable export", "");
		test_write_text("vendor/mylib/keep.txt", "keep");
		test_expect_git(test_install_fake(&spec, "mylib", &result),
						FUN_PACKAGE_GIT_ERR_IO,
						"unreadable regular export maps to IO");
		test_expect_result_cleared(&result, "unreadable export clears result");
		test_expect_file_equals("vendor/mylib/keep.txt", "keep",
								"unreadable export preserves destination");
		test_expect_no_dot_fun_entries("unreadable export cleans staging");
		test_platform_release_held_file();
	} else {
		fun_console_write_line(
			"SKIP: unreadable export fixture (platform cannot simulate)");
	}

	/* Archive over size cap rejected before extraction. */
	test_enter_case("work/archive_cap");
	test_parse_spec(pin_text, &spec, "parse cap spec");
	test_prepare_basic_install();
	test_check(FUN_PACKAGE_GIT_ARCHIVE_MAX_BYTES == (256u * 1024u * 1024u),
			   "default archive cap is 256 MiB", "");
	FunPackageGitLimits small_limits;
	small_limits.archive_max_bytes = g_tar_length > 0 ? g_tar_length - 1 : 0;
	test_expect_git(test_install_fake_at(&spec, "lib", &result, "vendor", 6,
										 &small_limits),
					FUN_PACKAGE_GIT_ERR_ARCHIVE_TOO_LARGE,
					"archive over injected cap rejected");
	test_expect_result_cleared(&result, "over cap clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "over cap cleanup removes vendor");

	/* Zero-byte export and malformed tar -> archive-invalid. */
	test_enter_case("work/archive_zero");
	test_parse_spec(pin_text, &spec, "parse zero export spec");
	test_prepare_basic_install();
	test_fake_set_archive("", 0);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_ARCHIVE_INVALID,
					"zero-byte export rejected");
	test_expect_result_cleared(&result, "zero export clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "zero export cleanup removes vendor");

	test_enter_case("work/archive_malformed");
	test_parse_spec(pin_text, &spec, "parse malformed tar spec");
	test_prepare_basic_install();
	static const char bad_tar[] = "this is not a tar archive";
	test_fake_set_archive(bad_tar, sizeof(bad_tar) - 1);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_ARCHIVE_INVALID,
					"malformed tar rejected");
	test_expect_result_cleared(&result, "malformed tar clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "malformed tar cleanup removes vendor");

	/* Replace existing destination and remove old backup. */
	test_enter_case("work/archive_replace");
	test_parse_spec(pin_text, &spec, "parse replace spec");
	test_prepare_basic_install();
	test_check(test_platform_make_dirs("vendor/lib/olddir") == TEST_STATUS_OK,
			   "make old destination tree", "");
	test_write_text("vendor/lib/old.txt", "old");
	test_write_text("vendor/lib/olddir/old2.txt", "old2");
	test_write_text("vendor/lib/VERSION", "oldver\n");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "existing destination replaced");
	test_expect_result_commit(&result, g_commit_a,
							  "replace install reports commit");
	test_expect_version_file("vendor/lib/VERSION", g_commit_a, 40,
							 "replacement updates VERSION with tree");
	test_expect_file_equals("vendor/lib/arch/x.c", "arch",
							"new tree installed over old");
	test_expect_kind("vendor/lib/old.txt", TEST_PATH_MISSING,
					 "old destination file removed");
	test_expect_kind("vendor/lib/olddir", TEST_PATH_MISSING,
					 "old destination dir removed");
	test_expect_no_dot_fun_entries("old backup removed when deletable");

	/* Backup-deletion failure after successful swap reports success. */
	test_enter_case("work/archive_backup_fail");
	test_parse_spec(pin_text, &spec, "parse backup failure spec");
	test_prepare_basic_install();
	test_check(test_platform_make_dirs("vendor/lib") == TEST_STATUS_OK,
			   "make dest for backup failure", "");
	test_write_text("vendor/lib/old.txt", "old");
	g_fs_fail_remove_backup = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK,
					"backup deletion failure still succeeds");
	test_expect_result_commit(&result, g_commit_a,
							  "backup failure reports commit");
	test_expect_file_equals("vendor/lib/arch/x.c", "arch",
							"new destination present after backup failure");
	test_expect_kind("vendor/lib/old.txt", TEST_PATH_MISSING,
					 "old file replaced despite leftover backup");
	char hash_hex[16];
	fun_package_name_hash_hex("lib", 3, hash_hex);
	char backup_path[4096];
	size_t backup_length = 0;
	test_check(fun_package_compose_candidate(
				   backup_path, &backup_length, "vendor", 6, ".fun-backup-", 12,
				   hash_hex, 0) == FUN_PACKAGE_COPY_OK,
			   "compose expected backup path", "");
	test_expect_kind(backup_path, TEST_PATH_DIRECTORY,
					 "leftover backup remains recognizable");
	char backup_old[4096];
	test_check(test_join(backup_old, sizeof(backup_old), backup_path,
						 "/old.txt"),
			   "compose leftover backup old path", "");
	test_expect_file_equals(backup_old, "old", "leftover backup content");

	/* Failure cleanup: staging creation, work creation, init, work removal. */
	test_enter_case("work/fail_vendor_new");
	test_parse_spec(pin_text, &spec, "parse fail vendor spec");
	test_prepare_basic_install();
	g_fs_fail_create_vendor = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_IO,
					"vendor creation failure maps to IO");
	test_expect_result_cleared(&result, "vendor failure clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "vendor creation failure leaves no vendor");

	test_enter_case("work/fail_staging_new");
	test_parse_spec(pin_text, &spec, "parse fail staging spec");
	test_prepare_basic_install();
	g_fs_fail_create_staging = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_IO,
					"staging creation failure maps to IO");
	test_expect_result_cleared(&result, "staging failure clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "staging failure removes created vendor");

	test_enter_case("work/fail_work_create_new");
	test_parse_spec(pin_text, &spec, "parse fail work create spec");
	test_prepare_basic_install();
	g_fs_fail_create_work = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_IO, "work creation failure maps to IO");
	test_expect_result_cleared(&result, "work create clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "work create failure removes created vendor");

	test_enter_case("work/fail_init_new");
	test_parse_spec(pin_text, &spec, "parse fail init new spec");
	test_prepare_basic_install();
	g_git.kind_error[FAKE_KIND_INIT] = FUN_PACKAGE_GIT_ERR_IO;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_ARCHIVE,
					"init failure maps to archive phase error");
	test_expect_result_cleared(&result, "init failure clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "init failure removes newly created vendor");
	int staging_found = 0;
	test_check(test_platform_dir_has_prefix(".", ".fun-", &staging_found) ==
					   TEST_STATUS_OK &&
				   !staging_found,
			   "init failure leaves no staging", "");

	test_enter_case("work/fail_init_existing");
	test_parse_spec(pin_text, &spec, "parse fail init existing spec");
	test_prepare_basic_install();
	test_check(test_platform_make_dirs("vendor/mylib") == TEST_STATUS_OK,
			   "make existing dest for init failure", "");
	test_write_text("vendor/mylib/keep.txt", "keep");
	g_git.kind_error[FAKE_KIND_INIT] = FUN_PACKAGE_GIT_ERR_IO;
	test_expect_git(test_install_fake(&spec, "mylib", &result),
					FUN_PACKAGE_GIT_ERR_ARCHIVE,
					"init failure returns archive error");
	test_expect_file_equals("vendor/mylib/keep.txt", "keep",
							"init failure preserves destination");
	test_expect_no_dot_fun_entries("init failure cleans staging");

	test_enter_case("work/fail_work_remove_new");
	test_parse_spec(pin_text, &spec, "parse fail work remove spec");
	test_prepare_basic_install();
	g_fs_fail_remove_work = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_IO,
					"temp-work removal failure maps to IO");
	test_expect_result_cleared(&result, "work removal clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "work removal failure removes created vendor");
	test_check(test_platform_dir_has_prefix(".", ".fun-", &staging_found) ==
					   TEST_STATUS_OK &&
				   !staging_found,
			   "work removal failure leaves no staging", "");

	test_enter_case("work/fail_work_remove_existing");
	test_parse_spec(pin_text, &spec, "parse fail work remove existing spec");
	test_prepare_basic_install();
	test_check(test_platform_make_dirs("vendor/mylib") == TEST_STATUS_OK,
			   "make dest for work removal failure", "");
	test_write_text("vendor/mylib/keep.txt", "keep");
	g_fs_fail_remove_work = 1;
	test_expect_git(test_install_fake(&spec, "mylib", &result),
					FUN_PACKAGE_GIT_ERR_IO,
					"temp-work removal failure preserves destination");
	test_expect_file_equals("vendor/mylib/keep.txt", "keep",
							"work removal failure preserves dest bytes");
	test_expect_no_dot_fun_entries("work removal failure cleans staging");

	/* VERSION write failure for new and existing destinations. */
	test_enter_case("work/fail_version_new");
	test_parse_spec(pin_text, &spec, "parse fail version new spec");
	test_prepare_basic_install();
	g_fs_fail_write_marker = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_IO, "VERSION write failure maps to IO");
	test_expect_result_cleared(&result, "VERSION write failure clears result");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "VERSION write failure removes created vendor");

	test_enter_case("work/fail_version_existing");
	test_parse_spec(pin_text, &spec, "parse fail version existing spec");
	test_prepare_basic_install();
	test_check(test_platform_make_dirs("vendor/mylib") == TEST_STATUS_OK,
			   "make dest for VERSION write failure", "");
	test_write_text("vendor/mylib/keep.txt", "keep");
	test_write_text("vendor/mylib/VERSION", "oldver\n");
	g_fs_fail_write_marker = 1;
	test_expect_git(test_install_fake(&spec, "mylib", &result),
					FUN_PACKAGE_GIT_ERR_IO,
					"VERSION write failure preserves destination");
	test_expect_result_cleared(&result,
							   "VERSION write failure preserves result clear");
	test_expect_file_equals("vendor/mylib/keep.txt", "keep",
							"VERSION failure preserves old tree");
	test_expect_file_equals("vendor/mylib/VERSION", "oldver\n",
							"VERSION failure preserves old VERSION");
	test_expect_no_dot_fun_entries("VERSION failure cleans staging");

	/* Controlled swap failure restores backup as destination. */
	test_enter_case("work/swap_restore");
	test_parse_spec(pin_text, &spec, "parse swap restore spec");
	test_prepare_basic_install();
	test_check(test_platform_make_dirs("vendor/lib") == TEST_STATUS_OK,
			   "make dest for swap restore", "");
	test_write_text("vendor/lib/keep.txt", "keep");
	g_fs_fail_swap_rename = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_IO,
					"controlled swap failure returns error");
	test_expect_result_cleared(&result, "swap failure clears result");
	test_expect_file_equals("vendor/lib/keep.txt", "keep",
							"swap failure restores old destination");
	test_expect_kind("vendor/lib/arch/x.c", TEST_PATH_MISSING,
					 "swap failure does not install new tree");
	test_expect_no_dot_fun_entries("swap failure removes staging");

	/* Rollback failure preserves recognizable backup. */
	test_enter_case("work/rollback_fail");
	test_parse_spec(pin_text, &spec, "parse rollback failure spec");
	test_prepare_basic_install();
	test_check(test_platform_make_dirs("vendor/lib") == TEST_STATUS_OK,
			   "make dest for rollback failure", "");
	test_write_text("vendor/lib/keep.txt", "keep");
	g_fs_fail_swap_rename = 1;
	g_fs_fail_backup_restore = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_ROLLBACK_FAILED,
					"rollback failure returns rollback-failed");
	test_expect_result_cleared(&result, "rollback failure clears result");
	fun_package_name_hash_hex("lib", 3, hash_hex);
	test_check(fun_package_compose_candidate(
				   backup_path, &backup_length, "vendor", 6, ".fun-backup-", 12,
				   hash_hex, 0) == FUN_PACKAGE_COPY_OK,
			   "compose backup path for rollback failure", "");
	test_expect_kind(backup_path, TEST_PATH_DIRECTORY,
					 "rollback failure leaves backup");
	char backup_keep[4096];
	test_check(test_join(backup_keep, sizeof(backup_keep), backup_path,
						 "/keep.txt"),
			   "compose backup keep path", "");
	test_expect_file_equals(backup_keep, "keep",
							"rollback failure keeps old tree in backup");
	test_expect_kind("vendor/lib", TEST_PATH_MISSING,
					 "rollback failure leaves destination absent");
	int staging_entries = 0;
	test_check(test_platform_dir_has_prefix("vendor", ".fun-stage-",
											&staging_entries) ==
					   TEST_STATUS_OK &&
				   !staging_entries,
			   "rollback failure attempts staging cleanup", "");

	/* Cleanup failure overrides operation error to IO except rollback. */
	test_enter_case("work/cleanup_override");
	test_parse_spec(pin_text, &spec, "parse cleanup override spec");
	test_prepare_basic_install();
	g_git.kind_error[FAKE_KIND_INIT] = FUN_PACKAGE_GIT_ERR_IO;
	g_fs_fail_remove_staging = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_IO,
					"cleanup failure overrides archive error to IO");
	test_expect_result_cleared(&result, "cleanup override clears result");

	test_enter_case("work/rollback_cleanup_fail");
	test_parse_spec(pin_text, &spec, "parse rollback cleanup spec");
	test_prepare_basic_install();
	test_check(test_platform_make_dirs("vendor/lib") == TEST_STATUS_OK,
			   "make dest for rollback cleanup failure", "");
	test_write_text("vendor/lib/keep.txt", "keep");
	g_fs_fail_swap_rename = 1;
	g_fs_fail_backup_restore = 1;
	g_fs_fail_remove_staging = 1;
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_ROLLBACK_FAILED,
					"rollback-failed preserved over cleanup failure");
	test_expect_result_cleared(&result,
							   "rollback cleanup failure clears result");

	/* Manifest isolation: failure preserves, success never creates/changes. */
	test_enter_case("work/manifest_fail");
	test_parse_spec("https://host/lib", &spec, "parse manifest failure spec");
	test_prepare_basic_install();
	test_write_text("fun.ini", "dependencies=keep\n");
	test_fake_push_ls_empty();
	test_fake_push_ls_empty();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_REFERENCE,
					"resolution failure with manifest");
	test_expect_file_equals("fun.ini", "dependencies=keep\n",
							"resolution failure preserves manifest");
	test_prepare_basic_install();
	g_git.kind_error[FAKE_KIND_INIT] = FUN_PACKAGE_GIT_ERR_IO;
	test_parse_spec(pin_text, &spec, "parse manifest init failure spec");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_ARCHIVE,
					"staged failure with manifest");
	test_expect_file_equals("fun.ini", "dependencies=keep\n",
							"staged failure preserves manifest");

	test_enter_case("work/manifest_absent");
	test_parse_spec(pin_text, &spec, "parse manifest absent spec");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "success in directory without fun.ini");
	test_expect_kind("fun.ini", TEST_PATH_MISSING,
					 "success does not create fun.ini");

	test_enter_case("work/manifest_success");
	test_parse_spec(pin_text, &spec, "parse manifest success spec");
	test_prepare_basic_install();
	test_write_text("fun.ini", "dependencies=keep\n");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "success with manifest");
	test_expect_file_equals("fun.ini", "dependencies=keep\n",
							"success preserves existing manifest");

	test_group_end("Git archive, staging cleanup, swap, rollback, manifest");
}

/* ─── Group: specification validation, names, digest handling ────── */

static void test_git_validation_and_digest(void)
{
	test_group_begin();
	test_enter_case("work/validate");

	FunDepSpec spec;
	test_parse_spec("https://host/lib@0123456789abcdef0123456789abcdef01234567",
					&spec, "parse commit-pin spec for validation");
	test_prepare_basic_install();
	FunPackageGitResult result;
	result.resolved_commit[0] = 'X';
	result.resolved_commit[1] = '\0';
	test_expect_git(test_install_fake(NULL, "lib", &result),
					FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT, "null spec rejected");
	test_expect_result_cleared(&result, "null spec clears result");
	test_expect_git(test_install_fake(&spec, NULL, &result),
					FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT, "null name rejected");
	test_expect_git(test_install_fake(&spec, "lib", NULL),
					FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT,
					"null result rejected without dereference");
	test_expect_git(fun_package_install_git_at(&spec, "lib", &result, NULL, 0,
											   &g_git_ops, &g_fs_ops, NULL),
					FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT, "null vendor rejected");
	test_expect_git(fun_package_install_git_at(&spec, "lib", &result, "vendor",
											   6, NULL, &g_fs_ops, NULL),
					FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT, "null git ops rejected");
	test_expect_git(fun_package_install_git_at(&spec, "lib", &result, "vendor",
											   6, &g_git_ops, NULL, NULL),
					FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT, "null fs ops rejected");
	FunPackageGitOps invalid_ops;
	invalid_ops.run = NULL;
	test_expect_git(fun_package_install_git_at(&spec, "lib", &result, "vendor",
											   6, &invalid_ops, &g_fs_ops,
											   NULL),
					FUN_PACKAGE_GIT_ERR_NULL_ARGUMENT, "null runner rejected");
	test_expect_no_invocations("null arguments make no git invocations");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "null arguments make no filesystem changes");

	/* Non-git transports rejected before name/path validation. */
	test_parse_spec("github://owner/repo", &spec, "parse github transport");
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_UNSUPPORTED_TRANSPORT,
					"github transport unsupported");
	test_parse_spec("file://raw/path", &spec, "parse file transport");
	test_expect_git(test_install_fake(&spec, ".", &result),
					FUN_PACKAGE_GIT_ERR_UNSUPPORTED_TRANSPORT,
					"unsupported transport precedes invalid name");
	test_expect_no_invocations("non-git transport makes no invocations");

	/* Malformed direct specifications. */
	char source_with_nul[32];
	(void)fun_string_copy("https://ho", source_with_nul,
						  sizeof(source_with_nul));
	source_with_nul[10] = '\0';
	source_with_nul[11] = 's';
	source_with_nul[12] = 't';
	source_with_nul[13] = '\0';
	char long_ref[300];
	(void)test_repeat_text(long_ref, sizeof(long_ref), "a", 256);
	char long_ref_valid[256];
	(void)test_repeat_text(long_ref_valid, sizeof(long_ref_valid), "a", 255);
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, NULL, 0, 0, NULL, 0, 0,
						  NULL);
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"null source invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https:/", 7, 0, NULL, 0,
						  0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"short source invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "http://host/x", 13, 0,
						  NULL, 0, 0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"wrong source prefix invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://", 8, 0, NULL, 0,
						  0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"empty URL payload invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_GIT_FILE,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "git+file://", 11, 0,
						  NULL, 0, 0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"empty git+file payload invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, source_with_nul, 13, 0,
						  NULL, 0, 0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"embedded NUL URL payload invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/x", 14, 1,
						  NULL, 0, 0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"has_ref with NULL ref invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/x", 14, 1,
						  "v1", 0, 0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"has_ref with zero ref length invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/x", 14, 0,
						  "v1", 2, 0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"has_ref 0 with non-zero ref_length pointer invalid");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/x", 14, 0,
						  NULL, 2, 0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"has_ref 0 with non-zero ref_length null pointer invalid");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/x", 14, 1,
						  long_ref, 256, 0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"overlong reference invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/x", 14, 1,
						  "bad..name", 9, 0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"malformed reference invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/x", 14, 1,
						  "caf\xC3\xA9", 5, 0, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"non-ASCII reference invalid spec");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/x", 14, 1,
						  long_ref_valid, 255, 0, NULL);
	test_prepare_basic_install();
	test_fake_push_ls_empty();
	test_fake_push_ls_empty();
	char expected_tag_selector[320];
	char expected_branch_selector[320];
	test_check(test_join(expected_tag_selector, sizeof(expected_tag_selector),
						 "refs/tags/", long_ref_valid) &&
				   test_join(expected_branch_selector,
							 sizeof(expected_branch_selector), "refs/heads/",
							 long_ref_valid),
			   "build 255-byte reference selectors", "");
	/* Valid 255-byte ref resolves as missing tag then missing branch with
	 * exact selector arguments. */
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_REFERENCE,
					"255-byte reference passes validation");
	test_expect_result_cleared(&result, "255-byte missing ref clears result");
	test_check(g_git.kind_counts[FAKE_KIND_LS_REMOTE] == 2,
			   "255-byte reference queried twice", "");
	int long_tag_inv = test_find_invocation(FAKE_KIND_LS_REMOTE, 0);
	int long_branch_inv = test_find_invocation(FAKE_KIND_LS_REMOTE, 1);
	test_check(long_tag_inv >= 0 &&
				   test_arg_is(long_tag_inv, 5, expected_tag_selector),
			   "255-byte tag selector argv", "");
	test_check(long_branch_inv >= 0 &&
				   test_arg_is(long_branch_inv, 5, expected_branch_selector),
			   "255-byte branch selector argv", "");
	test_check(g_git.kind_counts[FAKE_KIND_FETCH] == 0,
			   "255-byte missing reference skips fetch", "");
	test_prepare_basic_install();
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/x", 14, 0,
						  NULL, 0, 2, NULL);
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"has_digest sentinel 2 invalid spec");
	test_make_direct_spec(
		&spec, FUN_DEP_SPEC_SCHEME_HTTPS, FUN_DEP_SPEC_TRANSPORT_GIT,
		"https://host/x", 14, 0, NULL, 0, 1,
		"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"uppercase direct digest invalid spec");
	test_make_direct_spec(
		&spec, FUN_DEP_SPEC_SCHEME_HTTPS, FUN_DEP_SPEC_TRANSPORT_GIT,
		"https://host/x", 14, 0, NULL, 0, 1,
		"gggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggg");
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_ERR_INVALID_SPEC,
					"non-hex direct digest invalid spec");
	test_expect_no_invocations("malformed direct specs make no invocations");

	/* Invalid names rejected before destination/path/git. */
	char overlong_name[300];
	(void)test_repeat_text(overlong_name, sizeof(overlong_name), "n", 256);
	const char *invalid_names[] = { "",
									".",
									"..",
									"a/b",
									"a\\b",
									"bad:name",
									"bad*name",
									"bad?name",
									"bad\"name",
									"bad<name",
									"bad>name",
									"bad|name",
									"bad\x01x",
									"bad\xFFx",
									overlong_name,
									".fun-secret",
									".FUN-Secret",
									"CON",
									"name.",
									"name " };
	size_t invalid_count = sizeof(invalid_names) / sizeof(invalid_names[0]);
	test_parse_spec("https://host/lib@0123456789abcdef0123456789abcdef01234567",
					&spec, "parse spec for name validation");
	for (size_t i = 0; i < invalid_count; i++) {
		test_prepare_basic_install();
		test_expect_git(test_install_fake(&spec, invalid_names[i], &result),
						FUN_PACKAGE_GIT_ERR_INVALID_NAME,
						"invalid name rejected");
		test_expect_no_invocations("invalid name makes no invocations");
	}
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, ".hidden", &result),
					FUN_PACKAGE_GIT_OK, ".hidden name accepted");
	test_expect_result_commit(&result, g_commit_a, ".hidden result commit");
	test_expect_kind("vendor/.hidden/arch/x.c", TEST_PATH_REGULAR_FILE,
					 ".hidden destination installed");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup .hidden vendor", "");

	/* Digest fields ignored on success. */
	char f64[80];
	test_check(test_repeat_text(f64, sizeof(f64), "f", 64),
			   "build 64-hex digest", "");
	char digest_spec_text[160];
	if (test_join(digest_spec_text, sizeof(digest_spec_text),
				  "https://host/lib@v1#sha256=", f64)) {
		FunDepSpec digest_spec;
		test_parse_spec(digest_spec_text, &digest_spec,
						"parse mismatching digest spec");
		test_prepare_basic_install();
		test_fake_push_ls_line(g_commit_a, "refs/tags/v1");
		test_fake_push_ls_empty();
		test_expect_git(test_install_fake(&digest_spec, "lib", &result),
						FUN_PACKAGE_GIT_OK, "valid mismatching digest ignored");
		test_expect_result_commit(&result, g_commit_a,
								  "digest install reports commit only");
		test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
				   "cleanup digest vendor", "");
	}
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK, "absent digest install succeeds");
	test_expect_result_commit(&result, g_commit_a,
							  "absent digest reports commit");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup absent digest vendor", "");
	test_make_direct_spec(&spec, FUN_DEP_SPEC_SCHEME_HTTPS,
						  FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/lib", 16, 1,
						  g_commit_a, 40, 0, NULL);
	for (size_t i = 0; i < 64; i++)
		spec.digest[i] = (char)0xFF;
	test_prepare_basic_install();
	test_expect_git(test_install_fake(&spec, "lib", &result),
					FUN_PACKAGE_GIT_OK,
					"has_digest 0 ignores digest buffer bytes");
	test_expect_result_commit(&result, g_commit_a,
							  "ignored digest bytes report commit");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "cleanup ignored digest vendor", "");

	test_group_end("Git validation, names, and ignored digests");
}

int test_main(void)
{
	fun_console_write_line("Running git-dependency tests:");
	test_check(test_platform_get_cwd(g_base_cwd, sizeof(g_base_cwd)) ==
				   TEST_STATUS_OK,
			   "get initial cwd", "get_cwd failed");
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare work dir", "prepare_work failed");
	test_build_basic_tar();
	test_git_messages_and_format_error();
	test_readonly_tree_cleanup();
	test_git_validation_and_digest();
	test_git_schemes_and_raw_paths();
	test_git_raw_path_rules_and_limits();
	test_git_destination_and_order();
	test_git_resolution();
	test_git_phase_errors();
	test_git_archive_cleanup_and_manifest();
	test_git_real_fixtures();
	test_base_cwd();
	test_check(test_platform_cleanup_work() == TEST_STATUS_OK,
			   "cleanup work dir", "cleanup_work failed");

	fun_console_write("Passed groups: ");
	char number[32];
	fun_string_from_int(g_passes, 10, number, sizeof(number));
	fun_console_write_line(number);
	fun_console_write("Total checks: ");
	fun_string_from_int(g_checks, 10, number, sizeof(number));
	fun_console_write_line(number);
	fun_console_write("Failed checks: ");
	fun_string_from_int(g_failures, 10, number, sizeof(number));
	fun_console_write_line(number);
	if (g_failures == 0) {
		fun_console_write_line("All git-dependency tests passed!");
		return 0;
	}
	fun_console_write_line("git-dependency tests FAILED");
	return 1;
}
