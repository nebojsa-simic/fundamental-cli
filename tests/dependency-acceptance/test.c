/* dependency-acceptance integration tests (no platform headers, no stdlib) */
#include "platform.h"

#include <stdint.h>

#include "build/build.h"
#include "build/generator.h"
#include "config/cliParser.h"
#include "config/configInternal.h"
#include "fundamental/async/async.h"
#include "fundamental/console/console.h"
#include "fundamental/crypto/crypto.h"
#include "fundamental/error/error.h"
#include "fundamental/memory/memory.h"
#include "fundamental/process/process.h"
#include "fundamental/string/string.h"
#include "package/copy.h"
#include "package/copy_internal.h"
#include "package/dependency.h"
#include "package/git.h"
#include "package/git_internal.h"
#include "package/github.h"
#include "package/github_internal.h"
#include "package/manifest.h"
#include "package/marker.h"
#include "package/spec.h"

extern uint32_t fun_compression_crc32(const uint8_t *data, size_t length);

static int g_checks = 0;
static int g_failures = 0;
static int g_passes = 0;
static int g_group_failures = 0;
static char g_base_cwd[2048];

static void test_uint_to_text(unsigned int value, char *out)
{
	char digits[16];
	size_t count = 0;
	if (value == 0) {
		digits[count++] = '0';
	} else {
		while (value > 0 && count < sizeof(digits)) {
			digits[count++] = (char)('0' + (value % 10u));
			value /= 10u;
		}
	}
	for (size_t i = 0; i < count; i++)
		out[i] = digits[count - 1 - i];
	out[count] = '\0';
}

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

static size_t test_strlen(const char *text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

static int test_bytes_equal(const void *left, const void *right, size_t length)
{
	if (length == 0)
		return 1;
	if (left == NULL || right == NULL)
		return 0;
	int32_tResult compared =
		fun_memory_compare((void *)left, (void *)right, length);
	return fun_error_is_ok(compared.error) && compared.value == 0;
}

static int test_streq(const char *left, const char *right)
{
	if (left == NULL || right == NULL)
		return left == right;
	return fun_string_compare((String)left, (String)right) == 0;
}

static void test_copy_text(char *out, size_t cap, const char *text)
{
	if (text == NULL)
		text = "";
	voidResult copied = fun_string_copy((String)text, out, cap);
	(void)copied;
}

static void test_append_text(char *out, size_t cap, const char *text)
{
	size_t at = test_strlen(out);
	size_t add = test_strlen(text);
	if (at + add + 1 > cap)
		return;
	for (size_t i = 0; i <= add; i++)
		out[at + i] = text[i];
}

static void test_join_path(char *out, size_t cap, const char *parent,
						   const char *child)
{
	size_t parent_len = test_strlen(parent);
	size_t child_len = test_strlen(child);
	if (parent_len + 1 + child_len + 1 > cap) {
		out[0] = '\0';
		return;
	}
	for (size_t i = 0; i < parent_len; i++)
		out[i] = parent[i];
	out[parent_len] = '/';
	for (size_t i = 0; i <= child_len; i++)
		out[parent_len + 1 + i] = child[i];
}

typedef struct {
	int exists;
	size_t length;
	char bytes[TEST_SNAPSHOT_MAX_BYTES];
} TestTreeSnapshot;

static TestTreeSnapshot g_snap_before;
static TestTreeSnapshot g_snap_after;

static void test_snapshot_capture(const char *path, TestTreeSnapshot *snapshot,
								  const char *label)
{
	snapshot->exists = 0;
	snapshot->length = 0;
	TestStatus status = test_platform_snapshot_tree(path, snapshot->bytes,
													sizeof(snapshot->bytes),
													&snapshot->length,
													&snapshot->exists);
	test_check(status == TEST_STATUS_OK, label,
			   status == TEST_STATUS_OVERFLOW ? "snapshot overflow" :
												"snapshot failed");
}

static int test_snapshot_equal(const TestTreeSnapshot *left,
							   const TestTreeSnapshot *right)
{
	return left->exists == right->exists && left->length == right->length &&
		   test_bytes_equal(left->bytes, right->bytes, left->length);
}

static void test_write_text(const char *path, const char *text)
{
	test_check(test_platform_write_file(path, text, test_strlen(text)) ==
				   TEST_STATUS_OK,
			   "write test file", path);
}

static int test_contains(const char *text, const char *needle)
{
	if (text == NULL || needle == NULL)
		return 0;
	return fun_string_index_of((String)text, (String)needle, 0) >= 0;
}

static void test_restore_base_cwd(void)
{
	test_check(test_platform_set_cwd(g_base_cwd) == TEST_STATUS_OK,
			   "restore base cwd", "set_cwd failed");
}

static void test_expect_file_text(const char *path, const char *expected,
								  const char *label)
{
	int equal = 0;
	TestStatus status = test_platform_file_equals_bytes(
		path, expected, test_strlen(expected), &equal);
	test_check(status == TEST_STATUS_OK && equal, label, path);
}

static void test_expect_exists(const char *path, const char *label)
{
	int exists = 0;
	TestStatus status = test_platform_file_exists(path, &exists);
	test_check(status == TEST_STATUS_OK && exists, label, path);
}

static void test_expect_absent(const char *path, const char *label)
{
	int exists = 1;
	TestStatus status = test_platform_file_exists(path, &exists);
	test_check(status == TEST_STATUS_OK && !exists, label, path);
}

static void test_expect_dir(const char *path, const char *label)
{
	int is_directory = 0;
	TestStatus status = test_platform_is_directory(path, &is_directory);
	test_check(status == TEST_STATUS_OK && is_directory, label, path);
}

static void test_expect_no_dot_fun_entries(const char *directory,
										   const char *label)
{
	int found = 0;
	TestStatus status =
		test_platform_dir_has_prefix(directory, ".fun-", &found);
	test_check(status == TEST_STATUS_OK && !found, label,
			   "staging/backup entry remains");
}

typedef struct {
	size_t length;
	char bytes[TEST_SNAPSHOT_MAX_BYTES];
} TestFileSnapshot;

static TestFileSnapshot g_file_before;
static TestFileSnapshot g_file_after;
static TestFileSnapshot g_marker_before[3];
static TestFileSnapshot g_marker_after[3];
static char g_script_buffer[32768];

static void test_file_snapshot_capture(const char *path,
									   TestFileSnapshot *snapshot,
									   const char *label)
{
	snapshot->length = 0;
	TestStatus status = test_platform_read_file(
		path, snapshot->bytes, sizeof(snapshot->bytes), &snapshot->length);
	test_check(status == TEST_STATUS_OK, label, path);
}

static int test_file_snapshot_equal(const TestFileSnapshot *left,
									const TestFileSnapshot *right)
{
	return left->length == right->length &&
		   test_bytes_equal(left->bytes, right->bytes, left->length);
}

static void test_expect_file_snapshot_unchanged(const TestFileSnapshot *before,
												const TestFileSnapshot *after,
												const char *label)
{
	test_check(test_file_snapshot_equal(before, after), label,
			   "file bytes differ");
}

static void test_canonical_spec(const char *value, char *out, size_t cap,
								const char *label)
{
	FunDepSpec spec;
	FunDepSpecError parsed = fun_dep_spec_parse((String)value, &spec);
	if (parsed != FUN_DEP_SPEC_OK) {
		test_check(0, label, fun_dep_spec_error_message(parsed));
		if (cap > 0)
			out[0] = '\0';
		return;
	}
	size_t length = 0;
	FunDepSpecError rendered = fun_dep_spec_render(&spec, out, cap, &length);
	test_check(rendered == FUN_DEP_SPEC_OK && length + 1 <= cap, label,
			   rendered == FUN_DEP_SPEC_OK ?
				   "canonical render overflow" :
				   fun_dep_spec_error_message(rendered));
	if (rendered == FUN_DEP_SPEC_OK && length + 1 <= cap)
		out[length] = '\0';
	else if (cap > 0)
		out[0] = '\0';
}

static void test_compute_digest_hex(const unsigned char *data, size_t length,
									char out[65])
{
	unsigned char hash[32];
	fun_crypto_sha256(data, length, hash);
	static const char digits[] = "0123456789abcdef";
	for (size_t i = 0; i < 32; i++) {
		out[i * 2] = digits[(hash[i] >> 4) & 0x0F];
		out[i * 2 + 1] = digits[hash[i] & 0x0F];
	}
	out[64] = '\0';
}

/* ---------------------------------------------------------------------
 * Capture sinks and acceptance install adapter
 * --------------------------------------------------------------------- */

#define MAX_CAPTURE_LINES 64
#define MAX_CAPTURE_LINE 2304

typedef struct {
	char lines[MAX_CAPTURE_LINES][MAX_CAPTURE_LINE];
	size_t count;
} CaptureLog;

typedef struct {
	int attempts;
	int metadata_calls;
	int archive_calls;
	char metadata_path[1024];
	char archive_path[1024];
	const char *metadata_body;
	size_t metadata_length;
	int metadata_status;
	const unsigned char *archive_body;
	size_t archive_length;
	int archive_status;
} FakeTransport;

typedef struct {
	Config config;
	int active;
	CaptureLog out;
	CaptureLog err;
	FunDependencyOps ops_storage;
	const FunDependencyOps *ops;
	FakeTransport fake;
} TestEnv;

static TestEnv g;

static void test_copy_slice(char *out, size_t out_cap, const char *data,
							size_t length)
{
	size_t copy = length;
	if (copy + 1 > out_cap)
		copy = out_cap - 1;
	for (size_t i = 0; i < copy; i++)
		out[i] = data[i];
	out[copy] = '\0';
}

static void test_capture_out(const char *line, void *context)
{
	TestEnv *env = (TestEnv *)context;
	if (env->out.count < MAX_CAPTURE_LINES)
		test_copy_text(env->out.lines[env->out.count], MAX_CAPTURE_LINE, line);
	env->out.count++;
}

static void test_capture_err(const char *line, void *context)
{
	TestEnv *env = (TestEnv *)context;
	if (env->err.count < MAX_CAPTURE_LINES)
		test_copy_text(env->err.lines[env->err.count], MAX_CAPTURE_LINE, line);
	env->err.count++;
}

static void test_expect_capture(const CaptureLog *log, size_t index,
								const char *expected, const char *label)
{
	test_check(
		index < log->count && test_streq(log->lines[index], expected), label,
		index < log->count ? log->lines[index] : "missing captured line");
}

static void test_expect_capture_count(const CaptureLog *log, size_t expected,
									  const char *label)
{
	if (log->count != expected) {
		char detail[64];
		test_copy_text(detail, sizeof(detail), "count ");
		char number[32];
		test_uint_to_text((unsigned int)log->count, number);
		test_append_text(detail, sizeof(detail), number);
		test_check(0, label, detail);
	} else {
		test_check(1, label, "");
	}
}

/* ---------------------------------------------------------------------
 * In-memory tar/gzip fixture and fake GitHub transport
 * --------------------------------------------------------------------- */

typedef struct {
	const char *name;
	const char *data;
	unsigned int size;
	char type;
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
		size_t name_length = test_strlen(entry->name);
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
			for (size_t j = 0; j < entry->size; j++)
				tar[pos + j] = (unsigned char)entry->data[j];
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

static size_t test_gzip_store(const unsigned char *data, size_t length,
							  unsigned char *out, size_t cap)
{
	size_t total = 10 + 5 + length + 8;
	if (total > cap)
		return 0;
	out[0] = 0x1F;
	out[1] = 0x8B;
	out[2] = 0x08;
	out[3] = 0x00;
	for (size_t i = 4; i < 10; i++)
		out[i] = 0;
	size_t pos = 10;
	out[pos++] = 0x01;
	uint16_t len16 = (uint16_t)length;
	uint16_t nlen16 = (uint16_t)~len16;
	out[pos++] = (unsigned char)(len16 & 0xFF);
	out[pos++] = (unsigned char)((len16 >> 8) & 0xFF);
	out[pos++] = (unsigned char)(nlen16 & 0xFF);
	out[pos++] = (unsigned char)((nlen16 >> 8) & 0xFF);
	for (size_t i = 0; i < length; i++)
		out[pos++] = data[i];
	uint32_t crc = fun_compression_crc32(data, length);
	uint32_t isize = (uint32_t)length;
	out[pos++] = (unsigned char)(crc & 0xFF);
	out[pos++] = (unsigned char)((crc >> 8) & 0xFF);
	out[pos++] = (unsigned char)((crc >> 16) & 0xFF);
	out[pos++] = (unsigned char)((crc >> 24) & 0xFF);
	out[pos++] = (unsigned char)(isize & 0xFF);
	out[pos++] = (unsigned char)((isize >> 8) & 0xFF);
	out[pos++] = (unsigned char)((isize >> 16) & 0xFF);
	out[pos++] = (unsigned char)((isize >> 24) & 0xFF);
	return pos;
}

static unsigned char g_tar_buffer[65536];
static unsigned char g_gzip_buffer[65536];
static size_t g_gzip_length = 0;

static const FixtureEntry g_archive_entries[] = {
	{ "repo-1.0/", NULL, 0, '5' },
	{ "repo-1.0/arch/a.c", "arch\n", 5, '0' },
	{ "repo-1.0/include/h.h", "head\n", 5, '0' },
	{ "repo-1.0/src/s.c", "src\n", 4, '0' },
	{ "repo-1.0/docs/readme.txt", "docs\n", 5, '0' },
};

static void test_build_github_fixture(void)
{
	size_t tar_length = test_tar_build(
		g_tar_buffer, sizeof(g_tar_buffer), g_archive_entries,
		sizeof(g_archive_entries) / sizeof(g_archive_entries[0]));
	test_check(tar_length > 0, "build fixture tar", "tar build failed");
	if (tar_length == 0)
		return;
	g_gzip_length = test_gzip_store(g_tar_buffer, tar_length, g_gzip_buffer,
									sizeof(g_gzip_buffer));
	test_check(g_gzip_length > 0, "build fixture gzip", "gzip build failed");
}

static const char g_default_metadata[] = "{\"tag_name\":\"v1.0.0\"}";

static void test_fake_reset(void)
{
	char *bytes = (char *)&g.fake;
	for (size_t i = 0; i < sizeof(g.fake); i++)
		bytes[i] = 0;
	g.fake.metadata_status = 200;
	g.fake.archive_status = 200;
	g.fake.metadata_body = g_default_metadata;
	g.fake.metadata_length = test_strlen(g_default_metadata);
	g.fake.archive_body = g_gzip_buffer;
	g.fake.archive_length = g_gzip_length;
}

static FunPackageGithubError
test_fake_http_get(const char *host, const char *path, unsigned char *body,
				   size_t capacity, size_t *body_length, int *status_code,
				   int *truncated)
{
	g.fake.attempts++;
	int is_metadata = test_streq(host, "api.github.com");
	const char *source = NULL;
	size_t source_length = 0;
	int status = 200;
	if (is_metadata) {
		g.fake.metadata_calls++;
		test_copy_slice(g.fake.metadata_path, sizeof(g.fake.metadata_path),
						path, test_strlen(path));
		source = g.fake.metadata_body;
		source_length = g.fake.metadata_length;
		status = g.fake.metadata_status;
	} else {
		g.fake.archive_calls++;
		test_copy_slice(g.fake.archive_path, sizeof(g.fake.archive_path), path,
						test_strlen(path));
		source = (const char *)g.fake.archive_body;
		source_length = g.fake.archive_length;
		status = g.fake.archive_status;
	}
	size_t copied = source_length;
	int was_truncated = 0;
	if (copied > capacity) {
		copied = capacity;
		was_truncated = 1;
	}
	if (copied > 0 && source != NULL) {
		for (size_t i = 0; i < copied; i++)
			body[i] = (unsigned char)source[i];
	}
	*body_length = copied;
	*status_code = status;
	*truncated = was_truncated;
	return FUN_PACKAGE_GITHUB_OK;
}

static FunDependencyInstallOutcome
test_acceptance_install(const FunDepSpec *spec, const char *name,
						const char *vendor, size_t vendor_length,
						const FunPackageOps *fs_ops, void *context)
{
	(void)context;
	FunDependencyInstallOutcome outcome = { 0 };
	outcome.status = FUN_DEPENDENCY_INSTALL_OK;
	if (spec == NULL) {
		outcome.status = FUN_DEPENDENCY_INSTALL_ERR_FILE;
		outcome.file_error = FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
		return outcome;
	}
	switch (spec->transport) {
	case FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE: {
		FunPackageGithubResult result;
		result.resolved_tag[0] = '\0';
		result.archive_sha256[0] = '\0';
		FunPackageGithubOps github_ops = { test_fake_http_get };
		FunPackageGithubError error = fun_package_install_github_at(
			spec, name, &result, vendor, vendor_length, &github_ops, fs_ops,
			NULL);
		if (error != FUN_PACKAGE_GITHUB_OK) {
			outcome.status = FUN_DEPENDENCY_INSTALL_ERR_GITHUB;
			outcome.github_error = error;
			return outcome;
		}
		test_copy_text(outcome.pin.resolved_tag,
					   sizeof(outcome.pin.resolved_tag), result.resolved_tag);
		test_copy_text(outcome.pin.archive_sha256,
					   sizeof(outcome.pin.archive_sha256),
					   result.archive_sha256);
		return outcome;
	}
	case FUN_DEP_SPEC_TRANSPORT_GIT: {
		FunPackageGitResult result;
		result.resolved_commit[0] = '\0';
		FunPackageGitError error = fun_package_install_git_at(
			spec, name, &result, vendor, vendor_length,
			fun_package_git_default_ops(), fs_ops, NULL);
		if (error != FUN_PACKAGE_GIT_OK) {
			outcome.status = FUN_DEPENDENCY_INSTALL_ERR_GIT;
			outcome.git_error = error;
			return outcome;
		}
		test_copy_text(outcome.pin.resolved_commit,
					   sizeof(outcome.pin.resolved_commit),
					   result.resolved_commit);
		return outcome;
	}
	case FUN_DEP_SPEC_TRANSPORT_FILE: {
		FunPackageCopyError error = fun_package_install_file_at(
			spec, name, vendor, vendor_length, fs_ops);
		if (error != FUN_PACKAGE_COPY_OK) {
			outcome.status = FUN_DEPENDENCY_INSTALL_ERR_FILE;
			outcome.file_error = error;
		}
		return outcome;
	}
	}
	outcome.status = FUN_DEPENDENCY_INSTALL_ERR_FILE;
	outcome.file_error = FUN_PACKAGE_COPY_ERR_UNSUPPORTED_TRANSPORT;
	return outcome;
}

static ErrorResult test_cli_parse(int argc, const char **argv,
								  HashMap *out_pairs, void *context)
{
	(void)context;
	return fun_cli_parse_args(argc, argv, out_pairs);
}

static void test_env_reset(void)
{
	if (g.active) {
		(void)fun_config_destroy(&g.config);
		g.active = 0;
	}
	g.out.count = 0;
	g.err.count = 0;
	test_fake_reset();
	g.ops_storage = *fun_dependency_default_ops();
	g.ops_storage.install = test_acceptance_install;
	g.ops_storage.write_stdout = test_capture_out;
	g.ops_storage.write_stderr = test_capture_err;
	g.ops_storage.fs_ops = fun_package_default_ops();
	g.ops_storage.vendor = "vendor";
	g.ops_storage.vendor_length = 6;
	g.ops_storage.context = &g;
	g.ops = &g.ops_storage;
}

static void test_env_init_config(const char *project_abs)
{
	FunConfigInitOps init_ops = { 0 };
	init_ops.get_exe_dir = test_platform_get_exe_dir;
	init_ops.exe_dir_context = (void *)project_abs;
	init_ops.cli_parse = test_cli_parse;
	AsyncResult result =
		fun_config_init_with_ops(&g.config, "fun", 0, NULL, init_ops);
	test_check(result.status == ASYNC_COMPLETED, "init scratch config",
			   "config init failed");
	if (result.status == ASYNC_COMPLETED)
		g.active = 1;
}

static void test_begin_project(const char *project_dir, const char *manifest,
							   char *project_abs, size_t project_abs_cap)
{
	test_restore_base_cwd();
	test_env_reset();
	test_check(test_platform_remove_tree(project_dir) == TEST_STATUS_OK,
			   "remove project dir", project_dir);
	test_check(test_platform_make_dirs(project_dir) == TEST_STATUS_OK,
			   "make project dir", project_dir);
	if (manifest != NULL) {
		char manifest_path[2048];
		test_join_path(manifest_path, sizeof(manifest_path), project_dir,
					   "fun.ini");
		test_write_text(manifest_path, manifest);
	}
	test_check(test_platform_get_absolute(project_dir, project_abs,
										  project_abs_cap) == TEST_STATUS_OK,
			   "get project absolute path", project_dir);
	test_check(test_platform_set_cwd(project_abs) == TEST_STATUS_OK,
			   "enter project dir", project_abs);
	test_env_init_config(project_abs);
}

static void test_expect_marker(const char *name, const char *canonical,
							   const char *label)
{
	char path[2048];
	test_join_path(path, sizeof(path), "vendor", name);
	char marker[2048];
	test_join_path(marker, sizeof(marker), path, ".fun-installed");
	test_expect_file_text(marker, canonical, label);
}

/* ---------------------------------------------------------------------
 * Real local git fixture helpers
 * --------------------------------------------------------------------- */

static int test_git_exec(const char *const *args, char *out, size_t out_cap,
						 size_t *out_len, char *err, size_t err_cap)
{
	ProcessResult proc = { 0 };
	proc.stdout_data = out;
	proc.stdout_capacity = out_cap;
	proc.stderr_data = err;
	proc.stderr_capacity = err_cap;
	AsyncResult spawned =
		fun_process_spawn(args[0], (const char **)args, NULL, &proc);
	if (spawned.status == ASYNC_PENDING)
		fun_async_await(&spawned, -1);
	int completed = !fun_error_is_error(spawned.error) &&
					spawned.status == ASYNC_COMPLETED;
	int ok = completed && proc.exit_code == 0;
	if (out != NULL && out_cap > 0) {
		if (completed && proc.stdout_length >= out_cap)
			out[out_cap - 1] = '\0';
		else if (completed)
			out[proc.stdout_length] = '\0';
		else
			out[0] = '\0';
	}
	if (out_len != NULL)
		*out_len = completed ? proc.stdout_length : 0;
	if (err != NULL && err_cap > 0) {
		if (completed) {
			if (proc.stderr_length >= err_cap)
				err[err_cap - 1] = '\0';
			else
				err[proc.stderr_length] = '\0';
		} else if (spawned.error.message != NULL) {
			(void)fun_string_copy((String)spawned.error.message, err, err_cap);
		} else {
			err[0] = '\0';
		}
	}
	(void)fun_process_free(&proc);
	return ok;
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

static void test_git_fixture_create(const char *repo_dir)
{
	test_check(test_platform_make_dirs(repo_dir) == TEST_STATUS_OK,
			   "create real git repo root", repo_dir);
	char path[2048];
	static const char *subdirs[] = { "arch", "include", "src" };
	for (size_t i = 0; i < sizeof(subdirs) / sizeof(subdirs[0]); i++) {
		test_join_path(path, sizeof(path), repo_dir, subdirs[i]);
		test_check(test_platform_make_dirs(path) == TEST_STATUS_OK,
				   "create repo fixture dir", path);
	}
	test_join_path(path, sizeof(path), repo_dir, "arch/x.c");
	test_write_text(path, "arch\n");
	test_join_path(path, sizeof(path), repo_dir, "include/h.h");
	test_write_text(path, "head\n");
	test_join_path(path, sizeof(path), repo_dir, "src/s.c");
	test_write_text(path, "src\n");

	const char *init_args[] = { "git", "-C", repo_dir, "init", "--quiet", NULL };
	test_git_expect_exec(init_args, "git init fixture");
	const char *config_false[] = { "git",			"-C",	 repo_dir, "config",
								   "core.autocrlf", "false", NULL };
	test_git_expect_exec(config_false, "fixture core.autocrlf false");
	const char *add_args[] = { "git", "-C", repo_dir, "add", "-A", NULL };
	test_git_expect_exec(add_args, "git add fixture");
	const char *commit_args[] = { "git",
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
	test_git_expect_exec(commit_args, "git commit fixture");
	const char *tag_args[] = { "git", "-C", repo_dir, "tag", "v1-light", NULL };
	test_git_expect_exec(tag_args, "git tag fixture");
}

static void test_environment_and_snapshot_scaffold(void)
{
	test_group_begin();
	test_restore_base_cwd();
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare scratch work", "prepare_work failed");

	test_snapshot_capture("work/absent-vendor", &g_snap_before,
						  "snapshot absent vendor");
	test_check(g_snap_before.exists == 0, "absent vendor recorded as absent",
			   "");

	test_check(test_platform_make_dirs("work/vendor snapshot/lib") ==
				   TEST_STATUS_OK,
			   "make snapshot fixture dir", "");
	test_write_text("work/vendor snapshot/lib/code.c", "int x;\n");
	test_write_text("work/vendor snapshot/lib/.fun-installed", "spec");
	test_snapshot_capture("work/vendor snapshot", &g_snap_before,
						  "snapshot present vendor");
	test_snapshot_capture("work/vendor snapshot", &g_snap_after,
						  "snapshot present vendor again");
	test_check(g_snap_before.exists == 1 &&
				   test_snapshot_equal(&g_snap_before, &g_snap_after),
			   "identical vendor snapshots compare equal", "");
	test_write_text("work/vendor snapshot/lib/.fun-installed", "changed");
	test_snapshot_capture("work/vendor snapshot", &g_snap_after,
						  "snapshot changed vendor");
	test_check(!test_snapshot_equal(&g_snap_before, &g_snap_after),
			   "changed marker is detected by snapshot", "");
	test_snapshot_capture("work/absent-vendor", &g_snap_before,
						  "snapshot still absent");
	test_snapshot_capture("work/absent-vendor", &g_snap_after,
						  "snapshot still absent again");
	test_check(g_snap_after.exists == 0 &&
				   test_snapshot_equal(&g_snap_before, &g_snap_after),
			   "absent vendor snapshot remains stable", "");

	test_check(test_platform_env_begin("my-project", "avx512", 0) ==
				   TEST_STATUS_OK,
			   "env begin build config", "env begin failed");
	test_check(test_platform_env_end() == TEST_STATUS_OK,
			   "env end build config", "env end failed");
	test_check(test_platform_env_begin(NULL, NULL, 1) == TEST_STATUS_OK,
			   "env begin git hidden", "git hiding self-check failed");
	test_check(test_platform_env_set_build_config("my-project", "avx512") ==
				   TEST_STATUS_OK,
			   "env build config while git hidden", "config self-check failed");
	test_check(test_platform_env_end() == TEST_STATUS_OK, "env end git hidden",
			   "restore self-check failed");
	test_group_end("Environment helper and snapshot scaffold");
}

static void test_sanity_file_install(void)
{
	test_group_begin();
	test_restore_base_cwd();
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare sanity work", "prepare_work failed");
	test_check(test_platform_make_dirs("work/sanity-source/shared/include") ==
				   TEST_STATUS_OK,
			   "make sanity source include dir", "");
	test_check(test_platform_make_dirs("work/sanity-source/shared/arch") ==
				   TEST_STATUS_OK,
			   "make sanity source arch dir", "");
	test_check(test_platform_make_dirs("work/sanity-source/shared/src") ==
				   TEST_STATUS_OK,
			   "make sanity source src dir", "");
	test_write_text("work/sanity-source/shared/arch/a.c", "arch\n");
	test_write_text("work/sanity-source/shared/include/h.h", "head\n");
	test_write_text("work/sanity-source/shared/src/f.c", "src\n");

	char project_abs[2048];
	test_begin_project("work/sanity-project", "name = Demo\n", project_abs,
					   sizeof(project_abs));
	const char *add_args[] = { "add", "file://../sanity-source/shared" };
	int rc = fun_dependency_add(&g.config, 2, add_args, g.ops);
	test_check(rc == 0, "sanity add file dependency exits zero", "");
	test_expect_capture(&g.out, 0,
						"Added shared = file://../sanity-source/shared",
						"sanity add stdout");
	test_expect_capture_count(&g.out, 1, "sanity add stdout count");
	test_expect_capture_count(&g.err, 0, "sanity add stderr empty");
	test_expect_file_text(
		"fun.ini", "name = Demo\nshared = file://../sanity-source/shared\n",
		"sanity manifest bytes");
	test_expect_file_text("vendor/shared/include/h.h", "head\n",
						  "sanity copied include file");
	test_expect_file_text("vendor/shared/arch/a.c", "arch\n",
						  "sanity copied arch file");
	test_expect_absent("vendor/shared/VERSION",
					   "sanity file install omits VERSION");
	test_expect_marker("shared", "file://../sanity-source/shared",
					   "sanity marker bytes");
	test_expect_no_dot_fun_entries("vendor", "sanity no staging entries");
	test_group_end("Sanity file dependency orchestration install");
}

static void test_make_orphan_tree(void)
{
	test_check(test_platform_make_dirs("vendor/ghlib/arch") == TEST_STATUS_OK,
			   "make orphan vendor arch", "");
	test_check(test_platform_make_dirs("vendor/ghlib/include") ==
				   TEST_STATUS_OK,
			   "make orphan vendor include", "");
	test_write_text("vendor/ghlib/arch/orphan.c", "orphan arch\n");
	test_write_text("vendor/ghlib/include/orphan.h", "orphan head\n");
	test_write_text("vendor/ghlib/payload.txt", "keep\n");
	test_write_text("vendor/ghlib/.fun-installed", "orphan-marker");
}

static void test_digest_mismatch_add(void)
{
	test_group_begin();
	test_restore_base_cwd();
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare digest-add work", "prepare_work failed");
	char project_abs[2048];
	test_begin_project("work/digest-add", "name = Demo\n", project_abs,
					   sizeof(project_abs));
	test_make_orphan_tree();
	char actual[65];
	test_compute_digest_hex(g_gzip_buffer, g_gzip_length, actual);
	char wrong[65];
	for (size_t i = 0; i < 64; i++)
		wrong[i] = actual[i] == '0' ? '1' : '0';
	wrong[64] = '\0';
	char spec[256];
	test_copy_text(spec, sizeof(spec), "github://owner/ghlib@v1.0.0#sha256=");
	test_append_text(spec, sizeof(spec), wrong);

	test_file_snapshot_capture("fun.ini", &g_file_before,
							   "digest-add manifest snapshot");
	test_snapshot_capture("vendor", &g_snap_before,
						  "digest-add vendor snapshot");

	const char *args[] = { "add", spec };
	int rc = fun_dependency_add(&g.config, 2, args, g.ops);
	test_check(rc == 1, "digest-add exits one", "");
	test_expect_capture_count(&g.out, 0, "digest-add stdout empty");
	test_expect_capture_count(&g.err, 1, "digest-add stderr count");
	test_expect_capture(&g.err, 0,
						"Error: ghlib: GitHub dependency digest mismatch",
						"digest-add stderr diagnostic");
	test_file_snapshot_capture("fun.ini", &g_file_after,
							   "digest-add manifest after");
	test_expect_file_snapshot_unchanged(&g_file_before, &g_file_after,
										"digest-add manifest byte-identical");
	test_snapshot_capture("vendor", &g_snap_after, "digest-add vendor after");
	test_check(test_snapshot_equal(&g_snap_before, &g_snap_after),
			   "digest-add vendor tree byte-identical", "");
	test_expect_no_dot_fun_entries("vendor",
								   "digest-add no staging or backup entries");
	test_group_end("Digest mismatch add preserves manifest and vendor");
}

static void test_digest_mismatch_install(void)
{
	test_group_begin();
	test_restore_base_cwd();
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare digest-install work", "prepare_work failed");
	char actual[65];
	test_compute_digest_hex(g_gzip_buffer, g_gzip_length, actual);
	char wrong[65];
	for (size_t i = 0; i < 64; i++)
		wrong[i] = actual[i] == '0' ? '1' : '0';
	wrong[64] = '\0';
	char spec[256];
	test_copy_text(spec, sizeof(spec), "github://owner/ghlib@v1.0.0#sha256=");
	test_append_text(spec, sizeof(spec), wrong);
	char manifest[512];
	test_copy_text(manifest, sizeof(manifest), "name = Demo\nghlib = ");
	test_append_text(manifest, sizeof(manifest), spec);
	test_append_text(manifest, sizeof(manifest), "\n");

	char project_abs[2048];
	test_begin_project("work/digest-install", manifest, project_abs,
					   sizeof(project_abs));
	test_make_orphan_tree();
	test_file_snapshot_capture("fun.ini", &g_file_before,
							   "digest-install manifest snapshot");
	test_snapshot_capture("vendor", &g_snap_before,
						  "digest-install vendor snapshot");

	const char *args[] = { "install" };
	int rc = fun_dependency_install(&g.config, 1, args, g.ops);
	test_check(rc == 1, "digest-install exits one", "");
	test_expect_capture_count(&g.out, 0, "digest-install stdout empty");
	test_expect_capture_count(&g.err, 1, "digest-install stderr count");
	test_expect_capture(&g.err, 0,
						"Error: ghlib: GitHub dependency digest mismatch",
						"digest-install stderr diagnostic");
	test_file_snapshot_capture("fun.ini", &g_file_after,
							   "digest-install manifest after");
	test_expect_file_snapshot_unchanged(
		&g_file_before, &g_file_after,
		"digest-install manifest byte-identical");
	test_snapshot_capture("vendor", &g_snap_after,
						  "digest-install vendor after");
	test_check(test_snapshot_equal(&g_snap_before, &g_snap_after),
			   "digest-install vendor tree byte-identical", "");
	test_expect_no_dot_fun_entries(
		"vendor", "digest-install no staging or backup entries");
	test_group_end("Digest mismatch install preserves manifest and vendor");
}

static void test_mixed_install_and_build(void)
{
	test_group_begin();
	if (!test_git_available()) {
		fun_console_write_line(
			"SKIP: Mixed-source install and build (git unavailable)");
		test_group_end(
			"Mixed-source install and build (skipped: git unavailable)");
		return;
	}
	test_restore_base_cwd();
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare mixed work", "prepare_work failed");

	test_check(test_platform_make_dirs("work/shared source/shared/arch") ==
				   TEST_STATUS_OK,
			   "make spaced file arch dir", "");
	test_check(test_platform_make_dirs("work/shared source/shared/include") ==
				   TEST_STATUS_OK,
			   "make spaced file include dir", "");
	test_check(test_platform_make_dirs("work/shared source/shared/src") ==
				   TEST_STATUS_OK,
			   "make spaced file src dir", "");
	test_write_text("work/shared source/shared/arch/f.c", "arch\n");
	test_write_text("work/shared source/shared/include/f.h", "head\n");
	test_write_text("work/shared source/shared/src/f.c", "src\n");
	test_git_fixture_create("work/repo with space");
	char git_commit_out[128];
	char git_commit_err[128];
	const char *rev_parse_args[] = {
		"git", "-C", "work/repo with space", "rev-parse", "v1-light^{commit}",
		NULL
	};
	test_check(test_git_exec(rev_parse_args, git_commit_out,
							 sizeof(git_commit_out), NULL, git_commit_err,
							 sizeof(git_commit_err)),
			   "resolve fixture git commit", git_commit_err);
	char git_commit[64];
	size_t git_commit_length = 0;
	while (git_commit_out[git_commit_length] != '\0' &&
		   git_commit_out[git_commit_length] != '\n' &&
		   git_commit_length + 1 < sizeof(git_commit)) {
		git_commit[git_commit_length] = git_commit_out[git_commit_length];
		git_commit_length++;
	}
	git_commit[git_commit_length] = '\0';
	char git_version[80];
	test_copy_text(git_version, sizeof(git_version), git_commit);
	test_append_text(git_version, sizeof(git_version), "\n");
	char repo_abs[2048];
	test_check(test_platform_get_absolute("work/repo with space", repo_abs,
										  sizeof(repo_abs)) == TEST_STATUS_OK,
			   "get spaced repo absolute path", "");
	for (size_t i = 0; repo_abs[i] != '\0'; i++) {
		if (repo_abs[i] == '\\')
			repo_abs[i] = '/';
	}
	char git_spec[2300];
	test_copy_text(git_spec, sizeof(git_spec), "git+file://");
	test_append_text(git_spec, sizeof(git_spec), repo_abs);
	test_append_text(git_spec, sizeof(git_spec), "@v1-light");
	char manifest[4096];
	test_copy_text(manifest, sizeof(manifest),
				   "name = Demo\n"
				   "ghlib = github://owner/ghlib@v1.0.0\n"
				   "fundamental = github://owner/fundamental@v0.3.1\n"
				   "gitlib = ");
	test_append_text(manifest, sizeof(manifest), git_spec);
	test_append_text(manifest, sizeof(manifest),
					 "\nfiledep = file://../shared source/shared\n");
	char project_abs[2048];
	test_begin_project("work/project with space", manifest, project_abs,
					   sizeof(project_abs));
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK,
			   "make mixed project src", "");
	test_write_text("src/main.c", "int mainCRTStartup(void){return 0;}\n"
								  "void _start(void){}\n");
	test_file_snapshot_capture("fun.ini", &g_file_before,
							   "mixed manifest snapshot before install");

	const char *install_args[] = { "install" };
	test_fake_reset();
	int rc = fun_dependency_install(&g.config, 1, install_args, g.ops);
	test_check(rc == 0, "mixed install exits zero", "");
	test_expect_capture(&g.out, 0, "Installed ghlib",
						"mixed install ghlib stdout");
	test_expect_capture(&g.out, 1, "Installed fundamental",
						"mixed install fundamental stdout");
	test_expect_capture(&g.out, 2, "Installed gitlib",
						"mixed install gitlib stdout");
	test_expect_capture(&g.out, 3, "Installed filedep",
						"mixed install filedep stdout");
	test_expect_capture_count(&g.out, 4, "mixed install stdout count");
	test_expect_capture_count(&g.err, 0, "mixed install stderr empty");

	test_file_snapshot_capture("fun.ini", &g_file_after,
							   "mixed manifest after install");
	test_expect_file_snapshot_unchanged(&g_file_before, &g_file_after,
										"mixed manifest unchanged by install");

	test_expect_file_text("vendor/ghlib/arch/a.c", "arch\n",
						  "mixed ghlib arch tree");
	test_expect_file_text("vendor/ghlib/include/h.h", "head\n",
						  "mixed ghlib include tree");
	test_expect_file_text("vendor/ghlib/src/s.c", "src\n",
						  "mixed ghlib src tree");
	test_expect_file_text("vendor/ghlib/VERSION", "v1.0.0\n",
						  "mixed ghlib VERSION");
	test_expect_file_text("vendor/fundamental/VERSION", "v0.3.1\n",
						  "mixed fundamental VERSION");
	test_expect_file_text("vendor/gitlib/VERSION", git_version,
						  "mixed gitlib VERSION");
	test_expect_absent("vendor/filedep/VERSION", "mixed filedep omits VERSION");
	test_expect_file_text("vendor/gitlib/arch/x.c", "arch\n",
						  "mixed gitlib arch tree");
	test_expect_file_text("vendor/gitlib/include/h.h", "head\n",
						  "mixed gitlib include tree");
	test_expect_file_text("vendor/gitlib/src/s.c", "src\n",
						  "mixed gitlib src tree");
	test_expect_file_text("vendor/filedep/arch/f.c", "arch\n",
						  "mixed filedep arch tree");
	test_expect_file_text("vendor/filedep/include/f.h", "head\n",
						  "mixed filedep include tree");
	test_expect_file_text("vendor/filedep/src/f.c", "src\n",
						  "mixed filedep src tree");
	char canonical[2048];
	test_canonical_spec("github://owner/ghlib@v1.0.0", canonical,
						sizeof(canonical), "mixed ghlib canonical");
	test_expect_marker("ghlib", canonical, "mixed ghlib marker");
	test_canonical_spec("github://owner/fundamental@v0.3.1", canonical,
						sizeof(canonical), "mixed fundamental canonical");
	test_expect_marker("fundamental", canonical, "mixed fundamental marker");
	test_canonical_spec(git_spec, canonical, sizeof(canonical),
						"mixed gitlib canonical");
	test_expect_marker("gitlib", canonical, "mixed gitlib marker");
	test_canonical_spec("file://../shared source/shared", canonical,
						sizeof(canonical), "mixed filedep canonical");
	test_expect_marker("filedep", canonical, "mixed filedep marker");
	test_expect_no_dot_fun_entries("vendor",
								   "mixed no staging or backup entries");

	test_file_snapshot_capture("fun.ini", &g_file_before,
							   "mixed manifest snapshot before build");
	test_file_snapshot_capture("vendor/ghlib/.fun-installed",
							   &g_marker_before[0],
							   "mixed ghlib marker snapshot");
	test_file_snapshot_capture("vendor/gitlib/.fun-installed",
							   &g_marker_before[1],
							   "mixed gitlib marker snapshot");
	test_file_snapshot_capture("vendor/filedep/.fun-installed",
							   &g_marker_before[2],
							   "mixed filedep marker snapshot");

	int env_started = 0;
	int generated_ok = 0;
	char generation_error[512];
	generation_error[0] = '\0';
	TestStatus env_begin = test_platform_env_begin("my-project", "avx512", 0);
	test_check(env_begin == TEST_STATUS_OK, "mixed env begin build config",
			   "env begin failed");
	if (env_begin == TEST_STATUS_OK) {
		env_started = 1;
		BuildGenerationResult generated = build_generate_current();
		generated_ok = generated.status == BUILD_GENERATED_SUCCESS;
		if (!generated_ok && generated.error_message != NULL)
			test_copy_text(generation_error, sizeof(generation_error),
						   generated.error_message);
	}
	TestStatus env_end = TEST_STATUS_FAIL;
	if (env_started)
		env_end = test_platform_env_end();
	test_check(env_end == TEST_STATUS_OK, "mixed env end restores environment",
			   "env end failed");
	test_check(generated_ok, "mixed build generation succeeds",
			   generation_error);

	const char *script = build_platform_get_script();
	test_check(test_platform_path_kind(script, &(TestPathKind){ 0 }) ==
				   TEST_STATUS_OK,
			   "mixed build script probe", script);
	test_expect_exists(script, "mixed generated build script exists");
	size_t script_length = 0;
	TestStatus read_status = test_platform_read_file(
		script, g_script_buffer, sizeof(g_script_buffer) - 1, &script_length);
	if (read_status == TEST_STATUS_OK)
		g_script_buffer[script_length] = '\0';
	else
		g_script_buffer[0] = '\0';
	test_check(read_status == TEST_STATUS_OK, "read mixed build script",
			   script);
	test_check(test_contains(g_script_buffer, "-I vendor/ghlib/include"),
			   "mixed script includes ghlib path", g_script_buffer);
	test_check(test_contains(g_script_buffer, "-I vendor/fundamental/include"),
			   "mixed script includes fundamental path", g_script_buffer);
	test_check(test_contains(g_script_buffer, "vendor/fundamental/src/s.c"),
			   "mixed script compiles fundamental source", g_script_buffer);
	test_check(test_contains(g_script_buffer, "vendor/fundamental/VERSION") ||
				   test_contains(g_script_buffer,
								 "vendor\\fundamental\\VERSION"),
			   "mixed script reads fundamental VERSION", g_script_buffer);
	test_check(test_contains(g_script_buffer, "-I vendor/gitlib/include"),
			   "mixed script includes gitlib path", g_script_buffer);
	test_check(test_contains(g_script_buffer, "-I vendor/filedep/include"),
			   "mixed script includes filedep path", g_script_buffer);

	test_file_snapshot_capture("fun.ini", &g_file_after,
							   "mixed manifest after build");
	test_expect_file_snapshot_unchanged(&g_file_before, &g_file_after,
										"mixed manifest unchanged by build");
	static const char *marker_paths[] = {
		"vendor/ghlib/.fun-installed",
		"vendor/gitlib/.fun-installed",
		"vendor/filedep/.fun-installed",
	};
	for (size_t i = 0; i < 3; i++) {
		test_file_snapshot_capture(marker_paths[i], &g_marker_after[i],
								   "mixed marker snapshot after build");
		test_expect_file_snapshot_unchanged(&g_marker_before[i],
											&g_marker_after[i],
											"mixed marker unchanged by build");
	}
	test_group_end("Mixed-source install and build with spaces");
}

static void test_github_only_no_git(void)
{
	test_group_begin();
	test_restore_base_cwd();
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare no-git work", "prepare_work failed");
	const char *manifest = "name = Demo\nghlib = github://owner/ghlib@v1.0.0\n";
	char project_abs[2048];
	test_begin_project("work/nogit project", manifest, project_abs,
					   sizeof(project_abs));
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK,
			   "make no-git project src", "");
	test_write_text("src/main.c", "int mainCRTStartup(void){return 0;}\n"
								  "void _start(void){}\n");
	test_file_snapshot_capture("fun.ini", &g_file_before,
							   "no-git manifest snapshot");

	int env_started = 0;
	int installed_rc = -1;
	int generated_ok = 0;
	char generation_error[512];
	generation_error[0] = '\0';
	TestStatus env_begin = test_platform_env_begin(NULL, NULL, 1);
	test_check(env_begin == TEST_STATUS_OK, "no-git env begin hides git",
			   "git hiding self-check failed");
	if (env_begin == TEST_STATUS_OK) {
		env_started = 1;
		const char *install_args[] = { "install" };
		installed_rc =
			fun_dependency_install(&g.config, 1, install_args, g.ops);
		TestStatus config_status =
			test_platform_env_set_build_config("my-project", "avx512");
		test_check(config_status == TEST_STATUS_OK,
				   "no-git build config while git hidden",
				   "config self-check failed");
		if (config_status == TEST_STATUS_OK) {
			BuildGenerationResult generated = build_generate_current();
			generated_ok = generated.status == BUILD_GENERATED_SUCCESS;
			if (!generated_ok && generated.error_message != NULL)
				test_copy_text(generation_error, sizeof(generation_error),
							   generated.error_message);
		}
	}
	TestStatus env_end = TEST_STATUS_FAIL;
	if (env_started)
		env_end = test_platform_env_end();
	test_check(env_end == TEST_STATUS_OK,
			   "no-git env end restores git resolution",
			   "restore self-check failed");

	test_check(installed_rc == 0, "no-git install exits zero", "");
	test_expect_capture(&g.out, 0, "Installed ghlib", "no-git install stdout");
	test_expect_capture_count(&g.out, 1, "no-git install stdout count");
	test_expect_capture_count(&g.err, 0, "no-git install stderr empty");
	test_expect_file_text("vendor/ghlib/arch/a.c", "arch\n",
						  "no-git ghlib arch tree");
	test_expect_file_text("vendor/ghlib/include/h.h", "head\n",
						  "no-git ghlib include tree");
	test_expect_file_text("vendor/ghlib/src/s.c", "src\n",
						  "no-git ghlib src tree");
	test_expect_file_text("vendor/ghlib/VERSION", "v1.0.0\n",
						  "no-git ghlib VERSION");
	char canonical[2048];
	test_canonical_spec("github://owner/ghlib@v1.0.0", canonical,
						sizeof(canonical), "no-git ghlib canonical");
	test_expect_marker("ghlib", canonical, "no-git ghlib marker");
	test_expect_no_dot_fun_entries("vendor", "no-git no staging entries");
	test_check(generated_ok, "no-git build generation succeeds",
			   generation_error);

	const char *script = build_platform_get_script();
	test_expect_exists(script, "no-git generated build script exists");
	size_t script_length = 0;
	TestStatus read_status = test_platform_read_file(
		script, g_script_buffer, sizeof(g_script_buffer) - 1, &script_length);
	if (read_status == TEST_STATUS_OK)
		g_script_buffer[script_length] = '\0';
	else
		g_script_buffer[0] = '\0';
	test_check(read_status == TEST_STATUS_OK, "read no-git build script",
			   script);
	test_check(test_contains(g_script_buffer, "-I vendor/ghlib/include"),
			   "no-git script includes ghlib path", g_script_buffer);

	test_file_snapshot_capture("fun.ini", &g_file_after,
							   "no-git manifest after build");
	test_expect_file_snapshot_unchanged(
		&g_file_before, &g_file_after,
		"no-git manifest unchanged by install and build");
	test_group_end("GitHub-only install and build with git hidden");
}

int test_main(void)
{
	fun_console_write_line("Running dependency-acceptance tests:");
	test_check(test_platform_get_cwd(g_base_cwd, sizeof(g_base_cwd)) ==
				   TEST_STATUS_OK,
			   "get initial cwd", "get_cwd failed");
	test_build_github_fixture();
	test_environment_and_snapshot_scaffold();
	test_sanity_file_install();
	test_digest_mismatch_add();
	test_digest_mismatch_install();
	test_mixed_install_and_build();
	test_github_only_no_git();
	test_restore_base_cwd();
	test_check(test_platform_cleanup_work() == TEST_STATUS_OK,
			   "cleanup work dir", "cleanup_work failed");

	fun_console_write("Passed groups: ");
	char number[16];
	test_uint_to_text((unsigned int)g_passes, number);
	fun_console_write_line(number);
	fun_console_write("Total checks: ");
	test_uint_to_text((unsigned int)g_checks, number);
	fun_console_write_line(number);
	fun_console_write("Failed checks: ");
	test_uint_to_text((unsigned int)g_failures, number);
	fun_console_write_line(number);
	if (g_failures == 0) {
		fun_console_write_line("All dependency-acceptance tests passed!");
		return 0;
	}
	fun_console_write_line("dependency-acceptance tests FAILED");
	return 1;
}
