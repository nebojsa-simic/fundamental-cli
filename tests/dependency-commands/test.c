/* dependency-commands integration tests (no platform headers, no stdlib) */
#include "platform.h"

#include "build/generator.h"
#include "commands/cmd_build.h"
#include "commands/cmd_init.h"
#include "config/cliParser.h"
#include "config/configInternal.h"
#include "fundamental/async/async.h"
#include "fundamental/console/console.h"
#include "fundamental/error/error.h"
#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"
#include "package/dependency.h"
#include "package/manifest.h"
#include "package/marker.h"
#include "package/spec.h"

static int g_checks = 0;
static int g_failures = 0;
static int g_passes = 0;
static int g_group_failures = 0;
static char g_base_cwd[2048];
static char g_join_tmp[32768];
static char g_manifest_buffer[32768];
static char g_script_read_buffer[32768];
static int g_init_chmod_failure_mode = 0;
static int g_init_chmod_cleanup_calls = 0;
static int g_init_chmod_cleanup_mode = -1;
static int g_build_override = 0;
static int g_build_capture_enabled = 0;
static BuildExecutionResult g_build_override_value;

void fun_manifest_test_between_passes(void)
{
}

#define DIGEST_OLD \
	"0000000000000000000000000000000000000000000000000000000000000000"
#define DIGEST_NEW \
	"1111111111111111111111111111111111111111111111111111111111111111"
#define DIGEST_ALT \
	"2222222222222222222222222222222222222222222222222222222222222222"
#define DIGEST_UPPER \
	"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
#define DIGEST_A_LOWER \
	"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define COMMIT_OLD "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define COMMIT_NEW "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define COMMIT_UPPER "CF640C350E5692DDD0B244B204B7D1D5FF850ED1"
#define COMMIT_UPPER_LOWER "cf640c350e5692ddd0b244b204b7d1d5ff850ed1"

/* ---------------------------------------------------------------------
 * Test framework and assertion helpers
 * --------------------------------------------------------------------- */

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

static void test_append_text(char *out, size_t cap, const char *text)
{
	voidResult joined =
		fun_string_join(out, text, g_join_tmp, sizeof(g_join_tmp));
	test_check(fun_error_is_ok(joined.error), "append test text",
			   "join failed");
	if (fun_error_is_ok(joined.error)) {
		voidResult copied = fun_string_copy(g_join_tmp, out, cap);
		test_check(fun_error_is_ok(copied.error), "copy appended text",
				   "copy failed");
	}
}

static void test_join_path(char *out, size_t cap, const char *parent,
						   const char *child)
{
	voidResult joined =
		fun_string_join(parent, "/", g_join_tmp, sizeof(g_join_tmp));
	test_check(fun_error_is_ok(joined.error), "join path prefix",
			   "join failed");
	if (fun_error_is_ok(joined.error)) {
		voidResult copied = fun_string_copy(g_join_tmp, out, cap);
		test_check(fun_error_is_ok(copied.error), "copy path prefix",
				   "copy failed");
	}
	if (fun_error_is_error(joined.error))
		return;
	char tmp[4096];
	voidResult joined2 = fun_string_join(out, child, tmp, sizeof(tmp));
	test_check(fun_error_is_ok(joined2.error), "join path child",
			   "join failed");
	if (fun_error_is_ok(joined2.error))
		(void)fun_string_copy(tmp, out, cap);
}

static int test_streq(const char *left, const char *right)
{
	if (left == NULL || right == NULL)
		return left == right;
	return fun_string_compare(left, right) == 0;
}

static int test_contains(const char *text, const char *needle)
{
	if (text == NULL || needle == NULL)
		return 0;
	return fun_string_index_of(text, needle, 0) >= 0;
}

static int test_bytes_eq(const void *left, const void *right, size_t length)
{
	if (length == 0)
		return 1;
	if (left == NULL || right == NULL)
		return 0;
	int32_tResult compared =
		fun_memory_compare((void *)left, (void *)right, length);
	return fun_error_is_ok(compared.error) && compared.value == 0;
}

static void test_restore_base_cwd(void)
{
	test_check(test_platform_set_cwd(g_base_cwd) == TEST_STATUS_OK,
			   "restore base cwd", "set_cwd failed");
}

static void test_expect_file_bytes(const char *path, const void *data,
								   size_t size, const char *label)
{
	int equal = 0;
	TestStatus status =
		test_platform_file_equals_bytes(path, data, size, &equal);
	test_check(status == TEST_STATUS_OK && equal, label, path);
}

static void test_expect_file_text(const char *path, const char *expected,
								  const char *label)
{
	test_expect_file_bytes(path, expected, (size_t)fun_string_length(expected),
						   label);
}

static void test_expect_absent(const char *path, const char *label)
{
	int exists = 1;
	TestStatus status = test_platform_file_exists(path, &exists);
	test_check(status == TEST_STATUS_OK && !exists, label, path);
}

static void test_expect_exists(const char *path, const char *label)
{
	int exists = 0;
	TestStatus status = test_platform_file_exists(path, &exists);
	test_check(status == TEST_STATUS_OK && exists, label, path);
}

static void test_expect_dir(const char *path, const char *label)
{
	int is_dir = 0;
	TestStatus status = test_platform_is_directory(path, &is_dir);
	test_check(status == TEST_STATUS_OK && is_dir, label, path);
}

static void test_write_text(const char *path, const char *text)
{
	test_check(test_platform_write_file(path, text,
										(size_t)fun_string_length(text)) ==
				   TEST_STATUS_OK,
			   "write test file", path);
}

static void test_read_text(const char *path, char *out, size_t cap,
						   size_t *out_size)
{
	*out_size = 0;
	TestStatus status = test_platform_read_file(path, out, cap, out_size);
	if (status != TEST_STATUS_OK)
		out[0] = '\0';
	else
		out[*out_size] = '\0';
}

static void test_expect_file_contains(const char *path, const char *needle,
									  const char *label)
{
	size_t size = 0;
	test_read_text(path, g_script_read_buffer, sizeof(g_script_read_buffer),
				   &size);
	test_check(size > 0 && test_contains(g_script_read_buffer, needle), label,
			   needle);
}

static void test_expect_file_not_contains(const char *path, const char *needle,
										  const char *label)
{
	size_t size = 0;
	test_read_text(path, g_script_read_buffer, sizeof(g_script_read_buffer),
				   &size);
	test_check(size > 0 && !test_contains(g_script_read_buffer, needle), label,
			   needle);
}

/* ---------------------------------------------------------------------
 * Capture sink and fake installer
 * --------------------------------------------------------------------- */

#define MAX_CAPTURE_LINES 128
#define MAX_CAPTURE_LINE 2304
#define FAKE_MAX_RULES 80

typedef struct {
	char lines[MAX_CAPTURE_LINES][MAX_CAPTURE_LINE];
	size_t count;
} CaptureLog;

typedef struct {
	char name[256];
	int mode; /* 0 success, 1 github error, 2 git error, 3 file error */
	int error_value;
	char tag[256];
	char digest[65];
	char commit[65];
	int create_tree;
	char payload[64];
	int fundamental_tree;
	int arm_scan_fail;
} FakeRule;

typedef struct {
	Config config;
	int active;
	CaptureLog out;
	CaptureLog err;
	FakeRule def;
	FakeRule rules[FAKE_MAX_RULES];
	size_t rule_count;
	size_t call_count;
	char call_names[FAKE_MAX_RULES][256];
	char call_specs[FAKE_MAX_RULES][2100];
	FunDependencyOps ops_storage;
	const FunDependencyOps *ops;
	FunPackageOps fs_storage;
} TestEnv;

static TestEnv g;

static bool test_unresolved_exe_dir(char *out_dir, size_t buf_size,
									void *context);

static void test_copy_text(char *out, size_t cap, const char *text)
{
	if (text == NULL)
		text = "";
	voidResult copied = fun_string_copy(text, out, cap);
	(void)copied;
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

int fun_init_test_chmod_failure_mode(void)
{
	return g_init_chmod_failure_mode;
}

void fun_init_test_chmod_cleaned(int mode)
{
	g_init_chmod_cleanup_calls++;
	g_init_chmod_cleanup_mode = mode;
}

int fun_build_test_execution_result(BuildExecutionResult *out)
{
	if (!g_build_override)
		return 0;
	*out = g_build_override_value;
	out->error_message = (String) "";
	return 1;
}

int fun_build_test_capture_failure_line(const char *line)
{
	if (!g_build_capture_enabled)
		return 0;
	test_capture_out(line, &g);
	return 1;
}

static void env_reset_fake(void)
{
	g.rule_count = 0;
	g.call_count = 0;
	g.def.mode = 0;
	g.def.error_value = 0;
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v1.0.0");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	test_copy_text(g.def.commit, sizeof(g.def.commit), COMMIT_NEW);
	g.def.create_tree = 1;
	test_copy_text(g.def.payload, sizeof(g.def.payload), "new");
	g.def.fundamental_tree = 0;
	g.def.arm_scan_fail = 0;
}

static FakeRule *test_add_rule(const char *name, int mode, int error_value)
{
	if (g.rule_count >= FAKE_MAX_RULES) {
		test_check(0, "fake rule capacity", "too many rules");
		return &g.rules[FAKE_MAX_RULES - 1];
	}
	FakeRule *rule = &g.rules[g.rule_count++];
	*rule = g.def;
	test_copy_text(rule->name, sizeof(rule->name), name);
	rule->mode = mode;
	rule->error_value = error_value;
	return rule;
}

static FakeRule *test_find_rule(const char *name)
{
	for (size_t i = 0; i < g.rule_count; i++) {
		if (test_streq(g.rules[i].name, name))
			return &g.rules[i];
	}
	return NULL;
}

static FunDependencyInstallOutcome
test_fake_install(const FunDepSpec *spec, const char *name, const char *vendor,
				  size_t vendor_length, const FunPackageOps *fs_ops,
				  void *context)
{
	TestEnv *env = (TestEnv *)context;
	(void)vendor_length;
	size_t index = env->call_count;
	if (index < FAKE_MAX_RULES) {
		test_copy_text(env->call_names[index], 256, name);
		char rendered[2100];
		size_t length = 0;
		FunDepSpecError error =
			fun_dep_spec_render(spec, rendered, sizeof(rendered), &length);
		if (error == FUN_DEP_SPEC_OK)
			test_copy_text(env->call_specs[index], 2100, rendered);
		else
			test_copy_text(env->call_specs[index], 2100, "<unrenderable>");
	}
	env->call_count++;
	const FakeRule *rule = test_find_rule(name);
	if (rule == NULL)
		rule = &env->def;
	FunDependencyInstallOutcome outcome = { 0 };
	outcome.status = FUN_DEPENDENCY_INSTALL_OK;
	if (rule->mode == 1) {
		outcome.status = FUN_DEPENDENCY_INSTALL_ERR_GITHUB;
		outcome.github_error = (FunPackageGithubError)rule->error_value;
		return outcome;
	}
	if (rule->mode == 2) {
		outcome.status = FUN_DEPENDENCY_INSTALL_ERR_GIT;
		outcome.git_error = (FunPackageGitError)rule->error_value;
		return outcome;
	}
	if (rule->mode == 3) {
		outcome.status = FUN_DEPENDENCY_INSTALL_ERR_FILE;
		outcome.file_error = (FunPackageCopyError)rule->error_value;
		return outcome;
	}
	if (rule->create_tree) {
		char directory[1024];
		char path[1024];
		test_join_path(directory, sizeof(directory), vendor, name);
		test_check(test_platform_make_dirs(vendor) == TEST_STATUS_OK,
				   "fake install creates vendor root", vendor);
		FunPackageCopyError created = FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT;
		if (fs_ops != NULL)
			created = fs_ops->create_directory(
				directory, (size_t)fun_string_length(directory));
		test_check(created == FUN_PACKAGE_COPY_OK ||
					   created == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
				   "fake install creates vendor dir", directory);
		if (rule->fundamental_tree) {
			test_join_path(path, sizeof(path), directory, "arch/a.c");
			char parent[1024];
			test_join_path(parent, sizeof(parent), directory, "arch");
			(void)test_platform_make_dirs(parent);
			test_write_text(path, "arch\n");
			test_join_path(parent, sizeof(parent), directory, "include");
			(void)test_platform_make_dirs(parent);
			test_join_path(path, sizeof(path), directory, "include/h.h");
			test_write_text(path, "include\n");
			test_join_path(parent, sizeof(parent), directory, "src");
			(void)test_platform_make_dirs(parent);
			test_join_path(path, sizeof(path), directory, "src/s.c");
			test_write_text(path, "src\n");
		} else if (rule->payload[0] != '\0') {
			test_join_path(path, sizeof(path), directory, "payload.txt");
			test_write_text(path, rule->payload);
		}
		if (spec->transport == FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE &&
			rule->tag[0] != '\0') {
			test_join_path(path, sizeof(path), directory, "VERSION");
			char version_text[300];
			test_copy_text(version_text, sizeof(version_text), rule->tag);
			test_append_text(version_text, sizeof(version_text), "\n");
			test_write_text(path, version_text);
		} else if (spec->transport == FUN_DEP_SPEC_TRANSPORT_GIT &&
				   rule->commit[0] != '\0') {
			test_join_path(path, sizeof(path), directory, "VERSION");
			char version_text[300];
			test_copy_text(version_text, sizeof(version_text), rule->commit);
			test_append_text(version_text, sizeof(version_text), "\n");
			test_write_text(path, version_text);
		}
	}
	test_copy_text(outcome.pin.resolved_tag, sizeof(outcome.pin.resolved_tag),
				   rule->tag);
	test_copy_text(outcome.pin.archive_sha256,
				   sizeof(outcome.pin.archive_sha256), rule->digest);
	test_copy_text(outcome.pin.resolved_commit,
				   sizeof(outcome.pin.resolved_commit), rule->commit);
	if (rule->arm_scan_fail)
		fun_config_test_fail_scan_read(1, ERROR_RESULT_FILE_IO_FAILED);
	return outcome;
}

/* ---------------------------------------------------------------------
 * Environment helpers
 * --------------------------------------------------------------------- */

static ErrorResult test_cli_parse(int argc, const char **argv,
								  HashMap *out_pairs, void *context)
{
	(void)context;
	return fun_cli_parse_args(argc, argv, out_pairs);
}

static void env_end(void)
{
	if (g.active) {
		(void)fun_config_destroy(&g.config);
		g.active = 0;
	}
	fun_config_test_reset_ini_seams();
}

static void env_begin(void)
{
	test_restore_base_cwd();
	env_end();
	g.out.count = 0;
	g.err.count = 0;
	g_init_chmod_failure_mode = 0;
	g_init_chmod_cleanup_calls = 0;
	g_init_chmod_cleanup_mode = -1;
	g_build_override = 0;
	g_build_capture_enabled = 0;
	env_reset_fake();
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare scratch work dir", "prepare_work failed");
	g.ops_storage = *fun_dependency_default_ops();
	g.ops_storage.install = test_fake_install;
	g.ops_storage.write_stdout = test_capture_out;
	g.ops_storage.write_stderr = test_capture_err;
	g.ops_storage.fs_ops = fun_package_default_ops();
	g.ops_storage.vendor = "work/vendor";
	g.ops_storage.vendor_length = (size_t)fun_string_length("work/vendor");
	g.ops_storage.context = &g;
	g.ops = &g.ops_storage;
}

static void env_set_vendor(const char *vendor)
{
	g.ops_storage.vendor = vendor;
	g.ops_storage.vendor_length = (size_t)fun_string_length(vendor);
}

static void env_init_config(const char *exe_context, int argc,
							const char **argv)
{
	FunConfigInitOps init_ops = { 0 };
	init_ops.get_exe_dir = test_platform_get_exe_dir;
	init_ops.exe_dir_context = (void *)exe_context;
	init_ops.cli_parse = test_cli_parse;
	AsyncResult result =
		fun_config_init_with_ops(&g.config, "fun", argc, argv, init_ops);
	test_check(result.status == ASYNC_COMPLETED, "init scratch config",
			   "config init failed");
	if (result.status == ASYNC_COMPLETED)
		g.active = 1;
}

static void env_start_manifest(const char *manifest)
{
	env_begin();
	if (manifest != NULL)
		test_write_text("work/fun.ini", manifest);
	env_init_config("work", 0, NULL);
}

static void env_start_empty_manifest(void)
{
	env_start_manifest(NULL);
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

static void test_expect_capture_contains(const CaptureLog *log,
										 const char *needle, const char *label)
{
	int found = 0;
	for (size_t i = 0; i < log->count && i < MAX_CAPTURE_LINES; i++) {
		if (test_contains(log->lines[i], needle)) {
			found = 1;
			break;
		}
	}
	test_check(found, label, needle);
}

static void test_expect_capture_absent(const CaptureLog *log,
									   const char *needle, const char *label)
{
	int found = 0;
	for (size_t i = 0; i < log->count && i < MAX_CAPTURE_LINES; i++) {
		if (test_contains(log->lines[i], needle)) {
			found = 1;
			break;
		}
	}
	test_check(!found, label, needle);
}

static size_t test_capture_index(const CaptureLog *log, const char *needle)
{
	for (size_t i = 0; i < log->count && i < MAX_CAPTURE_LINES; i++) {
		if (test_contains(log->lines[i], needle))
			return i;
	}
	return (size_t)-1;
}

/* Build manifest text with `count` file dependencies starting at `start`. */
static void test_build_many_manifest(int start, int count)
{
	test_copy_text(g_manifest_buffer, sizeof(g_manifest_buffer), "");
	for (int i = 0; i < count; i++) {
		int value = start + i;
		char number[16];
		test_uint_to_text((unsigned int)value, number);
		char line[128];
		test_copy_text(line, sizeof(line), "dep");
		test_append_text(line, sizeof(line), number);
		test_append_text(line, sizeof(line), " = file://work/f");
		test_append_text(line, sizeof(line), number);
		test_append_text(line, sizeof(line), "\n");
		test_append_text(g_manifest_buffer, sizeof(g_manifest_buffer), line);
	}
}

/* ---------------------------------------------------------------------
 * Marker tests
 * --------------------------------------------------------------------- */

static FunPackageCopyError g_seam_write_result;
static FunPackageCopyError g_seam_read_result;
static FunPackageMarkerReadStatus g_seam_read_status;
static char g_seam_marker_bytes[FUN_PACKAGE_MARKER_MAX_BYTES];
static size_t g_seam_marker_length;
static size_t g_seam_write_calls;
static size_t g_seam_read_calls;

static FunPackageCopyError test_seam_write_marker_file(const char *path,
													   size_t path_length,
													   const char *bytes,
													   size_t bytes_length)
{
	(void)path;
	(void)path_length;
	(void)bytes;
	(void)bytes_length;
	g_seam_write_calls++;
	return g_seam_write_result;
}

static FunPackageCopyError
test_seam_read_marker_file(const char *path, size_t path_length, char *buffer,
						   size_t capacity, size_t *length,
						   FunPackageMarkerReadStatus *status)
{
	(void)path;
	(void)path_length;
	g_seam_read_calls++;
	*length = 0;
	*status = g_seam_read_status;
	if (g_seam_read_result != FUN_PACKAGE_COPY_OK)
		return g_seam_read_result;
	if (g_seam_read_status == FUN_PACKAGE_MARKER_READ_OK) {
		if (g_seam_marker_length > capacity)
			return FUN_PACKAGE_COPY_ERR_IO;
		if (g_seam_marker_length > 0)
			(void)fun_memory_copy(g_seam_marker_bytes, buffer,
								  g_seam_marker_length);
		*length = g_seam_marker_length;
	}
	return FUN_PACKAGE_COPY_OK;
}

static void test_marker_spec_length(void)
{
	const FunPackageOps *fs = fun_package_default_ops();
	const char *vendor = "work/vendor";
	size_t vendor_length = (size_t)fun_string_length(vendor);
	const char *keep = "file://keep";
	size_t keep_length = (size_t)fun_string_length(keep);
	test_check(test_platform_make_dirs("work/vendor/specdest") ==
				   TEST_STATUS_OK,
			   "create marker spec length destination", "");
	test_check(fun_package_marker_write(fs, vendor, vendor_length, "specdest",
										keep,
										keep_length) == FUN_PACKAGE_MARKER_OK,
			   "write marker before spec length checks", "");
	char huge[FUN_PACKAGE_MARKER_MAX_BYTES + 1];
	for (size_t i = 0; i < sizeof(huge); i++)
		huge[i] = 'z';
	FunPackageInstallState state = FUN_PACKAGE_INSTALL_STATE_MISSING;
	test_check(fun_package_marker_write(fs, vendor, vendor_length, "specdest",
										keep, 0) ==
				   FUN_PACKAGE_MARKER_ERR_INVALID_SPEC,
			   "marker write zero length invalid spec", "");
	test_check(fun_package_marker_write(fs, vendor, vendor_length, "specdest",
										huge, sizeof(huge)) ==
				   FUN_PACKAGE_MARKER_ERR_INVALID_SPEC,
			   "marker write oversized spec invalid spec", "");
	test_check(fun_package_marker_check(fs, vendor, vendor_length, "specdest",
										keep, 0, &state) ==
				   FUN_PACKAGE_MARKER_ERR_INVALID_SPEC,
			   "marker check zero length invalid spec", "");
	test_check(fun_package_marker_check(fs, vendor, vendor_length, "specdest",
										huge, sizeof(huge), &state) ==
				   FUN_PACKAGE_MARKER_ERR_INVALID_SPEC,
			   "marker check oversized spec invalid spec", "");
	test_expect_file_text("work/vendor/specdest/.fun-installed", keep,
						  "invalid spec leaves marker untouched");
	test_check(test_contains(fun_package_marker_error_message(
								 FUN_PACKAGE_MARKER_ERR_INVALID_SPEC),
							 "specification"),
			   "invalid spec message names specification", "");
	test_check(!test_streq(fun_package_marker_error_message(
							   FUN_PACKAGE_MARKER_ERR_INVALID_SPEC),
						   fun_package_marker_error_message(
							   FUN_PACKAGE_MARKER_ERR_INVALID_PATH)),
			   "invalid spec message distinct from invalid path", "");
}

static void test_marker_symlink_and_long_name(void)
{
	const FunPackageOps *fs = fun_package_default_ops();
	const char *vendor = "work/vendor";
	size_t vendor_length = (size_t)fun_string_length(vendor);
	const char *spec = "file://../shared";
	size_t spec_length = (size_t)fun_string_length(spec);
	FunPackageInstallState state = FUN_PACKAGE_INSTALL_STATE_MISSING;

	/* Marker file itself is a link/reparse point inside a real vendor dir. */
	test_check(test_platform_make_dirs("work/marker-link-target") ==
				   TEST_STATUS_OK,
			   "create marker file link target", "");
	test_write_text("work/marker-link-target/marker-content", "target-bytes");
	test_check(test_platform_make_dirs("work/vendor/mlink") == TEST_STATUS_OK,
			   "create marker file link destination", "");
	TestCreateResult link = test_platform_create_dir_link(
		"work/vendor/mlink/.fun-installed", "work/marker-link-target");
	if (link.status == TEST_STATUS_OK) {
		test_check(fun_package_marker_check(fs, vendor, vendor_length, "mlink",
											spec, spec_length,
											&state) == FUN_PACKAGE_MARKER_OK &&
					   state == FUN_PACKAGE_INSTALL_STATE_MISMATCH,
				   "linked marker file reports mismatch", "state mismatch");
		test_check(fun_package_marker_write(fs, vendor, vendor_length, "mlink",
											"overwrite",
											9) != FUN_PACKAGE_MARKER_OK,
				   "linked marker file write refused", "write succeeded");
		test_expect_file_text("work/marker-link-target/marker-content",
							  "target-bytes", "linked marker target untouched");
		TestPathKind kind = TEST_PATH_MISSING;
		(void)test_platform_path_kind("work/vendor/mlink/.fun-installed",
									  &kind);
		test_check(kind == TEST_PATH_SYMLINK_OR_REPARSE,
				   "linked marker file remains link", "link removed");
		(void)test_platform_remove_tree("work/vendor/mlink/.fun-installed");
	} else if (link.status == TEST_STATUS_SKIP) {
		test_check(1, "marker file link sub-case skipped", "");
	} else {
		test_check(0, "create marker file link fixture", "helper failed");
	}

	/* Marker file symlink to a regular file with matching canonical bytes. */
	test_check(test_platform_make_dirs("work/marker-file-link") ==
				   TEST_STATUS_OK,
			   "create marker file link target dir", "");
	test_write_text("work/marker-file-link/target-spec", spec);
	test_check(test_platform_make_dirs("work/vendor/mflink") == TEST_STATUS_OK,
			   "create file-linked marker destination", "");
	TestCreateResult file_link =
		test_platform_create_file_link("work/vendor/mflink/.fun-installed",
									   "../../marker-file-link/target-spec");
	if (file_link.status == TEST_STATUS_OK) {
		test_expect_file_bytes("work/vendor/mflink/.fun-installed", spec,
							   spec_length,
							   "file-linked marker link resolves to target");
		test_check(fun_package_marker_check(fs, vendor, vendor_length, "mflink",
											spec, spec_length,
											&state) == FUN_PACKAGE_MARKER_OK &&
					   state == FUN_PACKAGE_INSTALL_STATE_MISMATCH,
				   "file-linked marker reports mismatch not installed",
				   "state mismatch");
		test_check(fun_package_marker_write(fs, vendor, vendor_length, "mflink",
											"overwrite",
											9) != FUN_PACKAGE_MARKER_OK,
				   "file-linked marker write refused", "write succeeded");
		test_expect_file_text("work/marker-file-link/target-spec", spec,
							  "file-linked marker target bytes unchanged");
		TestPathKind kind = TEST_PATH_MISSING;
		(void)test_platform_path_kind("work/vendor/mflink/.fun-installed",
									  &kind);
		test_check(kind == TEST_PATH_SYMLINK_OR_REPARSE,
				   "file-linked marker remains link", "link removed");
		(void)test_platform_remove_tree("work/vendor/mflink/.fun-installed");
	} else if (file_link.status == TEST_STATUS_SKIP) {
		test_check(1, "marker file file-link sub-case skipped", "");
	} else {
		test_check(0, "create marker file file-link fixture", "helper failed");
	}

	/* 255-byte dependency name write/read through real default ops. */
	char long_name[FUN_MANIFEST_NAME_MAX_BYTES + 1];
	for (size_t i = 0; i < FUN_MANIFEST_NAME_MAX_BYTES; i++)
		long_name[i] = 'L';
	long_name[FUN_MANIFEST_NAME_MAX_BYTES] = '\0';
	char destination[1024];
	test_join_path(destination, sizeof(destination), vendor, long_name);
	size_t destination_length = (size_t)fun_string_length(destination);
	FunPackageCopyError created =
		fs->create_directory(destination, destination_length);
	test_check(created == FUN_PACKAGE_COPY_OK ||
				   created == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
			   "create 255-byte name marker destination", "");
	test_check(fun_package_marker_write(fs, vendor, vendor_length, long_name,
										spec,
										spec_length) == FUN_PACKAGE_MARKER_OK,
			   "write marker for 255-byte name", "");
	test_check(fun_package_marker_check(fs, vendor, vendor_length, long_name,
										spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_INSTALLED,
			   "check marker for 255-byte name installed", "state mismatch");
	char marker_path[1200];
	test_join_path(marker_path, sizeof(marker_path), destination,
				   FUN_PACKAGE_MARKER_FILENAME);
	char read_buffer[FUN_PACKAGE_MARKER_MAX_BYTES];
	size_t read_length = 0;
	FunPackageMarkerReadStatus read_status = FUN_PACKAGE_MARKER_READ_UNREADABLE;
	test_check(fs->read_marker_file(
				   marker_path, (size_t)fun_string_length(marker_path),
				   read_buffer, sizeof(read_buffer), &read_length,
				   &read_status) == FUN_PACKAGE_COPY_OK &&
				   read_status == FUN_PACKAGE_MARKER_READ_OK &&
				   read_length == spec_length &&
				   test_bytes_eq(read_buffer, spec, spec_length),
			   "255-byte name marker file bytes exact", "marker bytes differ");
	test_check(fs->remove_tree(destination, destination_length) ==
				   FUN_PACKAGE_COPY_OK,
			   "cleanup 255-byte name marker destination", "");
}

static void test_marker_ops_seam(void)
{
	const FunPackageOps *fs = fun_package_default_ops();
	const char *vendor = "work/vendor";
	size_t vendor_length = (size_t)fun_string_length(vendor);
	const char *spec = "file://../shared";
	size_t spec_length = (size_t)fun_string_length(spec);
	test_check(test_platform_make_dirs("work/vendor/seam") == TEST_STATUS_OK,
			   "create marker seam destination", "");
	FunPackageOps seam_ops = *fs;
	seam_ops.write_marker_file = test_seam_write_marker_file;
	seam_ops.read_marker_file = test_seam_read_marker_file;

	struct {
		FunPackageCopyError injected;
		FunPackageMarkerError expected;
	} write_cases[] = {
		{ FUN_PACKAGE_COPY_ERR_IO, FUN_PACKAGE_MARKER_ERR_IO },
		{ FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY,
		  FUN_PACKAGE_MARKER_ERR_OUT_OF_MEMORY },
		{ FUN_PACKAGE_COPY_ERR_INVALID_PATH,
		  FUN_PACKAGE_MARKER_ERR_INVALID_PATH },
		{ FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
		  FUN_PACKAGE_MARKER_ERR_PATH_TOO_LONG },
		{ FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID, FUN_PACKAGE_MARKER_ERR_IO },
		{ FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS, FUN_PACKAGE_MARKER_ERR_IO },
		{ FUN_PACKAGE_COPY_OK, FUN_PACKAGE_MARKER_OK },
	};
	for (size_t i = 0; i < sizeof(write_cases) / sizeof(write_cases[0]); i++) {
		g_seam_write_result = write_cases[i].injected;
		g_seam_write_calls = 0;
		test_check(fun_package_marker_write(&seam_ops, vendor, vendor_length,
											"seam", spec, spec_length) ==
					   write_cases[i].expected,
				   "marker write seam error mapping", "mapping mismatch");
		test_check(g_seam_write_calls == 1, "marker write seam called once",
				   "seam call count");
	}

	FunPackageInstallState state = FUN_PACKAGE_INSTALL_STATE_MISSING;
	g_seam_read_result = FUN_PACKAGE_COPY_ERR_IO;
	test_check(fun_package_marker_check(&seam_ops, vendor, vendor_length,
										"seam", spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_ERR_IO,
			   "marker read seam IO error", "error mismatch");
	g_seam_read_result = FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
	test_check(fun_package_marker_check(&seam_ops, vendor, vendor_length,
										"seam", spec, spec_length, &state) ==
				   FUN_PACKAGE_MARKER_ERR_OUT_OF_MEMORY,
			   "marker read seam OOM error", "error mismatch");
	FunPackageMarkerReadStatus mismatch_statuses[] = {
		FUN_PACKAGE_MARKER_READ_UNREADABLE,
		FUN_PACKAGE_MARKER_READ_TOO_LARGE,
		FUN_PACKAGE_MARKER_READ_MISSING,
	};
	g_seam_read_result = FUN_PACKAGE_COPY_OK;
	for (size_t i = 0;
		 i < sizeof(mismatch_statuses) / sizeof(mismatch_statuses[0]); i++) {
		g_seam_read_status = mismatch_statuses[i];
		state = FUN_PACKAGE_INSTALL_STATE_INSTALLED;
		test_check(fun_package_marker_check(&seam_ops, vendor, vendor_length,
											"seam", spec, spec_length,
											&state) == FUN_PACKAGE_MARKER_OK &&
					   state == FUN_PACKAGE_INSTALL_STATE_MISMATCH,
				   "marker read seam status mismatch", "state mismatch");
	}
	g_seam_read_status = FUN_PACKAGE_MARKER_READ_OK;
	g_seam_marker_length = spec_length;
	(void)fun_memory_copy((void *)spec, g_seam_marker_bytes, spec_length);
	test_check(fun_package_marker_check(&seam_ops, vendor, vendor_length,
										"seam", spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_INSTALLED,
			   "marker read seam matching bytes installed", "state mismatch");
	g_seam_marker_bytes[0] = 'x';
	test_check(fun_package_marker_check(&seam_ops, vendor, vendor_length,
										"seam", spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_MISMATCH,
			   "marker read seam byte mismatch", "state mismatch");
	g_seam_marker_length = spec_length - 1;
	test_check(fun_package_marker_check(&seam_ops, vendor, vendor_length,
										"seam", spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_MISMATCH,
			   "marker read seam length mismatch", "state mismatch");
}

static void test_marker(void)
{
	test_group_begin();
	test_restore_base_cwd();
	env_end();
	fun_config_test_reset_ini_seams();
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare marker work dir", "prepare failed");
	const FunPackageOps *fs = fun_package_default_ops();
	const char *vendor = "work/vendor";
	size_t vendor_length = (size_t)fun_string_length(vendor);

	test_check(test_platform_make_dirs("work/vendor/shared") == TEST_STATUS_OK,
			   "create marker destination", "mkdir failed");
	const char *spec = "file://../shared";
	size_t spec_length = (size_t)fun_string_length(spec);
	test_check(fun_package_marker_write(fs, vendor, vendor_length, "shared",
										spec,
										spec_length) == FUN_PACKAGE_MARKER_OK,
			   "marker write succeeds", "marker write failed");
	test_expect_file_bytes("work/vendor/shared/.fun-installed", spec,
						   spec_length,
						   "marker exact canonical bytes without NUL");
	FunPackageInstallState state = FUN_PACKAGE_INSTALL_STATE_MISSING;
	test_check(fun_package_marker_check(fs, vendor, vendor_length, "shared",
										spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_OK,
			   "marker check returns OK", "marker check error");
	test_check(state == FUN_PACKAGE_INSTALL_STATE_INSTALLED,
			   "matching marker reports installed", "state mismatch");

	/* Truncation of longer existing content. */
	const char *longer = "file://../shared-with-a-longer-canonical-value";
	test_write_text("work/vendor/shared/.fun-installed", longer);
	const char *shorter = "file://x";
	size_t shorter_length = (size_t)fun_string_length(shorter);
	test_check(fun_package_marker_write(fs, vendor, vendor_length, "shared",
										shorter, shorter_length) ==
				   FUN_PACKAGE_MARKER_OK,
			   "marker rewrite truncates", "rewrite failed");
	test_expect_file_bytes("work/vendor/shared/.fun-installed", shorter,
						   shorter_length, "marker shorter exact bytes");

	/* Missing directory -> NOT_INSTALLED, nothing created. */
	test_check(fun_package_marker_write(fs, vendor, vendor_length, "ghost",
										spec, spec_length) ==
				   FUN_PACKAGE_MARKER_ERR_NOT_INSTALLED,
			   "marker missing dir not installed", "wrong result");
	test_expect_absent("work/vendor/ghost/.fun-installed",
					   "missing dir creates no marker");
	test_check(fun_package_marker_check(fs, vendor, vendor_length, "ghost",
										spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_MISSING,
			   "marker check missing dir reports missing", "state mismatch");

	/* Non-directory destination (regular file). */
	test_write_text("work/vendor/plain", "keep");
	test_check(fun_package_marker_write(fs, vendor, vendor_length, "plain",
										spec, spec_length) ==
				   FUN_PACKAGE_MARKER_ERR_NOT_INSTALLED,
			   "marker regular file destination rejected", "wrong result");
	test_expect_file_text("work/vendor/plain", "keep",
						  "regular file destination untouched");
	test_check(fun_package_marker_check(fs, vendor, vendor_length, "plain",
										spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_MISSING,
			   "check regular file destination reports missing", "state");

	/* Non-directory real directory destination: marker is a directory. */
	(void)test_platform_remove_tree("work/vendor/shared/.fun-installed");
	test_check(test_platform_make_dirs("work/vendor/shared/.fun-installed") ==
				   TEST_STATUS_OK,
			   "create marker directory fixture", "mkdir failed");
	test_check(fun_package_marker_check(fs, vendor, vendor_length, "shared",
										shorter, shorter_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_MISMATCH,
			   "marker directory is mismatch", "state mismatch");
	(void)test_platform_remove_tree("work/vendor/shared/.fun-installed");

	/* Missing marker -> mismatch; different bytes -> mismatch. */
	test_check(fun_package_marker_check(fs, vendor, vendor_length, "shared",
										spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_MISMATCH,
			   "marker content difference mismatch", "state mismatch");
	(void)test_platform_remove_tree("work/vendor/shared/.fun-installed");
	test_check(fun_package_marker_check(fs, vendor, vendor_length, "shared",
										spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_MISMATCH,
			   "missing marker is mismatch", "state mismatch");

	/* Oversized marker > 2048 -> mismatch. */
	char oversized[2101];
	for (size_t i = 0; i < 2100; i++)
		oversized[i] = 'a';
	oversized[2100] = '\0';
	test_write_text("work/vendor/shared/.fun-installed", oversized);
	test_check(fun_package_marker_check(fs, vendor, vendor_length, "shared",
										spec, spec_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_MISMATCH,
			   "oversized marker mismatch", "state mismatch");

	/* Link destination is not followed. */
	test_check(test_platform_make_dirs("work/link-target") == TEST_STATUS_OK,
			   "create link target", "mkdir failed");
	test_write_text("work/link-target/.fun-installed", "target-bytes");
	TestCreateResult link =
		test_platform_create_dir_link("work/vendor/linked", "work/link-target");
	if (link.status == TEST_STATUS_OK) {
		test_check(fun_package_marker_write(fs, vendor, vendor_length, "linked",
											spec, spec_length) ==
					   FUN_PACKAGE_MARKER_ERR_NOT_INSTALLED,
				   "marker linked destination rejected", "wrong result");
		test_expect_file_text("work/link-target/.fun-installed", "target-bytes",
							  "linked destination target untouched");
		test_check(fun_package_marker_check(fs, vendor, vendor_length, "linked",
											spec, spec_length,
											&state) == FUN_PACKAGE_MARKER_OK &&
					   state == FUN_PACKAGE_INSTALL_STATE_MISSING,
				   "marker linked destination reports missing",
				   "state mismatch");
		(void)test_platform_remove_tree("work/vendor/linked");
	} else if (link.status == TEST_STATUS_SKIP) {
		test_check(1, "link destination sub-case skipped", "");
	} else {
		test_check(0, "create link fixture", "helper failed");
	}

	/* Uppercase digest manifest canonical comparison. */
	char upper_value[256];
	test_copy_text(upper_value, sizeof(upper_value),
				   "github://owner/repo@v1#sha256=");
	test_append_text(upper_value, sizeof(upper_value), DIGEST_UPPER);
	FunDepSpec parsed;
	test_check(fun_dep_spec_parse(upper_value, &parsed) == FUN_DEP_SPEC_OK,
			   "parse uppercase digest spec", "parse failed");
	char canonical[FUN_MANIFEST_VALUE_MAX + 1];
	size_t canonical_length = 0;
	test_check(fun_dep_spec_render(&parsed, canonical, sizeof(canonical),
								   &canonical_length) == FUN_DEP_SPEC_OK,
			   "render canonical uppercase spec", "render failed");
	test_check(test_platform_make_dirs("work/vendor/up") == TEST_STATUS_OK,
			   "create uppercase digest destination", "mkdir failed");
	test_check(fun_package_marker_write(fs, vendor, vendor_length, "up",
										canonical, canonical_length) ==
				   FUN_PACKAGE_MARKER_OK,
			   "write canonical marker", "write failed");
	test_check(fun_package_marker_check(fs, vendor, vendor_length, "up",
										canonical, canonical_length,
										&state) == FUN_PACKAGE_MARKER_OK &&
				   state == FUN_PACKAGE_INSTALL_STATE_INSTALLED,
			   "uppercase digest canonical comparison installed",
			   "state mismatch");
	test_expect_file_bytes("work/vendor/up/.fun-installed", canonical,
						   canonical_length,
						   "uppercase digest marker holds lowercase canonical");

	test_marker_spec_length();
	test_marker_symlink_and_long_name();
	test_marker_ops_seam();

	/* Error messages stable and distinct. */
	const char *messages[9];
	for (int i = 0; i < 9; i++)
		messages[i] =
			fun_package_marker_error_message((FunPackageMarkerError)i);
	int messages_ok = 1;
	for (int i = 0; i < 9; i++) {
		if (messages[i] == NULL || messages[i][0] == '\0')
			messages_ok = 0;
		for (int j = i + 1; j < 9; j++)
			if (test_streq(messages[i], messages[j]))
				messages_ok = 0;
	}
	test_check(messages_ok, "marker error messages distinct", "");
	test_check(fun_package_marker_write(NULL, vendor, vendor_length, "shared",
										spec, spec_length) ==
				   FUN_PACKAGE_MARKER_ERR_NULL_ARGUMENT,
			   "marker NULL fs ops rejected", "");
	test_check(fun_package_marker_write(fs, vendor, vendor_length, "shared",
										NULL, spec_length) ==
				   FUN_PACKAGE_MARKER_ERR_NULL_ARGUMENT,
			   "marker NULL spec rejected", "");
	(void)test_platform_cleanup_work();
	test_group_end("Dependency install marker");
}

/* ---------------------------------------------------------------------
 * add tests
 * --------------------------------------------------------------------- */

static void test_add_file_real_fixture(void)
{
	env_begin();
	test_check(test_platform_make_dirs("work/shared") == TEST_STATUS_OK,
			   "create file fixture source", "mkdir failed");
	test_write_text("work/shared/lib.c", "int lib;\n");
	test_write_text("work/fun.ini", "name = Demo\n");
	env_init_config("work", 0, NULL);
	/* Use production install adapter with capture sinks. */
	g.ops_storage.install = fun_dependency_default_ops()->install;
	const char *argv[] = { "add", "file://work/shared" };
	int result = fun_dependency_add(&g.config, 2, argv, g.ops);
	test_check(result == 0, "add file success exit 0", "non-zero exit");
	test_expect_capture(&g.out, 0, "Added shared = file://work/shared",
						"add file stdout line");
	test_expect_capture_count(&g.out, 1, "add file stdout count");
	test_expect_capture_count(&g.err, 0, "add file stderr empty");
	test_expect_file_text("work/fun.ini",
						  "name = Demo\nshared = file://work/shared\n",
						  "add file appends manifest line");
	test_expect_file_text("work/vendor/shared/lib.c", "int lib;\n",
						  "add file copies tree");
	test_expect_file_text("work/vendor/shared/.fun-installed",
						  "file://work/shared", "add file marker exact");
	env_end();
}

static void test_add_pinned_kinds(void)
{
	/* GitHub latest resolves tag + digest. */
	env_start_manifest("name = Demo\n");
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v1.2.3");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	const char *github_argv[] = { "add", "github://owner/repo@latest" };
	int result = fun_dependency_add(&g.config, 2, github_argv, g.ops);
	test_check(result == 0, "add github success", "non-zero exit");
	char pinned[512];
	test_copy_text(pinned, sizeof(pinned),
				   "github://owner/repo@v1.2.3#sha256=");
	test_append_text(pinned, sizeof(pinned), DIGEST_NEW);
	char expected_pinned[512];
	test_copy_text(expected_pinned, sizeof(expected_pinned), "repo = ");
	test_append_text(expected_pinned, sizeof(expected_pinned), pinned);
	char expected_line[600];
	test_copy_text(expected_line, sizeof(expected_line), "Added ");
	test_append_text(expected_line, sizeof(expected_line), expected_pinned);
	test_expect_capture(&g.out, 0, expected_line, "add github stdout pinned");
	test_expect_file_text("work/vendor/repo/.fun-installed", pinned,
						  "add github marker pinned");
	char manifest_expected[1024];
	test_copy_text(manifest_expected, sizeof(manifest_expected),
				   "name = Demo\n");
	test_append_text(manifest_expected, sizeof(manifest_expected),
					 expected_pinned);
	test_append_text(manifest_expected, sizeof(manifest_expected), "\n");
	test_expect_file_text("work/fun.ini", manifest_expected,
						  "add github manifest line");
	test_expect_capture_count(&g.err, 0, "add github stderr empty");
	env_end();

	/* GitHub explicit tag add pins tag and digest. */
	char expected_manifest[1024];
	env_start_manifest("name = Demo\n");
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.9.0");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	const char *tag_argv[] = { "add", "github://owner/repo@v0.9.0" };
	result = fun_dependency_add(&g.config, 2, tag_argv, g.ops);
	test_check(result == 0, "add github explicit tag success", "");
	test_copy_text(pinned, sizeof(pinned),
				   "github://owner/repo@v0.9.0#sha256=");
	test_append_text(pinned, sizeof(pinned), DIGEST_NEW);
	test_copy_text(expected_line, sizeof(expected_line), "Added repo = ");
	test_append_text(expected_line, sizeof(expected_line), pinned);
	test_expect_capture(&g.out, 0, expected_line,
						"add github explicit tag stdout");
	test_expect_file_text("work/vendor/repo/.fun-installed", pinned,
						  "add github explicit tag marker");
	test_copy_text(expected_manifest, sizeof(expected_manifest),
				   "name = Demo\nrepo = ");
	test_append_text(expected_manifest, sizeof(expected_manifest), pinned);
	test_append_text(expected_manifest, sizeof(expected_manifest), "\n");
	test_expect_file_text("work/fun.ini", expected_manifest,
						  "add github explicit tag manifest");
	env_end();

	/* GitHub commit case accepts uppercase ref and emits lowercase. */
	env_start_manifest("name = Demo\n");
	test_copy_text(g.def.tag, sizeof(g.def.tag), "");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_ALT);
	char upper_spec[256];
	test_copy_text(upper_spec, sizeof(upper_spec), "github://owner/repo@");
	test_append_text(upper_spec, sizeof(upper_spec), COMMIT_UPPER);
	const char *commit_argv[] = { "add", upper_spec };
	result = fun_dependency_add(&g.config, 2, commit_argv, g.ops);
	test_check(result == 0, "add github uppercase commit success",
			   "non-zero exit");
	test_copy_text(pinned, sizeof(pinned), "github://owner/repo@");
	test_append_text(pinned, sizeof(pinned), COMMIT_UPPER_LOWER);
	test_append_text(pinned, sizeof(pinned), "#sha256=");
	test_append_text(pinned, sizeof(pinned), DIGEST_ALT);
	test_copy_text(expected_line, sizeof(expected_line), "Added repo = ");
	test_append_text(expected_line, sizeof(expected_line), pinned);
	test_expect_capture(&g.out, 0, expected_line,
						"add github uppercase commit stdout");
	test_expect_file_text("work/vendor/repo/.fun-installed", pinned,
						  "uppercase commit marker lowercase");
	test_copy_text(expected_manifest, sizeof(expected_manifest),
				   "name = Demo\nrepo = ");
	test_append_text(expected_manifest, sizeof(expected_manifest), pinned);
	test_append_text(expected_manifest, sizeof(expected_manifest), "\n");
	test_expect_file_text("work/fun.ini", expected_manifest,
						  "uppercase commit manifest lowercase");
	env_end();

	/* Git spec with supplied digest pins commit and removes digest. */
	env_start_manifest("name = Demo\n");
	test_copy_text(g.def.commit, sizeof(g.def.commit), COMMIT_NEW);
	char git_spec[512];
	test_copy_text(git_spec, sizeof(git_spec),
				   "https://github.com/user/lib.git@main#sha256=");
	test_append_text(git_spec, sizeof(git_spec), DIGEST_OLD);
	const char *git_argv[] = { "add", git_spec };
	result = fun_dependency_add(&g.config, 2, git_argv, g.ops);
	test_check(result == 0, "add git success", "non-zero exit");
	test_copy_text(pinned, sizeof(pinned), "https://github.com/user/lib.git@");
	test_append_text(pinned, sizeof(pinned), COMMIT_NEW);
	test_copy_text(expected_line, sizeof(expected_line), "Added lib = ");
	test_append_text(expected_line, sizeof(expected_line), pinned);
	test_expect_capture(&g.out, 0, expected_line, "add git stdout pinned");
	test_expect_file_text("work/vendor/lib/.fun-installed", pinned,
						  "git marker pinned commit without digest");
	test_copy_text(expected_manifest, sizeof(expected_manifest),
				   "name = Demo\nlib = ");
	test_append_text(expected_manifest, sizeof(expected_manifest), pinned);
	test_append_text(expected_manifest, sizeof(expected_manifest), "\n");
	test_expect_file_text("work/fun.ini", expected_manifest,
						  "git manifest line pinned without digest");
	env_end();

	/* File specification with valid digest stays canonical and unpinned. */
	env_start_manifest("name = Demo\n");
	char file_digest_spec[256];
	test_copy_text(file_digest_spec, sizeof(file_digest_spec),
				   "file://work/shared#sha256=");
	test_append_text(file_digest_spec, sizeof(file_digest_spec), DIGEST_NEW);
	const char *file_digest_argv[] = { "add", file_digest_spec };
	result = fun_dependency_add(&g.config, 2, file_digest_argv, g.ops);
	test_check(result == 0, "add file with digest success", "");
	test_copy_text(pinned, sizeof(pinned), file_digest_spec);
	test_copy_text(expected_line, sizeof(expected_line), "Added shared = ");
	test_append_text(expected_line, sizeof(expected_line), pinned);
	test_expect_capture(&g.out, 0, expected_line,
						"add file with digest stdout");
	test_expect_file_text("work/vendor/shared/.fun-installed", pinned,
						  "add file with digest marker");
	test_copy_text(expected_manifest, sizeof(expected_manifest),
				   "name = Demo\nshared = ");
	test_append_text(expected_manifest, sizeof(expected_manifest), pinned);
	test_append_text(expected_manifest, sizeof(expected_manifest), "\n");
	test_expect_file_text("work/fun.ini", expected_manifest,
						  "add file with digest manifest");
	env_end();
}

static void test_add_preflight_rejections(void)
{
	/* Duplicate derived name. */
	env_start_manifest("name = Demo\nrepo = github://owner/repo@v1\n");
	const char *argv[] = { "add", "github://owner/repo@latest" };
	int result = fun_dependency_add(&g.config, 2, argv, g.ops);
	test_check(result == 1, "add duplicate exit 1", "");
	test_check(g.call_count == 0, "add duplicate zero installers", "");
	test_expect_capture(&g.err, 0,
						"fun.ini: Dependency already exists in the manifest: "
						"key 'repo'",
						"add duplicate diagnostic");
	test_expect_file_text("work/fun.ini",
						  "name = Demo\nrepo = github://owner/repo@v1\n",
						  "add duplicate manifest unchanged");
	test_expect_absent("work/vendor/repo/payload.txt",
					   "add duplicate vendor unchanged");
	env_end();

	/* Setting conflict on derived name. */
	env_start_manifest("name = Demo\n");
	const char *setting_argv[] = { "add", "file://work/name" };
	result = fun_dependency_add(&g.config, 2, setting_argv, g.ops);
	test_check(result == 1, "add setting conflict exit 1", "");
	test_check(g.call_count == 0, "add setting zero installers", "");
	test_expect_capture(
		&g.err, 0,
		"fun.ini: Dependency name conflicts with a known project setting: "
		"key 'name'",
		"add setting diagnostic");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "add setting manifest unchanged");
	env_end();

	/* Invalid derived name. */
	env_start_manifest("name = Demo\n");
	const char *invalid_name_argv[] = { "add", "file://work/.fun-stage" };
	result = fun_dependency_add(&g.config, 2, invalid_name_argv, g.ops);
	test_check(result == 1, "add invalid derived name exit 1", "");
	test_check(g.call_count == 0, "add invalid name zero installers", "");
	test_expect_capture(
		&g.err, 0,
		"fun.ini: Manifest dependency name is invalid: key '.fun-stage'",
		"add invalid name diagnostic");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "add invalid name manifest unchanged");
	env_end();

	/* Invalid and underivable specifications. */
	env_start_manifest("name = Demo\n");
	const char *invalid_spec_argv[] = { "add", "not-a-spec" };
	result = fun_dependency_add(&g.config, 2, invalid_spec_argv, g.ops);
	test_check(result == 1, "add invalid spec exit 1", "");
	test_check(g.call_count == 0, "add invalid spec zero installers", "");
	test_expect_capture(
		&g.err, 0,
		"Error: invalid dependency specification: Dependency specification "
		"is missing a URL scheme",
		"add invalid spec diagnostic");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "add invalid spec manifest unchanged");
	env_end();
	env_start_manifest("name = Demo\n");
	const char *underivable_argv[] = { "add", "file://work/.." };
	result = fun_dependency_add(&g.config, 2, underivable_argv, g.ops);
	test_check(result == 1, "add underivable name exit 1", "");
	test_check(g.call_count == 0, "add underivable zero installers", "");
	test_expect_capture(
		&g.err, 0,
		"Error: cannot derive a dependency name from this specification",
		"add underivable diagnostic");
	env_end();

	/* Derivable name longer than the package name limit. */
	env_start_manifest("name = Demo\n");
	char overflow_spec[512];
	test_copy_text(overflow_spec, sizeof(overflow_spec), "file://work/");
	for (size_t i = 0; i < FUN_PACKAGE_NAME_MAX_BYTES + 1; i++)
		overflow_spec[12 + i] = 'n';
	overflow_spec[12 + FUN_PACKAGE_NAME_MAX_BYTES + 1] = '\0';
	const char *overflow_argv[] = { "add", overflow_spec };
	result = fun_dependency_add(&g.config, 2, overflow_argv, g.ops);
	test_check(result == 1, "add default name overflow exit 1", "");
	test_expect_capture(&g.err, 0, "Error: dependency name is too long",
						"add default name overflow diagnostic");
	test_check(g.call_count == 0, "add default name overflow no installers",
			   "");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "add default name overflow manifest unchanged");
	env_end();

	/* Missing manifest target. */
	env_start_empty_manifest();
	const char *valid_argv[] = { "add", "file://work/shared" };
	result = fun_dependency_add(&g.config, 2, valid_argv, g.ops);
	test_check(result == 1, "add missing manifest exit 1", "");
	test_check(g.call_count == 0, "add missing manifest zero installers", "");
	test_expect_capture(&g.err, 0,
						"fun.ini: Manifest file fun.ini was not found",
						"add missing manifest diagnostic");
	test_expect_absent("work/fun.ini", "add missing does not create manifest");
	env_end();

	/* Linked manifest target (capability-aware). */
	env_begin();
	test_check(test_platform_make_dirs("work/target-dir") == TEST_STATUS_OK,
			   "create linked manifest target dir", "");
	TestCreateResult link =
		test_platform_create_dir_link("work/fun.ini", "work/target-dir");
	if (link.status == TEST_STATUS_OK) {
		env_init_config("work", 0, NULL);
		result = fun_dependency_add(&g.config, 2, valid_argv, g.ops);
		test_check(result == 1, "add linked manifest exit 1", "");
		test_check(g.call_count == 0, "add linked zero installers", "");
		test_expect_capture(&g.err, 0,
							"fun.ini: Manifest file fun.ini was not found",
							"add linked manifest diagnostic");
		test_expect_absent("work/target-dir/fun.ini",
						   "add linked does not write target");
		(void)test_platform_remove_tree("work/fun.ini");
		env_end();
	} else if (link.status == TEST_STATUS_SKIP) {
		test_check(1, "add linked manifest sub-case skipped", "");
		env_end();
	} else {
		test_check(0, "create linked manifest fixture", "helper failed");
		env_end();
	}

	/* Directory manifest target. */
	env_begin();
	test_check(test_platform_make_dir("work/fun.ini") == TEST_STATUS_OK,
			   "create directory manifest target", "");
	env_init_config("work", 0, NULL);
	result = fun_dependency_add(&g.config, 2, valid_argv, g.ops);
	test_check(result == 1, "add directory target exit 1", "");
	test_check(g.call_count == 0, "add directory target zero installers", "");
	test_expect_capture(
		&g.err, 0,
		"fun.ini: Manifest write failed in the configuration library",
		"add directory target diagnostic");
	test_expect_dir("work/fun.ini", "add directory target unchanged");
	env_end();

	/* Validation precedence on missing and directory targets. */
	env_start_empty_manifest();
	const char *bad_name_argv[] = { "add", "file://work/.fun-stage" };
	result = fun_dependency_add(&g.config, 2, bad_name_argv, g.ops);
	test_check(result == 1, "add missing target invalid name exit 1", "");
	test_expect_capture(
		&g.err, 0,
		"fun.ini: Manifest dependency name is invalid: key '.fun-stage'",
		"add missing target invalid name precedence");
	test_check(g.call_count == 0, "precedence missing zero installers", "");
	env_end();

	env_begin();
	test_check(test_platform_make_dir("work/fun.ini") == TEST_STATUS_OK,
			   "create directory target for precedence", "");
	env_init_config("work", 0, NULL);
	result = fun_dependency_add(&g.config, 2, bad_name_argv, g.ops);
	test_check(result == 1, "add directory target invalid name exit 1", "");
	test_expect_capture(
		&g.err, 0,
		"fun.ini: Manifest dependency name is invalid: key '.fun-stage'",
		"add directory target invalid name precedence");
	test_check(g.call_count == 0, "precedence directory zero installers", "");
	test_expect_dir("work/fun.ini", "precedence directory unchanged");
	env_end();
}

static void test_add_failures(void)
{
	/* Install failure leaves manifest byte-identical. */
	env_start_manifest("name = Demo\n");
	FakeRule *rule =
		test_add_rule("repo", 1, FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH);
	(void)rule;
	const char *argv[] = { "add", "github://owner/repo@v1" };
	int result = fun_dependency_add(&g.config, 2, argv, g.ops);
	test_check(result == 1, "add install failure exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: repo: GitHub dependency digest mismatch",
						"add install failure stderr");
	test_expect_capture_count(&g.out, 0, "add install failure stdout empty");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "add install failure manifest unchanged");
	test_expect_absent("work/vendor/repo/.fun-installed",
					   "add install failure no marker");
	env_end();

	/* Marker failure leaves manifest byte-identical. */
	env_start_manifest("name = Demo\n");
	test_check(test_platform_make_dirs("work/vendor/repo/.fun-installed") ==
				   TEST_STATUS_OK,
			   "create marker failure dir", "");
	result = fun_dependency_add(&g.config, 2, argv, g.ops);
	test_check(result == 1, "add marker failure exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: repo: Package marker file operation failed",
						"add marker failure stderr");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "add marker failure manifest unchanged");
	test_expect_exists("work/vendor/repo/payload.txt",
					   "add marker failure verified tree present");
	env_end();

	/* Pre-replacement manifest validation/read failure via scanner seam. */
	env_start_manifest("name = Demo\n");
	rule = test_add_rule("repo", 0, 0);
	rule->arm_scan_fail = 1;
	result = fun_dependency_add(&g.config, 2, argv, g.ops);
	test_check(result == 1, "add pre-replacement failure exit 1", "");
	test_expect_capture(
		&g.err, 0, "fun.ini: Manifest read failed in the configuration library",
		"add pre-replacement diagnostic");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "add pre-replacement manifest byte-identical");
	test_expect_file_text("work/vendor/repo/.fun-installed",
						  "github://owner/repo@v1.0.0#sha256=" DIGEST_NEW,
						  "add pre-replacement marker present");
	env_end();

	/* Post-replacement close failure: complete appended line on disk. */
	for (int mode = 1; mode <= 2; mode++) {
		env_start_manifest("name = Demo\n");
		StringResult opened = fun_config_get_string(&g.config, "name");
		test_check(fun_error_is_ok(opened.error) &&
					   test_streq(opened.value, "Demo"),
				   "open lazy stream for add close failure", "getter failed");
		fun_config_test_set_close_failure(mode, 1, ERROR_RESULT_FILE_IO_FAILED);
		result = fun_dependency_add(&g.config, 2, argv, g.ops);
		test_check(result == 1, "add post-replacement failure exit 1", "");
		test_expect_capture(
			&g.err, 0,
			"fun.ini: Manifest write failed in the configuration library",
			"add post-replacement diagnostic");
		test_expect_capture_count(&g.out, 0,
								  "add post-replacement stdout empty");
		test_expect_file_text(
			"work/fun.ini",
			"name = Demo\nrepo = github://owner/repo@v1.0.0#sha256=" DIGEST_NEW
			"\n",
			"add post-replacement complete appended line");
		test_expect_file_text("work/vendor/repo/.fun-installed",
							  "github://owner/repo@v1.0.0#sha256=" DIGEST_NEW,
							  "add post-replacement marker not rolled back");
		env_end();
	}
}

static void test_long_tags_and_pin_validation(void)
{
	const size_t tag_lengths[] = { 65, 200, 255 };
	for (size_t index = 0; index < sizeof(tag_lengths) / sizeof(tag_lengths[0]);
		 index++) {
		size_t length = tag_lengths[index];
		char tag[FUN_PACKAGE_GITHUB_TAG_MAX_BYTES + 1];
		for (size_t i = 0; i < length; i++)
			tag[i] = 't';
		tag[length] = '\0';
		env_start_manifest("name = Demo\n");
		test_copy_text(g.def.tag, sizeof(g.def.tag), tag);
		test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
		const char *argv[] = { "add", "github://owner/repo@latest" };
		int result = fun_dependency_add(&g.config, 2, argv, g.ops);
		test_check(result == 0, "add long resolved tag exit 0", "");
		char pinned[600];
		test_copy_text(pinned, sizeof(pinned), "github://owner/repo@");
		test_append_text(pinned, sizeof(pinned), tag);
		test_append_text(pinned, sizeof(pinned), "#sha256=");
		test_append_text(pinned, sizeof(pinned), DIGEST_NEW);
		char expected_line[800];
		test_copy_text(expected_line, sizeof(expected_line), "Added repo = ");
		test_append_text(expected_line, sizeof(expected_line), pinned);
		char expected_manifest[1024];
		test_copy_text(expected_manifest, sizeof(expected_manifest),
					   "name = Demo\nrepo = ");
		test_append_text(expected_manifest, sizeof(expected_manifest), pinned);
		test_append_text(expected_manifest, sizeof(expected_manifest), "\n");
		test_expect_capture(&g.out, 0, expected_line,
							"add long resolved tag stdout");
		test_expect_capture_count(&g.err, 0,
								  "add long resolved tag stderr empty");
		test_expect_file_text("work/fun.ini", expected_manifest,
							  "add long resolved tag manifest");
		test_expect_file_text("work/vendor/repo/.fun-installed", pinned,
							  "add long resolved tag marker");
		env_end();
	}

	/* GitHub empty resolved tag with non-commit reference. */
	env_start_manifest("name = Demo\n");
	FakeRule *rule = test_add_rule("repo", 0, 0);
	rule->tag[0] = '\0';
	const char *tag_argv[] = { "add", "github://owner/repo@v1" };
	int result = fun_dependency_add(&g.config, 2, tag_argv, g.ops);
	test_check(result == 1, "add empty resolved tag exit 1", "");
	test_expect_capture(&g.err, 0, "Error: repo: invalid resolved pin",
						"add empty resolved tag diagnostic");
	test_expect_capture_count(&g.out, 0, "add empty tag stdout empty");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "add empty tag manifest unchanged");
	test_expect_absent("work/vendor/repo/.fun-installed",
					   "add empty tag writes no marker");
	test_check(g.call_count == 1, "add empty tag installer called once", "");
	env_end();

	/* GitHub malformed digest pins. */
	const char *bad_digests[] = { "xyz", DIGEST_UPPER };
	for (size_t i = 0; i < sizeof(bad_digests) / sizeof(bad_digests[0]); i++) {
		env_start_manifest("name = Demo\n");
		rule = test_add_rule("repo", 0, 0);
		test_copy_text(rule->tag, sizeof(rule->tag), "v1");
		test_copy_text(rule->digest, sizeof(rule->digest), bad_digests[i]);
		result = fun_dependency_add(&g.config, 2, tag_argv, g.ops);
		test_check(result == 1, "add malformed digest exit 1", "");
		test_expect_capture(&g.err, 0, "Error: repo: invalid resolved pin",
							"add malformed digest diagnostic");
		test_expect_file_text("work/fun.ini", "name = Demo\n",
							  "add malformed digest manifest unchanged");
		test_expect_absent("work/vendor/repo/.fun-installed",
						   "add malformed digest writes no marker");
		env_end();
	}

	/* Git malformed resolved commit. */
	env_start_manifest("name = Demo\n");
	char bad_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1];
	for (size_t i = 0; i < FUN_PACKAGE_GIT_COMMIT_MAX_BYTES; i++)
		bad_commit[i] = 'Z';
	bad_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES] = '\0';
	test_copy_text(g.def.commit, sizeof(g.def.commit), bad_commit);
	const char *git_argv[] = { "add", "https://github.com/user/lib.git@main" };
	result = fun_dependency_add(&g.config, 2, git_argv, g.ops);
	test_check(result == 1, "add malformed git commit exit 1", "");
	test_expect_capture(&g.err, 0, "Error: lib: invalid resolved pin",
						"add malformed git commit diagnostic");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "add malformed git commit manifest unchanged");
	test_expect_absent("work/vendor/lib/.fun-installed",
					   "add malformed git commit writes no marker");
	env_end();

	/* Git pinned specification over the manifest value limit. */
	char long_spec[2100];
	test_copy_text(long_spec, sizeof(long_spec), "https://host/");
	for (size_t i = 0; i < 2000; i++)
		long_spec[13 + i] = 'a';
	long_spec[13 + 2000] = '/';
	long_spec[13 + 2001] = 'l';
	long_spec[13 + 2002] = 'i';
	long_spec[13 + 2003] = 'b';
	long_spec[13 + 2004] = '\0';
	env_start_manifest("name = Demo\n");
	const char *overlong_argv[] = { "add", long_spec };
	result = fun_dependency_add(&g.config, 2, overlong_argv, g.ops);
	test_check(result == 1, "add overlong pinned spec exit 1", "");
	test_expect_capture(
		&g.err, 0,
		"Error: lib: pinned specification exceeds the manifest value limit",
		"add overlong pinned spec diagnostic");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "add overlong pinned spec manifest unchanged");
	test_expect_absent("work/vendor/lib/.fun-installed",
					   "add overlong pinned spec writes no marker");
	test_check(g.call_count == 1, "add overlong pinned installer called once",
			   "");
	env_end();
}

static void test_named_update_pin_failures(void)
{
	const char *gh_manifest =
		"name = Demo\n"
		"mylib = github://owner/repo@v1.0.0#sha256=" DIGEST_OLD "\n";
	const char *named_argv[] = { "update", "mylib", "v1.2.3" };

	/* Empty resolved tag with tag reference. */
	env_start_manifest(gh_manifest);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	int result = fun_dependency_update(&g.config, 3, named_argv, g.ops);
	test_check(result == 1, "named update empty tag exit 1", "");
	test_expect_capture(&g.err, 0, "Error: mylib: invalid resolved pin",
						"named update empty tag diagnostic");
	test_expect_capture_count(&g.out, 0, "named update empty tag stdout empty");
	test_expect_file_text("work/fun.ini", gh_manifest,
						  "named update empty tag manifest unchanged");
	test_expect_absent("work/vendor/mylib/.fun-installed",
					   "named update empty tag writes no marker");
	env_end();

	/* Malformed digest pin. */
	env_start_manifest(gh_manifest);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v1.2.3");
	test_copy_text(g.def.digest, sizeof(g.def.digest), "bad");
	result = fun_dependency_update(&g.config, 3, named_argv, g.ops);
	test_check(result == 1, "named update malformed digest exit 1", "");
	test_expect_capture(&g.err, 0, "Error: mylib: invalid resolved pin",
						"named update malformed digest diagnostic");
	test_expect_file_text("work/fun.ini", gh_manifest,
						  "named update malformed digest manifest unchanged");
	test_expect_absent("work/vendor/mylib/.fun-installed",
					   "named update malformed digest writes no marker");
	env_end();

	/* Malformed git commit pin. */
	const char *git_manifest = "name = Demo\n"
							   "lib = https://host/org/lib.git@old\n";
	char bad_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES + 1];
	for (size_t i = 0; i < FUN_PACKAGE_GIT_COMMIT_MAX_BYTES; i++)
		bad_commit[i] = 'G';
	bad_commit[FUN_PACKAGE_GIT_COMMIT_MAX_BYTES] = '\0';
	env_start_manifest(git_manifest);
	test_copy_text(g.def.commit, sizeof(g.def.commit), bad_commit);
	const char *git_named_argv[] = { "update", "lib", "main" };
	result = fun_dependency_update(&g.config, 3, git_named_argv, g.ops);
	test_check(result == 1, "named git malformed commit exit 1", "");
	test_expect_capture(&g.err, 0, "Error: lib: invalid resolved pin",
						"named git malformed commit diagnostic");
	test_expect_file_text("work/fun.ini", git_manifest,
						  "named git malformed commit manifest unchanged");
	test_expect_absent("work/vendor/lib/.fun-installed",
					   "named git malformed commit writes no marker");
	env_end();

	/* Git named re-pin pinned specification over limit. */
	char long_spec[2100];
	test_copy_text(long_spec, sizeof(long_spec), "https://host/");
	for (size_t i = 0; i < 2000; i++)
		long_spec[13 + i] = 'a';
	long_spec[13 + 2000] = '/';
	long_spec[13 + 2001] = 'l';
	long_spec[13 + 2002] = 'i';
	long_spec[13 + 2003] = 'b';
	long_spec[13 + 2004] = '\0';
	char long_manifest[2300];
	test_copy_text(long_manifest, sizeof(long_manifest), "name = Demo\nlib = ");
	test_append_text(long_manifest, sizeof(long_manifest), long_spec);
	test_append_text(long_manifest, sizeof(long_manifest), "\n");
	env_start_manifest(long_manifest);
	test_copy_text(g.def.commit, sizeof(g.def.commit), COMMIT_NEW);
	result = fun_dependency_update(&g.config, 3, git_named_argv, g.ops);
	test_check(result == 1, "named overlong pinned spec exit 1", "");
	test_expect_capture(
		&g.err, 0,
		"Error: lib: pinned specification exceeds the manifest value limit",
		"named overlong pinned spec diagnostic");
	test_expect_capture_count(&g.out, 0,
							  "named overlong pinned spec stdout empty");
	test_expect_file_text("work/fun.ini", long_manifest,
						  "named overlong pinned spec manifest unchanged");
	test_expect_absent("work/vendor/lib/.fun-installed",
					   "named overlong pinned spec writes no marker");
	env_end();
}

/* ---------------------------------------------------------------------
 * install tests
 * --------------------------------------------------------------------- */

static void test_install_multi_and_identity(void)
{
	char manifest[2048];
	test_copy_text(manifest, sizeof(manifest),
				   "name = Demo\n"
				   "gh = github://owner/repo@v1#sha256=" DIGEST_NEW "\n"
				   "gl = https://host/org/lib.git@" COMMIT_NEW "\n"
				   "fl = file://work/flsrc\n");
	env_start_manifest(manifest);
	const char *argv[] = { "install" };
	int result = fun_dependency_install(&g.config, 1, argv, g.ops);
	test_check(result == 0, "install multi-kind exit 0", "");
	test_expect_capture(&g.out, 0, "Installed gh", "install gh line");
	test_expect_capture(&g.out, 1, "Installed gl", "install gl line");
	test_expect_capture(&g.out, 2, "Installed fl", "install fl line");
	test_expect_capture_count(&g.out, 3, "install multi stdout count");
	test_expect_capture_count(&g.err, 0, "install multi stderr empty");
	test_expect_file_text("work/fun.ini", manifest,
						  "install multi manifest byte-identical");
	test_expect_file_text("work/vendor/gh/.fun-installed",
						  "github://owner/repo@v1#sha256=" DIGEST_NEW,
						  "install gh marker canonical");
	test_expect_file_text("work/vendor/gl/.fun-installed",
						  "https://host/org/lib.git@" COMMIT_NEW,
						  "install gl marker canonical");
	test_expect_file_text("work/vendor/fl/.fun-installed", "file://work/flsrc",
						  "install fl marker canonical");
	test_expect_file_text("work/vendor/gh/VERSION", "v1.0.0\n",
						  "install github VERSION");
	test_expect_file_text("work/vendor/gl/VERSION", COMMIT_NEW "\n",
						  "install git VERSION");
	test_expect_absent("work/vendor/fl/VERSION", "install file omits VERSION");
	test_check(g.call_count == 3 && test_streq(g.call_names[0], "gh") &&
				   test_streq(g.call_names[1], "gl") &&
				   test_streq(g.call_names[2], "fl"),
			   "install call order", "");
	env_end();

	/* Install does not rewrite unpinned or pinned lines. */
	const char *mixed = "name = Demo\n"
						"unpinned = github://owner/repo@latest\n"
						"pinned = https://host/org/lib.git@" COMMIT_NEW "\n";
	env_start_manifest(mixed);
	result = fun_dependency_install(&g.config, 1, argv, g.ops);
	test_check(result == 0, "install mixed success", "");
	test_expect_file_text("work/fun.ini", mixed,
						  "install mixed manifest byte-identical");
	test_expect_file_text("work/vendor/unpinned/.fun-installed",
						  "github://owner/repo@latest",
						  "install unpinned marker records recorded spec");
	test_expect_file_text("work/vendor/pinned/.fun-installed",
						  "https://host/org/lib.git@" COMMIT_NEW,
						  "install pinned marker records recorded spec");
	env_end();
}

static void test_install_failure_aggregation(void)
{
	const char *manifest = "name = Demo\n"
						   "a = github://owner/a@v1\n"
						   "b = file://work/b\n"
						   "c = file://work/c\n";
	env_start_manifest(manifest);
	(void)test_add_rule("a", 1, FUN_PACKAGE_GITHUB_ERR_NETWORK);
	(void)test_add_rule("b", 3, FUN_PACKAGE_COPY_ERR_IO);
	const char *argv[] = { "install" };
	int result = fun_dependency_install(&g.config, 1, argv, g.ops);
	test_check(result == 1, "install two broken exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: a: GitHub dependency network request failed",
						"install broken a reported");
	test_expect_capture(&g.err, 1,
						"Error: b: Package copy input/output operation failed",
						"install broken b reported");
	test_expect_capture(&g.out, 0, "Installed c",
						"install successful later dependency reported");
	test_check(g.call_count == 3 && test_streq(g.call_names[2], "c"),
			   "install continued after failures", "");
	test_expect_file_text("work/fun.ini", manifest,
						  "install failure manifest byte-identical");
	env_end();

	/* Marker failure reported; remaining dependency continues. */
	env_start_manifest("name = Demo\n"
					   "a = file://work/a\n"
					   "b = file://work/b\n");
	test_check(test_platform_make_dirs("work/vendor/a/.fun-installed") ==
				   TEST_STATUS_OK,
			   "create install marker failure dir", "");
	result = fun_dependency_install(&g.config, 1, argv, g.ops);
	test_check(result == 1, "install marker failure exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: a: Package marker file operation failed",
						"install marker failure reported");
	test_expect_capture(&g.out, 0, "Installed b",
						"install continues after marker failure");
	test_check(g.call_count == 2, "install marker failure attempts all", "");
	env_end();

	/* Empty manifest, invalid manifest. */
	env_start_manifest("name = Demo\n");
	result = fun_dependency_install(&g.config, 1, argv, g.ops);
	test_check(result == 0, "install empty manifest exit 0", "");
	test_expect_capture_count(&g.out, 0, "install empty stdout empty");
	test_expect_capture_count(&g.err, 0, "install empty stderr empty");
	test_check(g.call_count == 0, "install empty zero installers", "");
	env_end();

	const char *invalid = "name = Demo\nbadline\n";
	env_start_manifest(invalid);
	result = fun_dependency_install(&g.config, 1, argv, g.ops);
	test_check(result == 1, "install invalid manifest exit 1", "");
	test_expect_capture(&g.err, 0,
						"fun.ini:2: Manifest contains a malformed line",
						"install invalid manifest diagnostic");
	test_expect_capture_count(&g.out, 0, "install invalid stdout empty");
	test_check(g.call_count == 0, "install invalid no installers", "");
	test_expect_file_text("work/fun.ini", invalid,
						  "install invalid manifest byte-identical");
	env_end();
}

static void test_install_64_order(void)
{
	test_build_many_manifest(0, 64);
	env_start_manifest(g_manifest_buffer);
	const char *argv[] = { "install" };
	int result = fun_dependency_install(&g.config, 1, argv, g.ops);
	test_check(result == 0, "install 64 dependencies exit 0", "");
	test_check(g.call_count == 64, "install 64 calls none dropped", "");
	test_expect_capture_count(&g.out, 64, "install 64 stdout lines");
	int order_ok = 1;
	for (int i = 0; i < 64; i++) {
		char expected[64];
		char number[16];
		test_uint_to_text((unsigned int)i, number);
		test_copy_text(expected, sizeof(expected), "dep");
		test_append_text(expected, sizeof(expected), number);
		if (i < (int)g.call_count && !test_streq(g.call_names[i], expected))
			order_ok = 0;
		char line[80];
		test_copy_text(line, sizeof(line), "Installed ");
		test_append_text(line, sizeof(line), expected);
		if (!test_streq(g.out.lines[i], line))
			order_ok = 0;
	}
	test_check(order_ok, "install 64 order preserved", "");
	test_expect_file_text("work/fun.ini", g_manifest_buffer,
						  "install 64 manifest byte-identical");
	env_end();
}

/* ---------------------------------------------------------------------
 * remove tests
 * --------------------------------------------------------------------- */

static void test_remove_paths(void)
{
	const char *manifest = "name = Demo\n"
						   "shared = file://work/shared\n"
						   "other = file://work/other\n";
	env_start_manifest(manifest);
	test_check(test_platform_make_dirs("work/vendor/shared") == TEST_STATUS_OK,
			   "create remove vendor dir", "");
	test_write_text("work/vendor/shared/file.txt", "payload");
	const char *argv[] = { "remove", "shared" };
	int result = fun_dependency_remove(&g.config, 2, argv, g.ops);
	test_check(result == 0, "remove existing exit 0", "");
	test_expect_capture(&g.out, 0, "Removed shared", "remove stdout");
	test_expect_capture_count(&g.out, 1, "remove single stdout line");
	test_expect_capture_count(&g.err, 0, "remove stderr empty");
	test_expect_file_text("work/fun.ini",
						  "name = Demo\nother = file://work/other\n",
						  "remove deletes line preserving others");
	test_expect_absent("work/vendor/shared", "remove deletes vendor dir");
	env_end();

	/* Missing line and directory warnings. */
	env_start_manifest("name = Demo\n");
	const char *ghost_argv[] = { "remove", "ghost" };
	result = fun_dependency_remove(&g.config, 2, ghost_argv, g.ops);
	test_check(result == 0, "remove ghost exit 0", "");
	test_expect_capture_count(&g.out, 0, "remove ghost stdout empty");
	test_expect_capture(&g.err, 0,
						"Warning: dependency 'ghost' is not in the manifest",
						"remove ghost line warning");
	test_expect_capture(&g.err, 1,
						"Warning: vendor directory for 'ghost' is absent",
						"remove ghost dir warning");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "remove ghost manifest byte-identical");
	env_end();

	/* Present line, absent vendor dir. */
	env_start_manifest("name = Demo\nshared = file://work/shared\n");
	result = fun_dependency_remove(&g.config, 2, argv, g.ops);
	test_check(result == 0, "remove missing vendor exit 0", "");
	test_expect_capture(&g.out, 0, "Removed shared",
						"remove missing vendor still removes line");
	test_expect_capture(&g.err, 0,
						"Warning: vendor directory for 'shared' is absent",
						"remove missing vendor warning");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "remove missing vendor line deleted");
	env_end();

	/* Absent line but real orphan vendor directory still removed. */
	env_start_manifest("name = Demo\n");
	test_check(test_platform_make_dirs("work/vendor/orphan") == TEST_STATUS_OK,
			   "create orphan vendor dir", "");
	const char *orphan_argv[] = { "remove", "orphan" };
	result = fun_dependency_remove(&g.config, 2, orphan_argv, g.ops);
	test_check(result == 0, "remove orphan vendor exit 0", "");
	test_expect_capture(&g.err, 0,
						"Warning: dependency 'orphan' is not in the manifest",
						"remove orphan line warning");
	test_expect_capture_count(&g.err, 1, "remove orphan single warning");
	test_expect_capture(&g.out, 0, "Removed orphan",
						"remove orphan prints Removed");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "remove orphan manifest byte-identical");
	test_expect_absent("work/vendor/orphan",
					   "remove orphan removes vendor dir");
	env_end();

	/* Non-directory regular file entry untouched. */
	env_begin();
	test_write_text("work/fun.ini",
					"name = Demo\nshared = file://work/shared\n");
	test_check(test_platform_make_dirs("work/vendor") == TEST_STATUS_OK,
			   "create vendor root", "");
	test_write_text("work/vendor/shared", "keep-file");
	env_init_config("work", 0, NULL);
	result = fun_dependency_remove(&g.config, 2, argv, g.ops);
	test_check(result == 0, "remove regular file exit 0", "");
	test_expect_capture(
		&g.err, 0,
		"Warning: vendor/shared is not a directory and was not removed",
		"remove regular file warning");
	test_expect_capture(&g.out, 0, "Removed shared",
						"remove regular file prints Removed");
	test_expect_file_text("work/vendor/shared", "keep-file",
						  "remove regular file untouched");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "remove regular file line deleted");
	env_end();

	/* Link entry not followed. */
	env_begin();
	test_check(test_platform_make_dirs("work/vendor") == TEST_STATUS_OK,
			   "create vendor root for link", "");
	test_check(test_platform_make_dirs("work/link-target") == TEST_STATUS_OK,
			   "create link target dir", "");
	test_write_text("work/link-target/inside.txt", "target");
	TestCreateResult link =
		test_platform_create_dir_link("work/vendor/linked", "work/link-target");
	if (link.status == TEST_STATUS_OK) {
		test_write_text("work/fun.ini",
						"name = Demo\nlinked = file://work/linked\n");
		env_init_config("work", 0, NULL);
		const char *linked_argv[] = { "remove", "linked" };
		result = fun_dependency_remove(&g.config, 2, linked_argv, g.ops);
		test_check(result == 0, "remove link exit 0", "");
		test_expect_capture(
			&g.err, 0,
			"Warning: vendor/linked is not a directory and was not removed",
			"remove link warning");
		test_expect_file_text("work/link-target/inside.txt", "target",
							  "remove link target untouched");
		test_expect_file_text("work/fun.ini", "name = Demo\n",
							  "remove link line deleted");
		TestPathKind kind = TEST_PATH_MISSING;
		(void)test_platform_path_kind("work/vendor/linked", &kind);
		test_check(kind == TEST_PATH_SYMLINK_OR_REPARSE,
				   "remove link entry left in place", "entry removed");
		env_end();
	} else if (link.status == TEST_STATUS_SKIP) {
		test_check(1, "remove link sub-case skipped", "");
		env_end();
	} else {
		test_check(0, "create remove link fixture", "helper failed");
		env_end();
	}

	/* Setting and invalid names rejected; invalid name standalone fixed. */
	env_start_manifest("name = Demo\n");
	const char *setting_argv[] = { "remove", "name" };
	result = fun_dependency_remove(&g.config, 2, setting_argv, g.ops);
	test_check(result == 1, "remove setting exit 1", "");
	test_expect_capture(
		&g.err, 0,
		"Error: Dependency name conflicts with a known project setting: name",
		"remove setting diagnostic");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "remove setting manifest unchanged");
	env_end();

	const char *invalid = "broken manifest line\n";
	env_start_manifest(invalid);
	char bad_name[16];
	test_copy_text(bad_name, sizeof(bad_name), "b");
	/* Embed a control byte without using string escapes in source labels. */
	bad_name[1] = 1;
	bad_name[2] = 'd';
	bad_name[3] = '\0';
	const char *bad_argv[] = { "remove", bad_name };
	result = fun_dependency_remove(&g.config, 2, bad_argv, g.ops);
	test_check(result == 1, "remove invalid name exit 1", "");
	test_expect_capture(&g.err, 0, "Error: Manifest dependency name is invalid",
						"remove invalid name fixed stderr");
	test_expect_capture_absent(&g.err, bad_name, "remove invalid name no echo");
	test_expect_file_text("work/fun.ini", invalid,
						  "remove invalid name validated before manifest");
	env_end();

	/* Invalid manifest before changes. */
	env_start_manifest(invalid);
	test_check(test_platform_make_dirs("work/vendor/shared") == TEST_STATUS_OK,
			   "create invalid manifest vendor dir", "");
	result = fun_dependency_remove(&g.config, 2, argv, g.ops);
	test_check(result == 1, "remove invalid manifest exit 1", "");
	test_expect_capture(&g.err, 0,
						"fun.ini:1: Manifest contains a malformed line",
						"remove invalid manifest diagnostic");
	test_expect_capture_count(&g.out, 0, "remove invalid stdout empty");
	test_expect_dir("work/vendor/shared", "remove invalid vendor unchanged");
	test_expect_file_text("work/fun.ini", invalid,
						  "remove invalid manifest byte-identical");
	env_end();

	/* Vendor removal failure exits 1, manifest line remains deleted. */
	env_start_manifest("name = Demo\nshared = file://work/shared\n");
	test_check(test_platform_make_dirs("work/vendor/shared") == TEST_STATUS_OK,
			   "create vendor removal failure dir", "");
	/* Override remove_tree through a copy of default ops. */
	extern FunPackageCopyError test_fail_remove_tree(const char *path,
													 size_t length);
	g.fs_storage = *fun_package_default_ops();
	g.fs_storage.remove_tree = test_fail_remove_tree;
	g.ops_storage.fs_ops = &g.fs_storage;
	result = fun_dependency_remove(&g.config, 2, argv, g.ops);
	test_check(result == 1, "remove vendor failure exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: shared: Package copy input/output operation "
						"failed",
						"remove vendor failure stderr");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "remove vendor failure line remains deleted");
	test_expect_dir("work/vendor/shared",
					"remove vendor failure directory remains");
	test_expect_capture(&g.out, 0, "Removed shared",
						"remove vendor failure prints removed line");
	env_end();
}

FunPackageCopyError test_fail_remove_tree(const char *path, size_t length)
{
	(void)length;
	if (test_streq(path, "work/vendor/shared"))
		return FUN_PACKAGE_COPY_ERR_IO;
	return fun_package_default_ops()->remove_tree(path, length);
}

static void test_remove_line_write_failure(void)
{
	for (int mode = 1; mode <= 2; mode++) {
		const char *manifest = "name = Demo\nshared = file://work/shared\n";
		env_start_manifest(manifest);
		test_check(test_platform_make_dirs("work/vendor/shared") ==
					   TEST_STATUS_OK,
				   "create remove close-failure vendor dir", "");
		test_write_text("work/vendor/shared/file.txt", "keep");
		StringResult opened = fun_config_get_string(&g.config, "name");
		test_check(
			fun_error_is_ok(opened.error) && test_streq(opened.value, "Demo"),
			"open lazy stream for remove close failure", "getter failed");
		fun_config_test_set_close_failure(mode, 1, ERROR_RESULT_FILE_IO_FAILED);
		const char *argv[] = { "remove", "shared" };
		int result = fun_dependency_remove(&g.config, 2, argv, g.ops);
		test_check(result == 1, "remove line failure exit 1", "");
		test_expect_capture(
			&g.err, 0,
			"fun.ini: Manifest write failed in the configuration library",
			"remove line failure diagnostic");
		test_expect_capture_count(&g.out, 0,
								  "remove line failure no Removed line");
		test_expect_file_text("work/fun.ini", "name = Demo\n",
							  "remove line failure complete deletion on disk");
		test_expect_file_text("work/vendor/shared/file.txt", "keep",
							  "remove line failure vendor untouched");
		test_expect_dir("work/vendor/shared",
						"remove line failure vendor dir remains");
		env_end();
	}
}

/* ---------------------------------------------------------------------
 * list tests
 * --------------------------------------------------------------------- */

static void test_list_rows_and_warnings(void)
{
	char manifest[2048];
	test_copy_text(manifest, sizeof(manifest),
				   "name = Demo\n"
				   "pinned = github://owner/repo@v0.3.1#sha256=" DIGEST_NEW "\n"
				   "commit = github://owner/other@" COMMIT_OLD "\n"
				   "gitdep = https://host/org/lib.git@" COMMIT_NEW "\n"
				   "onlyref = github://owner/refonly@main\n"
				   "onlydigest = file://work/file#sha256=" DIGEST_ALT "\n"
				   "bare = file://work/bare\n"
				   "gitbare = https://host/org/gitbare.git\n");
	env_start_manifest(manifest);
	/* Create matching vendor dirs and markers for all rows. */
	const char *names[] = { "pinned",	  "commit", "gitdep", "onlyref",
							"onlydigest", "bare",	"gitbare" };
	const char *values[] = {
		"github://owner/repo@v0.3.1#sha256=" DIGEST_NEW,
		"github://owner/other@" COMMIT_OLD,
		"https://host/org/lib.git@" COMMIT_NEW,
		"github://owner/refonly@main",
		"file://work/file#sha256=" DIGEST_ALT,
		"file://work/bare",
		"https://host/org/gitbare.git",
	};
	for (size_t i = 0; i < 7; i++) {
		char dir[256];
		test_join_path(dir, sizeof(dir), "work/vendor", names[i]);
		test_check(test_platform_make_dirs(dir) == TEST_STATUS_OK,
				   "create list vendor dir", dir);
		char marker[512];
		test_join_path(marker, sizeof(marker), dir, ".fun-installed");
		test_write_text(marker, values[i]);
	}
	const char *argv[] = { "list" };
	int result = fun_dependency_list(&g.config, 1, argv, g.ops);
	test_check(result == 0, "list rows exit 0", "");
	test_expect_capture_count(&g.out, 7, "list seven rows");
	test_expect_capture(&g.out, 0,
						"pinned\tgithub\t@v0.3.1#sha256=" DIGEST_NEW
						"\tinstalled",
						"list pinned row");
	test_expect_capture(&g.out, 1, "commit\tgithub\t@" COMMIT_OLD "\tinstalled",
						"list commit row");
	test_expect_capture(&g.out, 2, "gitdep\tgit\t@" COMMIT_NEW "\tinstalled",
						"list git row");
	test_expect_capture(&g.out, 3, "onlyref\tgithub\t@main\tinstalled",
						"list only-ref row");
	test_expect_capture(&g.out, 4,
						"onlydigest\tfile\t#sha256=" DIGEST_ALT "\tinstalled",
						"list only-digest row");
	test_expect_capture(&g.out, 5, "bare\tfile\t-\tinstalled", "list bare row");
	test_expect_capture(&g.out, 6, "gitbare\tgit\t-\tinstalled",
						"list git-bare row");
	test_expect_capture_count(&g.err, 0, "list rows stderr empty");
	test_expect_file_text("work/fun.ini", manifest,
						  "list rows manifest byte-identical");
	env_end();

	/* Missing/mismatch warnings and states. */
	const char *manifest2 = "name = Demo\n"
							"ghost = file://work/ghost\n"
							"stale = file://work/stale\n"
							"good = file://work/good\n";
	env_start_manifest(manifest2);
	test_check(test_platform_make_dirs("work/vendor/stale") == TEST_STATUS_OK,
			   "create mismatch vendor dir", "");
	test_write_text("work/vendor/stale/.fun-installed", "other");
	test_check(test_platform_make_dirs("work/vendor/good") == TEST_STATUS_OK,
			   "create good vendor dir", "");
	test_write_text("work/vendor/good/.fun-installed", "file://work/good");
	result = fun_dependency_list(&g.config, 1, argv, g.ops);
	test_check(result == 0, "list warnings still exit 0", "");
	test_expect_capture(&g.out, 0, "ghost\tfile\t-\tmissing",
						"list missing row");
	test_expect_capture(&g.out, 1, "stale\tfile\t-\tmismatch",
						"list mismatch row");
	test_expect_capture(&g.out, 2, "good\tfile\t-\tinstalled", "list good row");
	test_expect_capture(
		&g.err, 0,
		"Warning: dependency 'ghost' has no installed vendor directory "
		"(vendor/ghost)",
		"list missing warning");
	test_expect_capture(
		&g.err, 1,
		"Warning: dependency 'stale' installed copy does not match the "
		"manifest",
		"list mismatch warning");
	test_expect_capture_count(&g.err, 2, "list warnings count");
	test_expect_file_text("work/fun.ini", manifest2,
						  "list warnings manifest byte-identical");
	env_end();

	/* Uppercase digest canonical match. */
	char upper_line[512];
	test_copy_text(upper_line, sizeof(upper_line),
				   "name = Demo\nup = github://owner/repo@v1#sha256=");
	test_append_text(upper_line, sizeof(upper_line), DIGEST_UPPER);
	test_append_text(upper_line, sizeof(upper_line), "\n");
	env_start_manifest(upper_line);
	test_check(test_platform_make_dirs("work/vendor/up") == TEST_STATUS_OK,
			   "create uppercase list dir", "");
	test_write_text("work/vendor/up/.fun-installed",
					"github://owner/repo@v1#sha256=" DIGEST_A_LOWER);
	result = fun_dependency_list(&g.config, 1, argv, g.ops);
	test_check(result == 0, "list uppercase digest exit 0", "");
	test_expect_capture(&g.out, 0,
						"up\tgithub\t@v1#sha256=" DIGEST_A_LOWER "\tinstalled",
						"list uppercase digest canonical matches installed");
	test_expect_capture_count(&g.err, 0, "list upper stderr empty");
	env_end();

	/* Invalid manifest produces no rows. */
	env_start_manifest("broken manifest line\n");
	result = fun_dependency_list(&g.config, 1, argv, g.ops);
	test_check(result == 1, "list invalid manifest exit 1", "");
	test_expect_capture(&g.err, 0,
						"fun.ini:1: Manifest contains a malformed line",
						"list invalid diagnostic");
	test_expect_capture_count(&g.out, 0, "list invalid no rows");
	env_end();

	/* Internal marker error. */
	env_start_manifest("name = Demo\ndep = file://work/dep\n");
	g.fs_storage = *fun_package_default_ops();
	extern FunPackageCopyError test_fail_entry_kind(
		const char *path, size_t length, FunPackageEntryKind *out);
	g.fs_storage.entry_kind = test_fail_entry_kind;
	g.ops_storage.fs_ops = &g.fs_storage;
	result = fun_dependency_list(&g.config, 1, argv, g.ops);
	test_check(result == 1, "list marker error exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: dep: Package marker file operation failed",
						"list marker error stderr");
	test_expect_capture_count(&g.out, 0, "list marker error no rows");
	env_end();

	/* 64-dependency ordering. */
	test_build_many_manifest(0, 64);
	env_start_manifest(g_manifest_buffer);
	result = fun_dependency_list(&g.config, 1, argv, g.ops);
	test_check(result == 0, "list 64 exit 0", "");
	test_expect_capture_count(&g.out, 64, "list 64 rows");
	int order_ok = 1;
	for (int i = 0; i < 64; i++) {
		char expected[64];
		char number[16];
		test_uint_to_text((unsigned int)i, number);
		test_copy_text(expected, sizeof(expected), "dep");
		test_append_text(expected, sizeof(expected), number);
		test_append_text(expected, sizeof(expected), "\tfile\t-\tmissing");
		if (!test_streq(g.out.lines[i], expected))
			order_ok = 0;
	}
	test_check(order_ok, "list 64 order preserved", "");
	test_expect_file_text("work/fun.ini", g_manifest_buffer,
						  "list 64 manifest byte-identical");
	env_end();
}

FunPackageCopyError test_fail_entry_kind(const char *path, size_t length,
										 FunPackageEntryKind *out)
{
	(void)length;
	if (test_streq(path, "work/vendor/dep"))
		return FUN_PACKAGE_COPY_ERR_IO;
	return fun_package_default_ops()->entry_kind(path, length, out);
}

static void test_long_dependency_names(void)
{
	char name[FUN_MANIFEST_NAME_MAX_BYTES + 1];
	for (size_t i = 0; i < FUN_MANIFEST_NAME_MAX_BYTES; i++)
		name[i] = 'd';
	name[FUN_MANIFEST_NAME_MAX_BYTES] = '\0';
	char manifest[512];
	test_copy_text(manifest, sizeof(manifest), "name = Demo\n");
	test_append_text(manifest, sizeof(manifest), name);
	test_append_text(manifest, sizeof(manifest), " = file://work/shared\n");
	char row_missing[600];
	test_copy_text(row_missing, sizeof(row_missing), name);
	test_append_text(row_missing, sizeof(row_missing), "\tfile\t-\tmissing");
	char row_mismatch[600];
	test_copy_text(row_mismatch, sizeof(row_mismatch), name);
	test_append_text(row_mismatch, sizeof(row_mismatch), "\tfile\t-\tmismatch");
	char row_installed[600];
	test_copy_text(row_installed, sizeof(row_installed), name);
	test_append_text(row_installed, sizeof(row_installed),
					 "\tfile\t-\tinstalled");
	char warning_missing[700];
	test_copy_text(warning_missing, sizeof(warning_missing),
				   "Warning: dependency '");
	test_append_text(warning_missing, sizeof(warning_missing), name);
	test_append_text(warning_missing, sizeof(warning_missing),
					 "' has no installed vendor directory (vendor/");
	test_append_text(warning_missing, sizeof(warning_missing), name);
	test_append_text(warning_missing, sizeof(warning_missing), ")");
	char warning_mismatch[700];
	test_copy_text(warning_mismatch, sizeof(warning_mismatch),
				   "Warning: dependency '");
	test_append_text(warning_mismatch, sizeof(warning_mismatch), name);
	test_append_text(warning_mismatch, sizeof(warning_mismatch),
					 "' installed copy does not match the manifest");
	char installed_line[400];
	test_copy_text(installed_line, sizeof(installed_line), "Installed ");
	test_append_text(installed_line, sizeof(installed_line), name);
	char removed_line[400];
	test_copy_text(removed_line, sizeof(removed_line), "Removed ");
	test_append_text(removed_line, sizeof(removed_line), name);

	const char *list_argv[] = { "list" };
	env_start_manifest(manifest);
	int result = fun_dependency_list(&g.config, 1, list_argv, g.ops);
	test_check(result == 0, "list 255-byte missing name exit 0", "");
	test_expect_capture(&g.out, 0, row_missing, "list 255-byte missing row");
	test_expect_capture_count(&g.out, 1, "list 255-byte missing row count");
	test_expect_capture(&g.err, 0, warning_missing,
						"list 255-byte missing warning");
	test_expect_capture_count(&g.err, 1, "list 255-byte missing warning count");
	test_expect_file_text("work/fun.ini", manifest,
						  "list 255-byte missing manifest unchanged");
	env_end();

	env_start_manifest(manifest);
	test_check(test_platform_make_dirs("work/vendor") == TEST_STATUS_OK,
			   "create 255-byte list vendor root", "");
	char directory[1024];
	test_join_path(directory, sizeof(directory), "work/vendor", name);
	size_t directory_length = (size_t)fun_string_length(directory);
	FunPackageCopyError created = fun_package_default_ops()->create_directory(
		directory, directory_length);
	test_check(created == FUN_PACKAGE_COPY_OK ||
				   created == FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
			   "create 255-byte mismatch vendor dir", "");
	result = fun_dependency_list(&g.config, 1, list_argv, g.ops);
	test_check(result == 0, "list 255-byte mismatch exit 0", "");
	test_expect_capture(&g.out, 0, row_mismatch, "list 255-byte mismatch row");
	test_expect_capture(&g.err, 0, warning_mismatch,
						"list 255-byte mismatch warning");
	test_expect_capture_count(&g.err, 1,
							  "list 255-byte mismatch warning count");
	test_expect_file_text("work/fun.ini", manifest,
						  "list 255-byte mismatch manifest unchanged");
	test_check(fun_package_default_ops()->remove_tree(
				   directory, directory_length) == FUN_PACKAGE_COPY_OK,
			   "cleanup 255-byte mismatch vendor dir", "");
	env_end();

	env_start_manifest(manifest);
	FakeRule *rule = test_add_rule(name, 0, 0);
	rule->payload[0] = '\0';
	const char *install_argv[] = { "install" };
	result = fun_dependency_install(&g.config, 1, install_argv, g.ops);
	test_check(result == 0, "install 255-byte name exit 0", "");
	test_expect_capture(&g.out, 0, installed_line,
						"install 255-byte name stdout");
	test_expect_capture_count(&g.err, 0, "install 255-byte name stderr empty");
	test_expect_file_text("work/fun.ini", manifest,
						  "install 255-byte name manifest unchanged");
	FunPackageInstallState state = FUN_PACKAGE_INSTALL_STATE_MISSING;
	const char *spec = "file://work/shared";
	test_check(
		fun_package_marker_check(fun_package_default_ops(), "work/vendor",
								 (size_t)fun_string_length("work/vendor"), name,
								 spec, (size_t)fun_string_length(spec),
								 &state) == FUN_PACKAGE_MARKER_OK &&
			state == FUN_PACKAGE_INSTALL_STATE_INSTALLED,
		"install 255-byte name marker installed", "state mismatch");
	g.out.count = 0;
	g.err.count = 0;
	result = fun_dependency_list(&g.config, 1, list_argv, g.ops);
	test_check(result == 0, "list 255-byte installed exit 0", "");
	test_expect_capture(&g.out, 0, row_installed,
						"list 255-byte installed row");
	test_expect_capture_count(&g.err, 0,
							  "list 255-byte installed stderr empty");
	g.out.count = 0;
	g.err.count = 0;
	const char *remove_argv[] = { "remove", name };
	result = fun_dependency_remove(&g.config, 2, remove_argv, g.ops);
	test_check(result == 0, "remove 255-byte name exit 0", "");
	test_expect_capture(&g.out, 0, removed_line, "remove 255-byte name stdout");
	test_expect_capture_count(&g.err, 0, "remove 255-byte name stderr empty");
	test_expect_file_text("work/fun.ini", "name = Demo\n",
						  "remove 255-byte name manifest updated");
	FunPackageEntryKind kind = FUN_PACKAGE_ENTRY_MISSING;
	test_check(fun_package_default_ops()->entry_kind(
				   directory, directory_length, &kind) == FUN_PACKAGE_COPY_OK &&
				   kind == FUN_PACKAGE_ENTRY_MISSING,
			   "remove 255-byte name removes vendor dir", "");
	env_end();
}

static void test_missing_manifest_commands(void)
{
	const char *list_argv[] = { "list" };
	const char *install_argv[] = { "install" };
	const char *update_argv[] = { "update" };
	const char *named_argv[] = { "update", "ghost", "v1" };

	env_start_empty_manifest();
	int result = fun_dependency_list(&g.config, 1, list_argv, g.ops);
	test_check(result == 0, "list absent manifest exit 0", "");
	test_expect_capture_count(&g.out, 0, "list absent manifest stdout empty");
	test_expect_capture_count(&g.err, 0, "list absent manifest stderr empty");
	test_expect_absent("work/fun.ini", "list absent manifest creates none");
	env_end();

	env_start_empty_manifest();
	result = fun_dependency_install(&g.config, 1, install_argv, g.ops);
	test_check(result == 0, "install absent manifest exit 0", "");
	test_expect_capture_count(&g.out, 0,
							  "install absent manifest stdout empty");
	test_expect_capture_count(&g.err, 0,
							  "install absent manifest stderr empty");
	test_expect_absent("work/fun.ini", "install absent manifest creates none");
	env_end();

	env_start_empty_manifest();
	result = fun_dependency_update(&g.config, 1, update_argv, g.ops);
	test_check(result == 0, "update absent manifest exit 0", "");
	test_expect_capture_count(&g.out, 0, "update absent manifest stdout empty");
	test_expect_capture_count(&g.err, 0, "update absent manifest stderr empty");
	test_expect_absent("work/fun.ini", "update absent manifest creates none");
	env_end();

	env_start_empty_manifest();
	result = fun_dependency_update(&g.config, 3, named_argv, g.ops);
	test_check(result == 1, "named update absent manifest exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: dependency 'ghost' is not in the manifest",
						"named update absent manifest diagnostic");
	test_expect_capture_count(&g.out, 0,
							  "named update absent manifest stdout empty");
	test_check(g.call_count == 0, "named update absent manifest no installer",
			   "");
	test_expect_absent("work/fun.ini",
					   "named update absent manifest creates none");
	env_end();
}

/* ---------------------------------------------------------------------
 * update tests
 * --------------------------------------------------------------------- */

static void test_update_no_args(void)
{
	const char *old_manifest =
		"name = Demo\n"
		"gh = github://owner/repo@v0.3.1#sha256=" DIGEST_OLD "\n";
	char new_line[512];
	test_copy_text(new_line, sizeof(new_line),
				   "github://owner/repo@v0.4.0#sha256=");
	test_append_text(new_line, sizeof(new_line), DIGEST_NEW);
	char updated_manifest[1024];
	test_copy_text(updated_manifest, sizeof(updated_manifest),
				   "name = Demo\ngh = ");
	test_append_text(updated_manifest, sizeof(updated_manifest), new_line);
	test_append_text(updated_manifest, sizeof(updated_manifest), "\n");
	char updated_stdout[1024];
	test_copy_text(updated_stdout, sizeof(updated_stdout), "Updated gh = ");
	test_append_text(updated_stdout, sizeof(updated_stdout), new_line);

	/* Advancement. */
	env_start_manifest(old_manifest);
	test_check(test_platform_make_dirs("work/vendor/gh") == TEST_STATUS_OK,
			   "create old update vendor", "");
	test_write_text("work/vendor/gh/payload.txt", "old");
	test_write_text("work/vendor/gh/.fun-installed",
					"github://owner/repo@v0.3.1#sha256=" DIGEST_OLD);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.4.0");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	const char *argv[] = { "update" };
	int result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 0, "update advancement exit 0", "");
	test_expect_capture(&g.out, 0, updated_stdout, "update advancement stdout");
	test_expect_file_text("work/fun.ini", updated_manifest,
						  "update advancement manifest");
	test_expect_file_text("work/vendor/gh/.fun-installed", new_line,
						  "update advancement marker");
	test_expect_file_text("work/vendor/gh/payload.txt", "new",
						  "update advancement installed new tree");
	test_expect_file_text("work/vendor/gh/VERSION", "v0.4.0\n",
						  "update advancement writes VERSION");
	test_check(g.call_count == 1 &&
				   test_streq(g.call_specs[0], "github://owner/repo"),
			   "update installs newest release without old ref/digest", "");
	env_end();

	/* Only GitHub lines advance; git/file skipped; formatting preserved. */
	const char *mixed =
		"; comment\r\n"
		"name = Demo\r\n"
		"first = github://owner/first@v1#sha256=" DIGEST_OLD "\r\n"
		"second = github://owner/second@v1#sha256=" DIGEST_OLD "\r\n"
		"gl = https://host/org/lib.git@" COMMIT_NEW "\r\n"
		"fl = file://work/flsrc\r\n"
		"\r\n";
	env_start_manifest(mixed);
	char first_pinned[256];
	test_copy_text(first_pinned, sizeof(first_pinned),
				   "github://owner/first@v2#sha256=");
	test_append_text(first_pinned, sizeof(first_pinned), DIGEST_ALT);
	char second_pinned[256];
	test_copy_text(second_pinned, sizeof(second_pinned),
				   "github://owner/second@v2#sha256=");
	test_append_text(second_pinned, sizeof(second_pinned), DIGEST_ALT);
	FakeRule *first_rule = test_add_rule("first", 0, 0);
	test_copy_text(first_rule->tag, sizeof(first_rule->tag), "v2");
	test_copy_text(first_rule->digest, sizeof(first_rule->digest), DIGEST_ALT);
	FakeRule *second_rule = test_add_rule("second", 0, 0);
	test_copy_text(second_rule->tag, sizeof(second_rule->tag), "v2");
	test_copy_text(second_rule->digest, sizeof(second_rule->digest),
				   DIGEST_ALT);
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 0, "update mixed exit 0", "");
	char expected_mixed[2048];
	test_copy_text(expected_mixed, sizeof(expected_mixed),
				   "; comment\r\nname = Demo\r\nfirst = ");
	test_append_text(expected_mixed, sizeof(expected_mixed), first_pinned);
	test_append_text(expected_mixed, sizeof(expected_mixed), "\r\nsecond = ");
	test_append_text(expected_mixed, sizeof(expected_mixed), second_pinned);
	test_append_text(expected_mixed, sizeof(expected_mixed),
					 "\r\ngl = https://host/org/lib.git@" COMMIT_NEW
					 "\r\nfl = file://work/flsrc\r\n\r\n");
	test_expect_file_text("work/fun.ini", expected_mixed,
						  "update preserves formatting and skips git/file");
	test_expect_capture_contains(&g.out, "Skipped gl (git)",
								 "update skips git");
	test_expect_capture_contains(&g.out, "Skipped fl (file)",
								 "update skips file");
	test_expect_file_text("work/vendor/first/VERSION", "v2\n",
						  "update mixed first VERSION");
	test_expect_file_text("work/vendor/second/VERSION", "v2\n",
						  "update mixed second VERSION");
	test_check(g.call_count == 2, "update calls only GitHub deps", "");
	env_end();

	/* Wrong digest repair. */
	env_start_manifest(old_manifest);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.4.0");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 0, "update wrong digest repaired exit 0", "");
	test_expect_file_text("work/fun.ini", updated_manifest,
						  "update wrong digest line repaired");
	test_check(g.call_count == 1, "update wrong digest ran installer", "");
	env_end();

	/* Up-to-date writes no manifest change but refreshes marker. */
	char up_to_date_line[512];
	test_copy_text(up_to_date_line, sizeof(up_to_date_line),
				   "github://owner/repo@v0.4.0#sha256=");
	test_append_text(up_to_date_line, sizeof(up_to_date_line), DIGEST_NEW);
	char current_manifest[1024];
	test_copy_text(current_manifest, sizeof(current_manifest),
				   "name = Demo\ngh = ");
	test_append_text(current_manifest, sizeof(current_manifest),
					 up_to_date_line);
	test_append_text(current_manifest, sizeof(current_manifest), "\n");
	env_start_manifest(current_manifest);
	test_check(test_platform_make_dirs("work/vendor/gh") == TEST_STATUS_OK,
			   "create up-to-date vendor", "");
	test_write_text("work/vendor/gh/.fun-installed", "stale");
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.4.0");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 0, "update up-to-date exit 0", "");
	test_expect_capture(&g.out, 0, "Up-to-date gh", "update up-to-date stdout");
	test_expect_file_text("work/fun.ini", current_manifest,
						  "update up-to-date manifest byte-identical");
	test_expect_file_text("work/vendor/gh/.fun-installed", up_to_date_line,
						  "update up-to-date refreshes marker");
	env_end();

	/* Failure aggregation and continued processing. */
	const char *two_manifest = "name = Demo\n"
							   "a = github://owner/a@v1#sha256=" DIGEST_OLD
							   "\nb = github://owner/b@v1#sha256=" DIGEST_OLD
							   "\n";
	env_start_manifest(two_manifest);
	test_check(test_platform_make_dirs("work/vendor/a") == TEST_STATUS_OK,
			   "create failed update old vendor", "");
	test_write_text("work/vendor/a/payload.txt", "old");
	test_write_text("work/vendor/a/.fun-installed",
					"github://owner/a@v1#sha256=" DIGEST_OLD);
	(void)test_add_rule("a", 1, FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH);
	const FakeRule *b_rule = test_add_rule("b", 0, 0);
	(void)b_rule;
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 1, "update failure aggregation exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: a: GitHub dependency digest mismatch",
						"update failed dep reported");
	test_expect_capture(
		&g.out, 0, "Updated b = github://owner/b@v1.0.0#sha256=" DIGEST_NEW,
		"update continues after failure");
	test_expect_file_text("work/vendor/a/payload.txt", "old",
						  "update failure preserves old vendor");
	test_expect_file_text("work/vendor/a/.fun-installed",
						  "github://owner/a@v1#sha256=" DIGEST_OLD,
						  "update failure preserves old marker");
	char two_expected[1024];
	test_copy_text(two_expected, sizeof(two_expected),
				   "name = Demo\na = github://owner/a@v1#sha256=" DIGEST_OLD
				   "\nb = github://owner/b@v1.0.0#sha256=" DIGEST_NEW "\n");
	test_expect_file_text("work/fun.ini", two_expected,
						  "update failed line unchanged other advanced");
	env_end();

	/* Marker failure after install leaves verified tree and old line. */
	env_start_manifest(old_manifest);
	test_check(test_platform_make_dirs("work/vendor/gh/.fun-installed") ==
				   TEST_STATUS_OK,
			   "create update marker failure dir", "");
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.4.0");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 1, "update marker failure exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: gh: Package marker file operation failed",
						"update marker failure stderr");
	test_expect_capture_count(&g.out, 0, "update marker failure stdout empty");
	test_expect_file_text("work/fun.ini", old_manifest,
						  "update marker failure line unchanged");
	test_expect_file_text("work/vendor/gh/payload.txt", "new",
						  "update marker failure new verified tree present");
	env_end();

	/* Pre-replacement manifest update failure via scanner seam. */
	env_start_manifest(old_manifest);
	FakeRule *scan_rule = test_add_rule("gh", 0, 0);
	test_copy_text(scan_rule->tag, sizeof(scan_rule->tag), "v0.4.0");
	test_copy_text(scan_rule->digest, sizeof(scan_rule->digest), DIGEST_NEW);
	scan_rule->arm_scan_fail = 1;
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 1, "update pre-replacement failure exit 1", "");
	test_expect_capture(
		&g.err, 0, "fun.ini: Manifest read failed in the configuration library",
		"update pre-replacement diagnostic");
	test_expect_file_text("work/fun.ini", old_manifest,
						  "update pre-replacement old line byte-identical");
	test_expect_file_text("work/vendor/gh/.fun-installed", new_line,
						  "update pre-replacement marker updated");
	env_end();

	/* Marker failure continues with later dependencies. */
	const char *two_old = "name = Demo\n"
						  "a = github://owner/a@v1#sha256=" DIGEST_OLD
						  "\nb = github://owner/b@v1#sha256=" DIGEST_OLD "\n";
	env_start_manifest(two_old);
	test_check(test_platform_make_dirs("work/vendor/a/.fun-installed") ==
				   TEST_STATUS_OK,
			   "create continuation marker failure dir", "");
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v2");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 1, "update marker failure continuation exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: a: Package marker file operation failed",
						"update marker failure continuation stderr");
	test_expect_capture(&g.out, 0,
						"Updated b = github://owner/b@v2#sha256=" DIGEST_NEW,
						"update marker failure continues later dependency");
	char continuation_manifest[1024];
	test_copy_text(continuation_manifest, sizeof(continuation_manifest),
				   "name = Demo\na = github://owner/a@v1#sha256=" DIGEST_OLD
				   "\nb = github://owner/b@v2#sha256=" DIGEST_NEW "\n");
	test_expect_file_text("work/fun.ini", continuation_manifest,
						  "update marker failure manifest lines handled");
	test_expect_file_text("work/vendor/b/.fun-installed",
						  "github://owner/b@v2#sha256=" DIGEST_NEW,
						  "update marker failure later marker updated");
	test_check(g.call_count == 2 && test_streq(g.call_names[0], "a") &&
				   test_streq(g.call_names[1], "b"),
			   "update marker failure later dependency attempted", "");
	env_end();

	/* Manifest edit failure continues with later dependencies. */
	env_start_manifest(two_old);
	FakeRule *continue_rule = test_add_rule("a", 0, 0);
	test_copy_text(continue_rule->tag, sizeof(continue_rule->tag), "v2");
	test_copy_text(continue_rule->digest, sizeof(continue_rule->digest),
				   DIGEST_NEW);
	continue_rule->arm_scan_fail = 1;
	FakeRule *next_rule = test_add_rule("b", 0, 0);
	test_copy_text(next_rule->tag, sizeof(next_rule->tag), "v2");
	test_copy_text(next_rule->digest, sizeof(next_rule->digest), DIGEST_NEW);
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 1, "update manifest failure continuation exit 1", "");
	test_expect_capture(
		&g.err, 0, "fun.ini: Manifest read failed in the configuration library",
		"update manifest failure continuation stderr");
	test_expect_capture(&g.out, 0,
						"Updated b = github://owner/b@v2#sha256=" DIGEST_NEW,
						"update manifest failure continues later dependency");
	test_expect_file_text("work/fun.ini", continuation_manifest,
						  "update manifest failure lines handled");
	test_expect_file_text("work/vendor/a/.fun-installed",
						  "github://owner/a@v2#sha256=" DIGEST_NEW,
						  "update manifest failure first marker updated");
	test_expect_file_text("work/vendor/b/.fun-installed",
						  "github://owner/b@v2#sha256=" DIGEST_NEW,
						  "update manifest failure second marker updated");
	test_check(g.call_count == 2, "update manifest failure attempts both", "");
	env_end();

	/* Post-replacement close failure: complete updated line on disk. */
	for (int mode = 1; mode <= 2; mode++) {
		env_start_manifest(old_manifest);
		StringResult opened = fun_config_get_string(&g.config, "gh");
		test_check(fun_error_is_ok(opened.error),
				   "open lazy stream for update close failure",
				   "getter failed");
		fun_config_test_set_close_failure(mode, 1, ERROR_RESULT_FILE_IO_FAILED);
		test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.4.0");
		test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
		result = fun_dependency_update(&g.config, 1, argv, g.ops);
		test_check(result == 1, "update post-replacement exit 1", "");
		test_expect_capture(
			&g.err, 0,
			"fun.ini: Manifest write failed in the configuration library",
			"update post-replacement diagnostic");
		test_expect_file_text("work/fun.ini", updated_manifest,
							  "update post-replacement complete line on disk");
		test_expect_file_text("work/vendor/gh/.fun-installed", new_line,
							  "update post-replacement marker not rolled back");
		env_end();
	}

	/* Invalid manifest and valid empty dependency list. */
	env_start_manifest("broken manifest line\n");
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 1, "update invalid manifest exit 1", "");
	test_expect_capture(&g.err, 0,
						"fun.ini:1: Manifest contains a malformed line",
						"update invalid diagnostic");
	test_check(g.call_count == 0, "update invalid no installers", "");
	env_end();

	env_start_manifest("name = Demo\n");
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 0, "update empty dependency list exit 0", "");
	test_expect_capture_count(&g.out, 0, "update empty stdout empty");
	test_expect_capture_count(&g.err, 0, "update empty stderr empty");
	test_check(g.call_count == 0, "update empty no installers", "");
	env_end();

	/* Missing resolved tag reported as failure. */
	env_start_manifest(old_manifest);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "");
	result = fun_dependency_update(&g.config, 1, argv, g.ops);
	test_check(result == 1, "update missing tag exit 1", "");
	test_expect_capture(&g.err, 0, "Error: gh: invalid resolved pin",
						"update missing tag diagnostic");
	test_expect_file_text("work/fun.ini", old_manifest,
						  "update missing tag line unchanged");
	env_end();
}

static void test_update_named(void)
{
	const char *gh_manifest =
		"name = Demo\n"
		"mylib = github://owner/repo@v1.0.0#sha256=" DIGEST_OLD "\n";
	const char *argv[] = { "update", "mylib", "v1.2.3" };
	env_start_manifest(gh_manifest);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v1.2.3");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	int result = fun_dependency_update(&g.config, 3, argv, g.ops);
	test_check(result == 0, "named github tag update exit 0", "");
	test_expect_capture(
		&g.out, 0,
		"Updated mylib = github://owner/repo@v1.2.3#sha256=" DIGEST_NEW,
		"named github tag stdout");
	test_expect_file_text(
		"work/fun.ini",
		"name = Demo\nmylib = github://owner/repo@v1.2.3#sha256=" DIGEST_NEW
		"\n",
		"named github tag manifest");
	test_expect_file_text("work/vendor/mylib/.fun-installed",
						  "github://owner/repo@v1.2.3#sha256=" DIGEST_NEW,
						  "named github tag marker");
	test_check(g.call_count == 1 &&
				   test_streq(g.call_specs[0], "github://owner/repo@v1.2.3"),
			   "named github tag candidate spec", "");
	env_end();

	/* Named latest. */
	const char *latest_argv[] = { "update", "mylib", "latest" };
	env_start_manifest(gh_manifest);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v2.0.0");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	result = fun_dependency_update(&g.config, 3, latest_argv, g.ops);
	test_check(result == 0, "named github latest exit 0", "");
	test_expect_capture(
		&g.out, 0,
		"Updated mylib = github://owner/repo@v2.0.0#sha256=" DIGEST_NEW,
		"named github latest stdout");
	test_expect_file_text(
		"work/fun.ini",
		"name = Demo\nmylib = github://owner/repo@v2.0.0#sha256=" DIGEST_NEW
		"\n",
		"named github latest manifest");
	test_expect_file_text("work/vendor/mylib/.fun-installed",
						  "github://owner/repo@v2.0.0#sha256=" DIGEST_NEW,
						  "named github latest marker");
	env_end();

	/* Named uppercase and lowercase 40-hex commit refs. */
	const char *upper_argv[] = { "update", "mylib", COMMIT_UPPER };
	env_start_manifest(gh_manifest);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_ALT);
	result = fun_dependency_update(&g.config, 3, upper_argv, g.ops);
	test_check(result == 0, "named github uppercase commit exit 0", "");
	char commit_pinned[512];
	test_copy_text(commit_pinned, sizeof(commit_pinned),
				   "github://owner/repo@");
	test_append_text(commit_pinned, sizeof(commit_pinned), COMMIT_UPPER_LOWER);
	test_append_text(commit_pinned, sizeof(commit_pinned), "#sha256=");
	test_append_text(commit_pinned, sizeof(commit_pinned), DIGEST_ALT);
	char commit_stdout[700];
	test_copy_text(commit_stdout, sizeof(commit_stdout), "Updated mylib = ");
	test_append_text(commit_stdout, sizeof(commit_stdout), commit_pinned);
	test_expect_capture(&g.out, 0, commit_stdout,
						"named github uppercase commit stdout");
	char commit_manifest[1024];
	test_copy_text(commit_manifest, sizeof(commit_manifest),
				   "name = Demo\nmylib = ");
	test_append_text(commit_manifest, sizeof(commit_manifest), commit_pinned);
	test_append_text(commit_manifest, sizeof(commit_manifest), "\n");
	test_expect_file_text("work/fun.ini", commit_manifest,
						  "named uppercase commit manifest lowercase");
	test_expect_file_text("work/vendor/mylib/.fun-installed", commit_pinned,
						  "named uppercase commit marker lowercase");
	env_end();

	const char *lower_argv[] = { "update", "mylib", COMMIT_UPPER_LOWER };
	env_start_manifest(gh_manifest);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_ALT);
	result = fun_dependency_update(&g.config, 3, lower_argv, g.ops);
	test_check(result == 0, "named github lowercase commit exit 0", "");
	test_expect_capture(&g.out, 0, commit_stdout,
						"named github lowercase commit stdout");
	test_expect_file_text("work/fun.ini", commit_manifest,
						  "named lowercase commit manifest");
	env_end();

	/* Named git re-pin. */
	const char *git_manifest = "name = Demo\n"
							   "lib = https://host/org/lib.git@" COMMIT_OLD
							   "\n";
	const char *git_argv[] = { "update", "lib", "main" };
	env_start_manifest(git_manifest);
	test_copy_text(g.def.commit, sizeof(g.def.commit), COMMIT_NEW);
	result = fun_dependency_update(&g.config, 3, git_argv, g.ops);
	test_check(result == 0, "named git re-pin exit 0", "");
	test_expect_capture(&g.out, 0,
						"Updated lib = https://host/org/lib.git@" COMMIT_NEW,
						"named git re-pin stdout");
	test_expect_file_text(
		"work/fun.ini",
		"name = Demo\nlib = https://host/org/lib.git@" COMMIT_NEW "\n",
		"named git manifest");
	test_expect_file_text("work/vendor/lib/.fun-installed",
						  "https://host/org/lib.git@" COMMIT_NEW,
						  "named git marker");
	test_check(g.call_count == 1 &&
				   test_streq(g.call_specs[0], "https://host/org/lib.git@main"),
			   "named git candidate spec", "");
	env_end();

	/* Reference containing '#' rejected before install. */
	char hash_ref[256];
	test_copy_text(hash_ref, sizeof(hash_ref), "v1#sha256=");
	test_append_text(hash_ref, sizeof(hash_ref), DIGEST_NEW);
	const char *hash_argv[] = { "update", "mylib", hash_ref };
	env_start_manifest(gh_manifest);
	result = fun_dependency_update(&g.config, 3, hash_argv, g.ops);
	test_check(result == 1, "named hash ref exit 1", "");
	test_expect_capture(
		&g.err, 0,
		"Error: invalid dependency specification: Dependency specification "
		"reference format is invalid",
		"named hash ref diagnostic");
	test_check(g.call_count == 0, "named hash ref no installers", "");
	test_expect_file_text("work/fun.ini", gh_manifest,
						  "named hash ref manifest unchanged");
	env_end();

	/* File dependency cannot be re-pinned. */
	const char *file_manifest = "name = Demo\nshared = file://work/shared\n";
	const char *file_argv[] = { "update", "shared", "v1" };
	env_start_manifest(file_manifest);
	result = fun_dependency_update(&g.config, 3, file_argv, g.ops);
	test_check(result == 1, "named file reject exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: cannot re-pin file dependency 'shared'",
						"named file reject diagnostic");
	test_check(g.call_count == 0, "named file reject no installers", "");
	test_expect_file_text("work/fun.ini", file_manifest,
						  "named file reject manifest unchanged");
	env_end();

	/* Invalid references rejected before install. */
	const char *bad_refs[] = { "", "bad..ref", "latest" };
	env_start_manifest(gh_manifest);
	for (size_t i = 0; i < 2; i++) {
		const char *bad_argv[] = { "update", "mylib", bad_refs[i] };
		result = fun_dependency_update(&g.config, 3, bad_argv, g.ops);
		test_check(result == 1, "named invalid ref exit 1", "");
		test_expect_capture_contains(
			&g.err, "Error: invalid dependency specification: ",
			"named invalid ref diagnostic");
		test_check(g.call_count == 0, "named invalid ref no installers", "");
		test_expect_file_text("work/fun.ini", gh_manifest,
							  "named invalid ref manifest unchanged");
		g.err.count = 0;
	}
	char overlong[300];
	for (size_t i = 0; i < 256; i++)
		overlong[i] = 'a';
	overlong[256] = '\0';
	const char *overlong_argv[] = { "update", "mylib", overlong };
	result = fun_dependency_update(&g.config, 3, overlong_argv, g.ops);
	test_check(result == 1, "named overlong ref exit 1", "");
	test_expect_capture(
		&g.err, 0,
		"Error: invalid dependency specification: Dependency specification "
		"reference exceeds 255 bytes",
		"named overlong ref diagnostic");
	test_check(g.call_count == 0, "named overlong ref no installers", "");
	env_end();

	const char *git_latest_argv[] = { "update", "lib", "latest" };
	env_start_manifest(git_manifest);
	result = fun_dependency_update(&g.config, 3, git_latest_argv, g.ops);
	test_check(result == 1, "named git latest exit 1", "");
	test_expect_capture(
		&g.err, 0,
		"Error: invalid dependency specification: Dependency specification "
		"latest reference is only supported for github://",
		"named git latest diagnostic");
	test_check(g.call_count == 0, "named git latest no installers", "");
	env_end();

	/* Invalid name standalone safe stderr before manifest read. */
	env_start_manifest("broken manifest line\n");
	char bad_name[16];
	test_copy_text(bad_name, sizeof(bad_name), "x");
	bad_name[1] = 1;
	bad_name[2] = 'y';
	bad_name[3] = '\0';
	const char *bad_name_argv[] = { "update", bad_name, "v1" };
	result = fun_dependency_update(&g.config, 3, bad_name_argv, g.ops);
	test_check(result == 1, "named invalid name exit 1", "");
	test_expect_capture(&g.err, 0, "Error: Manifest dependency name is invalid",
						"named invalid name fixed stderr");
	test_expect_capture_absent(&g.err, bad_name,
							   "named invalid name no raw echo");
	test_check(g.call_count == 0, "named invalid name no installers", "");
	env_end();

	/* Missing, setting, invalid manifest targets. */
	env_start_manifest("name = Demo\n");
	const char *missing_argv[] = { "update", "ghost", "v1" };
	result = fun_dependency_update(&g.config, 3, missing_argv, g.ops);
	test_check(result == 1, "named missing exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: dependency 'ghost' is not in the manifest",
						"named missing diagnostic");
	env_end();

	env_start_manifest("name = Demo\n");
	const char *setting_argv[] = { "update", "name", "v1" };
	result = fun_dependency_update(&g.config, 3, setting_argv, g.ops);
	test_check(result == 1, "named setting exit 1", "");
	test_expect_capture(
		&g.err, 0,
		"Error: Dependency name conflicts with a known project setting: name",
		"named setting diagnostic");
	env_end();

	env_start_manifest("broken manifest line\n");
	const char *valid_named_argv[] = { "update", "mylib", "v1.2.3" };
	result = fun_dependency_update(&g.config, 3, valid_named_argv, g.ops);
	test_check(result == 1, "named invalid manifest exit 1", "");
	test_expect_capture(&g.err, 0,
						"fun.ini:1: Manifest contains a malformed line",
						"named invalid manifest diagnostic");
	env_end();

	/* Named verification, marker, manifest failure states. */
	env_start_manifest(gh_manifest);
	test_check(test_platform_make_dirs("work/vendor/mylib") == TEST_STATUS_OK,
			   "create named old vendor", "");
	test_write_text("work/vendor/mylib/payload.txt", "old");
	test_write_text("work/vendor/mylib/.fun-installed",
					"github://owner/repo@v1.0.0#sha256=" DIGEST_OLD);
	(void)test_add_rule("mylib", 1, FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v1.2.3");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	result = fun_dependency_update(&g.config, 3, valid_named_argv, g.ops);
	test_check(result == 1, "named verification failure exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: mylib: GitHub dependency digest mismatch",
						"named verification failure diagnostic");
	test_expect_file_text("work/fun.ini", gh_manifest,
						  "named verification failure line unchanged");
	test_expect_file_text("work/vendor/mylib/payload.txt", "old",
						  "named verification failure old vendor preserved");
	test_expect_file_text("work/vendor/mylib/.fun-installed",
						  "github://owner/repo@v1.0.0#sha256=" DIGEST_OLD,
						  "named verification failure old marker preserved");
	env_end();

	env_start_manifest(gh_manifest);
	test_check(test_platform_make_dirs("work/vendor/mylib/.fun-installed") ==
				   TEST_STATUS_OK,
			   "create named marker failure dir", "");
	result = fun_dependency_update(&g.config, 3, valid_named_argv, g.ops);
	test_check(result == 1, "named marker failure exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: mylib: Package marker file operation failed",
						"named marker failure diagnostic");
	test_expect_file_text("work/fun.ini", gh_manifest,
						  "named marker failure line unchanged");
	test_expect_file_text("work/vendor/mylib/payload.txt", "new",
						  "named marker failure new verified tree present");
	env_end();

	env_start_manifest(gh_manifest);
	FakeRule *named_scan = test_add_rule("mylib", 0, 0);
	test_copy_text(named_scan->tag, sizeof(named_scan->tag), "v1.2.3");
	test_copy_text(named_scan->digest, sizeof(named_scan->digest), DIGEST_NEW);
	named_scan->arm_scan_fail = 1;
	result = fun_dependency_update(&g.config, 3, valid_named_argv, g.ops);
	test_check(result == 1, "named manifest failure exit 1", "");
	test_expect_capture(
		&g.err, 0, "fun.ini: Manifest read failed in the configuration library",
		"named manifest failure diagnostic");
	test_expect_file_text("work/fun.ini", gh_manifest,
						  "named manifest failure old line byte-identical");
	test_expect_file_text("work/vendor/mylib/.fun-installed",
						  "github://owner/repo@v1.2.3#sha256=" DIGEST_NEW,
						  "named manifest failure marker updated");
	env_end();

	/* Named update post-replacement manifest close failure. */
	for (int mode = 1; mode <= 2; mode++) {
		env_start_manifest(gh_manifest);
		test_copy_text(g.def.tag, sizeof(g.def.tag), "v1.2.3");
		test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
		StringResult opened = fun_config_get_string(&g.config, "mylib");
		test_check(fun_error_is_ok(opened.error) && opened.value != NULL,
				   "open lazy stream for named update close failure",
				   "getter failed");
		fun_config_test_set_close_failure(mode, 1, ERROR_RESULT_FILE_IO_FAILED);
		result = fun_dependency_update(&g.config, 3, valid_named_argv, g.ops);
		test_check(result == 1, "named close failure exit 1", "");
		test_expect_capture(
			&g.err, 0,
			"fun.ini: Manifest write failed in the configuration library",
			"named close failure diagnostic");
		test_expect_capture_count(&g.out, 0,
								  "named close failure stdout empty");
		test_expect_file_text(
			"work/fun.ini",
			"name = Demo\nmylib = github://owner/repo@v1.2.3#sha256=" DIGEST_NEW
			"\n",
			"named close failure complete updated line on disk");
		test_expect_file_text("work/vendor/mylib/.fun-installed",
							  "github://owner/repo@v1.2.3#sha256=" DIGEST_NEW,
							  "named close failure marker updated");
		env_end();
	}
}

/* ---------------------------------------------------------------------
 * Init helper and cmd_init tests
 * --------------------------------------------------------------------- */

#define INIT_PINNED \
	"github://nebojsa-simic/fundamental@v0.3.1#sha256=" DIGEST_NEW

static void test_build_init_manifest(char *out, size_t cap, const char *cpu)
{
	test_copy_text(out, cap,
				   "name = my-project\n"
				   "version = 0.1.0\n"
				   "description = My fundamental CLI app\n"
				   "entry = src/main.c\n"
				   "output = app.exe\n"
				   "standard = -nostdlib\n"
				   "flags = -fno-builtin -fno-exceptions\n"
				   "cpu = ");
	test_append_text(out, cap, cpu);
	test_append_text(out, cap,
					 "\n\n; dependencies\nfundamental = " INIT_PINNED "\n");
}

static void test_init_helper_begin(void)
{
	env_begin();
	test_check(test_platform_make_dirs("work/exe") == TEST_STATUS_OK,
			   "create init exe dir", "");
	test_check(test_platform_make_dirs("work/cwd") == TEST_STATUS_OK,
			   "create init cwd dir", "");
	env_init_config("work/exe", 0, NULL);
	test_check(test_platform_set_cwd("work/cwd") == TEST_STATUS_OK,
			   "enter init cwd", "");
	env_set_vendor("vendor");
}

static void test_init_helper_end(void)
{
	test_restore_base_cwd();
	env_end();
}

static void test_init_settings_and_render(void)
{
	FunManifestSettings settings;
	fun_dependency_init_settings("avx2", &settings);
	test_check(test_streq(settings.name, "my-project") &&
				   test_streq(settings.version, "0.1.0") &&
				   test_streq(settings.description, "My fundamental CLI app") &&
				   test_streq(settings.entry, "src/main.c") &&
				   test_streq(settings.output, "app.exe") &&
				   test_streq(settings.standard, "-nostdlib") &&
				   test_streq(settings.flags, "-fno-builtin -fno-exceptions") &&
				   test_streq(settings.cpu, "avx2"),
			   "init settings fields with configured cpu", "");
	fun_dependency_init_settings(NULL, &settings);
	test_check(test_streq(settings.cpu, "avx512"), "init settings default cpu",
			   "");
	FunManifestDependencySpec dependency = { "fundamental", INIT_PINNED };
	FunManifestDiagnostic diagnostic;
	char manifest[2048];
	size_t length = 0;
	fun_dependency_init_settings("avx2", &settings);
	FunManifestError error = fun_manifest_render(&settings, &dependency, 1,
												 manifest, sizeof(manifest),
												 &length, &diagnostic);
	test_check(error == FUN_MANIFEST_OK, "init settings render succeeds", "");
	char expected[2048];
	test_build_init_manifest(expected, sizeof(expected), "avx2");
	test_check(test_streq(manifest, expected),
			   "init settings render cpu avx2 flat manifest", manifest);
}

static void test_init_project_helper(void)
{
	/* Success path with differing exe_dir and cwd. */
	test_init_helper_begin();
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.3.1");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	g.def.fundamental_tree = 1;
	FunManifestSettings settings;
	fun_dependency_init_settings("avx2", &settings);
	int result = fun_dependency_init_project(&g.config, g.ops, &settings);
	test_check(result == 0, "init_project success exit 0", "");
	test_expect_capture(&g.out, 0, "Installed fundamental v0.3.1",
						"init_project stdout line");
	test_expect_capture_count(&g.out, 1, "init_project stdout count");
	test_expect_capture_count(&g.err, 0, "init_project stderr empty");
	char expected[2048];
	test_build_init_manifest(expected, sizeof(expected), "avx2");
	test_expect_file_text("../exe/fun.ini", expected,
						  "init_project manifest at exe dir");
	test_expect_absent("fun.ini",
					   "init_project writes no cwd-relative manifest");
	test_expect_file_text("vendor/fundamental/arch/a.c", "arch\n",
						  "init_project installs arch tree");
	test_expect_file_text("vendor/fundamental/include/h.h", "include\n",
						  "init_project installs include tree");
	test_expect_file_text("vendor/fundamental/src/s.c", "src\n",
						  "init_project installs src tree");
	test_expect_file_text("vendor/fundamental/.fun-installed", INIT_PINNED,
						  "init_project marker matches pinned fundamental");
	test_expect_file_text("vendor/fundamental/VERSION", "v0.3.1\n",
						  "init_project writes fundamental VERSION");
	test_init_helper_end();

	/* Existing legacy manifest replaced only on success. */
	const char *legacy = "[dependencies]\nfundamental = local\n";
	test_init_helper_begin();
	test_write_text("../exe/fun.ini", legacy);
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.3.1");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	g.def.fundamental_tree = 1;
	result = fun_dependency_init_project(&g.config, g.ops, &settings);
	test_check(result == 0, "init_project legacy replaced exit 0", "");
	test_expect_file_text("../exe/fun.ini", expected,
						  "init_project replaces legacy manifest on success");
	test_init_helper_end();

	/* Install failure preserves sentinel and creates none when absent. */
	test_init_helper_begin();
	test_write_text("../exe/fun.ini", "SENTINEL\n");
	(void)test_add_rule("fundamental", 1, FUN_PACKAGE_GITHUB_ERR_NETWORK);
	result = fun_dependency_init_project(&g.config, g.ops, &settings);
	test_check(result == 1, "init_project install failure exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: fundamental: GitHub dependency network request "
						"failed",
						"init_project install failure stderr");
	test_expect_capture_count(&g.out, 0,
							  "init_project install failure stdout empty");
	test_expect_file_text("../exe/fun.ini", "SENTINEL\n",
						  "init_project install failure sentinel identical");
	test_init_helper_end();

	test_init_helper_begin();
	(void)test_add_rule("fundamental", 1, FUN_PACKAGE_GITHUB_ERR_NETWORK);
	result = fun_dependency_init_project(&g.config, g.ops, &settings);
	test_check(result == 1, "init_project install failure absent exit 1", "");
	test_expect_absent("../exe/fun.ini",
					   "init_project install failure creates no manifest");
	test_init_helper_end();

	/* Marker failure preserves sentinel and creates none when absent. */
	test_init_helper_begin();
	test_write_text("../exe/fun.ini", "SENTINEL\n");
	test_check(test_platform_make_dirs("vendor/fundamental/.fun-installed") ==
				   TEST_STATUS_OK,
			   "create init marker failure dir", "");
	result = fun_dependency_init_project(&g.config, g.ops, &settings);
	test_check(result == 1, "init_project marker failure exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: fundamental: Package marker file operation "
						"failed",
						"init_project marker failure stderr");
	test_expect_capture_count(&g.out, 0,
							  "init_project marker failure stdout empty");
	test_expect_file_text("../exe/fun.ini", "SENTINEL\n",
						  "init_project marker failure sentinel identical");
	test_init_helper_end();

	test_init_helper_begin();
	test_check(test_platform_make_dirs("vendor/fundamental/.fun-installed") ==
				   TEST_STATUS_OK,
			   "create absent init marker failure dir", "");
	result = fun_dependency_init_project(&g.config, g.ops, &settings);
	test_check(result == 1, "init_project marker failure absent exit 1", "");
	test_expect_absent("../exe/fun.ini",
					   "init_project marker failure creates no manifest");
	test_init_helper_end();

	/* Render failure preserves sentinel and creates none when absent. */
	test_init_helper_begin();
	test_write_text("../exe/fun.ini", "SENTINEL\n");
	FunManifestSettings bad_settings;
	fun_dependency_init_settings("avx2", &bad_settings);
	bad_settings.cpu = " avx2";
	result = fun_dependency_init_project(&g.config, g.ops, &bad_settings);
	test_check(result == 1, "init_project render failure exit 1", "");
	test_expect_capture(&g.err, 0,
						"Error: Manifest setting value cannot be stored in "
						"fun.ini",
						"init_project render failure stderr");
	test_expect_capture_count(&g.out, 0,
							  "init_project render failure stdout empty");
	test_expect_file_text("../exe/fun.ini", "SENTINEL\n",
						  "init_project render failure sentinel identical");
	test_init_helper_end();

	test_init_helper_begin();
	bad_settings.cpu = " avx2";
	result = fun_dependency_init_project(&g.config, g.ops, &bad_settings);
	test_check(result == 1, "init_project render failure absent exit 1", "");
	test_expect_absent("../exe/fun.ini",
					   "init_project render failure creates no manifest");
	test_init_helper_end();

	/* Missing or malformed fundamental pin data. */
	for (int pin_case = 0; pin_case < 3; pin_case++) {
		test_init_helper_begin();
		test_write_text("../exe/fun.ini", "SENTINEL\n");
		g.def.fundamental_tree = 1;
		if (pin_case == 0) {
			g.def.tag[0] = '\0';
			test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
		} else if (pin_case == 1) {
			test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.3.1");
			test_copy_text(g.def.digest, sizeof(g.def.digest), "bad");
		} else {
			test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.3.1");
			test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_UPPER);
		}
		result = fun_dependency_init_project(&g.config, g.ops, &settings);
		test_check(result == 1, "init_project invalid pin exit 1", "");
		test_expect_capture(&g.err, 0,
							"Error: fundamental: invalid resolved pin",
							"init_project invalid pin stderr");
		test_expect_capture_count(&g.out, 0,
								  "init_project invalid pin stdout empty");
		test_expect_file_text("../exe/fun.ini", "SENTINEL\n",
							  "init_project invalid pin sentinel identical");
		test_expect_absent("vendor/fundamental/.fun-installed",
						   "init_project invalid pin writes no marker");
		test_init_helper_end();
	}

	/* Write failure: missing manifest parent. */
	test_init_helper_begin();
	test_check(test_platform_remove_tree("../exe") == TEST_STATUS_OK,
			   "remove exe parent for write failure", "");
	result = fun_dependency_init_project(&g.config, g.ops, &settings);
	test_check(result == 1, "init_project write failure exit 1", "");
	test_expect_capture(&g.err, 0, "Error: failed to write fun.ini",
						"init_project write failure stderr");
	test_expect_capture_count(&g.out, 0,
							  "init_project write failure stdout empty");
	test_init_helper_end();

	/* Init then no-arg update advances fundamental. */
	test_init_helper_begin();
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.3.1");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	g.def.fundamental_tree = 1;
	result = fun_dependency_init_project(&g.config, g.ops, &settings);
	test_check(result == 0, "init before update exit 0", "");
	g.out.count = 0;
	g.err.count = 0;
	g.rule_count = 0;
	g.call_count = 0;
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.4.0");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_ALT);
	const char *update_argv[] = { "update" };
	result = fun_dependency_update(&g.config, 1, update_argv, g.ops);
	test_check(result == 0, "init then update exit 0", "");
	test_expect_capture(
		&g.out, 0,
		"Updated fundamental = "
		"github://nebojsa-simic/fundamental@v0.4.0#sha256=" DIGEST_ALT,
		"init then update stdout refreshed line");
	/* Replace fundamental pinned part with new pin. */
	char new_pinned[512];
	test_copy_text(new_pinned, sizeof(new_pinned),
				   "github://nebojsa-simic/fundamental@v0.4.0#sha256=");
	test_append_text(new_pinned, sizeof(new_pinned), DIGEST_ALT);
	char expected_updated[2048];
	test_copy_text(expected_updated, sizeof(expected_updated),
				   "name = my-project\n"
				   "version = 0.1.0\n"
				   "description = My fundamental CLI app\n"
				   "entry = src/main.c\n"
				   "output = app.exe\n"
				   "standard = -nostdlib\n"
				   "flags = -fno-builtin -fno-exceptions\n"
				   "cpu = avx2\n\n; dependencies\nfundamental = ");
	test_append_text(expected_updated, sizeof(expected_updated), new_pinned);
	test_append_text(expected_updated, sizeof(expected_updated), "\n");
	test_expect_file_text("../exe/fun.ini", expected_updated,
						  "init then update manifest advanced");
	test_expect_file_text("vendor/fundamental/.fun-installed", new_pinned,
						  "init then update marker advanced");
	test_expect_file_text("vendor/fundamental/VERSION", "v0.4.0\n",
						  "init then update VERSION advanced");
	test_init_helper_end();
}

static void test_init_project_unresolved_config(void)
{
	test_restore_base_cwd();
	env_begin();
	FunConfigInitOps unresolved_ops = { 0 };
	unresolved_ops.get_exe_dir = test_unresolved_exe_dir;
	unresolved_ops.cli_parse = test_cli_parse;
	AsyncResult init =
		fun_config_init_with_ops(&g.config, "fun", 0, NULL, unresolved_ops);
	test_check(init.status == ASYNC_COMPLETED, "init unresolved helper config",
			   "config init failed");
	g.active = init.status == ASYNC_COMPLETED ? 1 : 0;
	FunManifestSettings settings;
	fun_dependency_init_settings("avx2", &settings);
	int result = fun_dependency_init_project(&g.config, g.ops, &settings);
	test_check(result == 1, "init_project unresolved path exit 1", "");
	test_expect_capture(&g.err, 0, "Error: cannot resolve fun.ini path",
						"init_project unresolved path stderr");
	test_expect_capture_count(&g.out, 0,
							  "init_project unresolved path stdout empty");
	test_check(g.call_count == 0, "init_project unresolved path no installer",
			   "");
	test_expect_absent("work/fun.ini",
					   "init_project unresolved path no manifest");
	env_end();
}

static void test_cmd_init_direct(void)
{
	/* Success with --config:cpu=avx2 through cli_parse wrapper. */
	test_restore_base_cwd();
	env_begin();
	test_check(test_platform_make_dirs("work/exe") == TEST_STATUS_OK,
			   "create direct init exe dir", "");
	test_check(test_platform_make_dirs("work/cwd") == TEST_STATUS_OK,
			   "create direct init cwd dir", "");
	const char *cli_args[] = { "fun", "--config:cpu=avx2" };
	env_init_config("work/exe", 2, cli_args);
	test_check(test_platform_set_cwd("work/cwd") == TEST_STATUS_OK,
			   "enter direct init cwd", "");
	env_set_vendor("vendor");
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.3.1");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	g.def.fundamental_tree = 1;
	int result = cmd_init_execute_with_config(&g.config, g.ops);
	test_check(result == 0, "cmd_init direct success exit 0", "");
	test_check(g_init_chmod_cleanup_calls == 1 &&
				   g_init_chmod_cleanup_mode == 0,
			   "cmd_init chmod success cleans process state", "");
	test_restore_base_cwd();
	test_expect_capture_contains(&g.out, "Installed fundamental v0.3.1",
								 "cmd_init stdout installed line");
	size_t installed_index =
		test_capture_index(&g.out, "Installed fundamental v0.3.1");
	size_t banner_index =
		test_capture_index(&g.out, "Project initialized successfully!");
	size_t next_index = test_capture_index(&g.out, "Next steps:");
	test_check(installed_index != (size_t)-1 && banner_index != (size_t)-1 &&
				   next_index != (size_t)-1 && installed_index < banner_index &&
				   banner_index < next_index,
			   "cmd_init stdout order installed then banner then next", "");
	test_expect_capture_count(&g.err, 0, "cmd_init success stderr empty");
	char expected[2048];
	test_build_init_manifest(expected, sizeof(expected), "avx2");
	test_expect_file_text("work/exe/fun.ini", expected,
						  "cmd_init writes manifest at exe dir");
	test_expect_absent("work/cwd/fun.ini",
					   "cmd_init writes no manifest at cwd");
	test_expect_exists("work/cwd/src/main.c",
					   "cmd_init scaffolds source in cwd");
	test_expect_exists("work/cwd/build-windows-amd64.bat",
					   "cmd_init scaffolds windows build script in cwd");
	test_expect_exists("work/cwd/build-linux-amd64.sh",
					   "cmd_init scaffolds linux build script in cwd");
	test_expect_exists("work/cwd/README.md",
					   "cmd_init scaffolds README in cwd");
	test_expect_exists("work/cwd/.opencode/skills/fundamental-expert/SKILL.md",
					   "cmd_init scaffolds skill in cwd");
	test_expect_capture_contains(&g.out,
								 ".\\build\\my-project-windows-amd64.exe",
								 "cmd_init next steps windows path");
	test_expect_capture_contains(&g.out, "./build/my-project-linux-amd64",
								 "cmd_init next steps linux path");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "setlocal DisableDelayedExpansion",
							  "scaffold windows disables delayed expansion");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "set \"FUN_VERSION=%%B\"",
							  "scaffold windows captures raw version value");
	test_expect_file_contains(
		"work/cwd/build-windows-amd64.bat",
		"set /p \"FUN_FUNDAMENTAL_VERSION=\" < "
		"\"vendor\\fundamental\\VERSION\"",
		"scaffold windows captures raw fundamental version line");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "call :sanitize_version FUN_VERSION 1",
							  "scaffold windows sanitizes fun version");
	test_expect_file_contains(
		"work/cwd/build-windows-amd64.bat",
		"call :sanitize_version FUN_FUNDAMENTAL_VERSION 0",
		"scaffold windows sanitizes fundamental version");
	test_expect_file_contains(
		"work/cwd/build-windows-amd64.bat",
		":sanitize_version\r\nsetlocal EnableDelayedExpansion",
		"scaffold windows sanitizer localizes delayed expansion");
	test_expect_file_contains(
		"work/cwd/build-windows-amd64.bat",
		"set \"FUN_VERSION_ALLOWED=ABCDEFGHIJKLMNOPQRSTUVWXYZ"
		"abcdefghijklmnopqrstuvwxyz0123456789._+/-\"",
		"scaffold windows version allowlist");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  ":sanitize_version",
							  "scaffold windows sanitizer subroutine");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  ":sv_trim_leading",
							  "scaffold windows trims surrounding whitespace");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "if \"%~2\"==\"1\"",
							  "scaffold windows quote stripping is opt-in");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat", ":sv_invalid",
							  "scaffold windows invalid version fallback");
	test_expect_file_contains(
		"work/cwd/build-windows-amd64.bat",
		"gcc --std=c17 -Os -nostdlib -fno-builtin -fno-exceptions "
		"-fno-unwind-tables -e mainCRTStartup -mconsole",
		"scaffold windows link flags");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "-DFUN_VERSION_STRING=\\\"%FUN_VERSION%\\\"",
							  "scaffold windows version define");
	test_expect_file_contains(
		"work/cwd/build-windows-amd64.bat",
		"-DFUN_FUNDAMENTAL_VERSION_STRING=\\\"%FUN_FUNDAMENTAL_VERSION%\\\"",
		"scaffold windows fundamental version define");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "src/commands/cmd_version.c",
							  "scaffold windows compiles cmd_version");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "src/commands/cmd_help.c",
							  "scaffold windows compiles cmd_help");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "vendor/fundamental/src/console/console.c",
							  "scaffold windows fundamental console source");
	test_expect_file_contains(
		"work/cwd/build-windows-amd64.bat",
		"vendor/fundamental/arch/startup/windows-amd64/windows.c",
		"scaffold windows startup source");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "vendor/fundamental/arch/math/avx2/vector.c",
							  "scaffold windows avx2 source");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "vendor/fundamental/arch/math/avx512/vector.c",
							  "scaffold windows avx512 source");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "build/math_vendor_fundamental_avx2_vector.o",
							  "scaffold windows avx2 object");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "build/math_vendor_fundamental_avx512_vector.o",
							  "scaffold windows avx512 object");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "-lkernel32 -lws2_32 -ladvapi32 -lgcc -o "
							  "build/my-project-windows-amd64.exe",
							  "scaffold windows link libs and output");
	test_expect_file_contains("work/cwd/build-windows-amd64.bat",
							  "if errorlevel 1 exit /b 1",
							  "scaffold windows fail-fast checks");
	test_expect_file_contains(
		"work/cwd/build-windows-amd64.bat",
		"ECHO Build complete: build/my-project-windows-amd64.exe",
		"scaffold windows completion line");
	test_expect_file_contains("work/cwd/build-linux-amd64.sh", "#!/bin/bash",
							  "scaffold linux shebang");
	test_expect_file_contains("work/cwd/build-linux-amd64.sh", "set -e",
							  "scaffold linux set -e");
	test_expect_file_contains(
		"work/cwd/build-linux-amd64.sh",
		"case \"$FUN_VERSION\" in ''|*[!A-Za-z0-9._+/-]*) "
		"FUN_VERSION=\"unknown\" ;; esac",
		"scaffold linux sanitizes fun version");
	test_expect_file_contains(
		"work/cwd/build-linux-amd64.sh",
		"case \"$FUN_FUNDAMENTAL_VERSION\" in ''|*[!A-Za-z0-9._+/-]*) "
		"FUN_FUNDAMENTAL_VERSION=\"unknown\" ;; esac",
		"scaffold linux sanitizes fundamental version");
	test_expect_file_contains("work/cwd/build-linux-amd64.sh",
							  "if [ \"${#FUN_VERSION}\" -gt 255 ]; then",
							  "scaffold linux fun version length bound");
	test_expect_file_contains(
		"work/cwd/build-linux-amd64.sh",
		"if [ \"${#FUN_FUNDAMENTAL_VERSION}\" -gt 255 ]; then",
		"scaffold linux fundamental version length bound");
	test_expect_file_contains(
		"work/cwd/build-linux-amd64.sh",
		"gcc --std=c17 -Os -nostdlib -ffreestanding -fno-builtin "
		"-fno-exceptions -fno-unwind-tables",
		"scaffold linux freestanding flags");
	test_expect_file_contains("work/cwd/build-linux-amd64.sh",
							  "-DFUN_VERSION_STRING=\\\"$FUN_VERSION\\\"",
							  "scaffold linux version define");
	test_expect_file_contains(
		"work/cwd/build-linux-amd64.sh",
		"-DFUN_FUNDAMENTAL_VERSION_STRING=\\\"$FUN_FUNDAMENTAL_VERSION\\\"",
		"scaffold linux fundamental version define");
	test_expect_file_contains("work/cwd/build-linux-amd64.sh",
							  "src/commands/cmd_version.c",
							  "scaffold linux compiles cmd_version");
	test_expect_file_contains(
		"work/cwd/build-linux-amd64.sh",
		"vendor/fundamental/arch/startup/linux-amd64/linux.c",
		"scaffold linux startup source");
	test_expect_file_contains("work/cwd/build-linux-amd64.sh",
							  "vendor/fundamental/src/console/console.c",
							  "scaffold linux fundamental console source");
	test_expect_file_contains("work/cwd/build-linux-amd64.sh",
							  "vendor/fundamental/arch/math/avx512/vector.c",
							  "scaffold linux avx512 source");
	test_expect_file_contains("work/cwd/build-linux-amd64.sh",
							  "-o build/my-project-linux-amd64",
							  "scaffold linux output path");
	test_expect_file_contains(
		"work/cwd/build-linux-amd64.sh",
		"echo Build complete: build/my-project-linux-amd64",
		"scaffold linux completion line");
	test_expect_file_not_contains("work/cwd/build-windows-amd64.bat",
								  "build/app-",
								  "scaffold windows no stale app name");
	test_expect_file_not_contains("work/cwd/build-linux-amd64.sh", "build/app-",
								  "scaffold linux no stale app name");
	int linux_executable = 0;
	TestStatus exec_status = test_platform_is_executable(
		"work/cwd/build-linux-amd64.sh", &linux_executable);
	test_check(exec_status == TEST_STATUS_OK && linux_executable,
			   "cmd_init linux scaffold script executable", "");
	test_expect_file_text("work/cwd/vendor/fundamental/.fun-installed",
						  INIT_PINNED,
						  "cmd_init marker matches pinned fundamental");
	test_expect_file_text("work/cwd/vendor/fundamental/VERSION", "v0.3.1\n",
						  "cmd_init writes fundamental VERSION");
	test_expect_file_text("work/cwd/vendor/fundamental/src/s.c", "src\n",
						  "cmd_init installs filtered fundamental tree");
	env_end();

	/* Unresolved manifest path fails before install/manifest. */
	test_restore_base_cwd();
	env_begin();
	test_check(test_platform_make_dirs("work/cwd") == TEST_STATUS_OK,
			   "create unresolved init cwd", "");
	test_platform_set_cwd("work/cwd");
	FunConfigInitOps unresolved_ops = { 0 };
	unresolved_ops.get_exe_dir = test_unresolved_exe_dir;
	unresolved_ops.cli_parse = test_cli_parse;
	AsyncResult init =
		fun_config_init_with_ops(&g.config, "fun", 0, NULL, unresolved_ops);
	test_check(init.status == ASYNC_COMPLETED, "init unresolved config", "");
	g.active = init.status == ASYNC_COMPLETED ? 1 : 0;
	env_set_vendor("vendor");
	result = cmd_init_execute_with_config(&g.config, g.ops);
	test_check(result == 1, "cmd_init unresolved path exit 1", "");
	test_expect_capture(&g.err, 0, "Error: cannot resolve fun.ini path",
						"cmd_init unresolved path stderr");
	test_expect_capture_count(&g.out, 0, "cmd_init unresolved stdout empty");
	test_check(g.call_count == 0, "cmd_init unresolved no installer", "");
	test_expect_absent("work/cwd/fun.ini", "cmd_init unresolved no manifest");
	test_restore_base_cwd();
	env_end();
}

static void test_cmd_init_failures(void)
{
	/* Invalid CPU with absent and pre-existing sentinel manifest. */
	for (int with_sentinel = 0; with_sentinel < 2; with_sentinel++) {
		test_restore_base_cwd();
		env_begin();
		test_check(test_platform_make_dirs("work/exe") == TEST_STATUS_OK,
				   "create invalid cpu exe dir", "");
		test_check(test_platform_make_dirs("work/cwd") == TEST_STATUS_OK,
				   "create invalid cpu cwd dir", "");
		if (with_sentinel)
			test_write_text("work/exe/fun.ini", "SENTINEL\n");
		const char *cli_args[] = { "fun", "--config:cpu=bogus" };
		env_init_config("work/exe", 2, cli_args);
		test_check(test_platform_set_cwd("work/cwd") == TEST_STATUS_OK,
				   "enter invalid cpu cwd", "");
		env_set_vendor("vendor");
		int result = cmd_init_execute_with_config(&g.config, g.ops);
		test_restore_base_cwd();
		test_check(result == 1, "cmd_init invalid cpu exit 1", "");
		test_expect_capture(
			&g.err, 0,
			"Error: invalid --config:cpu value (expected scalar, avx2, or "
			"avx512)",
			"cmd_init invalid cpu stderr");
		test_expect_capture_absent(&g.out, "Project initialized successfully",
								   "cmd_init invalid cpu no banner");
		test_check(g.call_count == 0, "cmd_init invalid cpu no installer", "");
		if (with_sentinel)
			test_expect_file_text("work/exe/fun.ini", "SENTINEL\n",
								  "cmd_init invalid cpu sentinel untouched");
		else
			test_expect_absent("work/exe/fun.ini",
							   "cmd_init invalid cpu creates no manifest");
		env_end();
	}

	/* Install/marker failures leave sentinel and create none when absent. */
	for (int failure_kind = 0; failure_kind < 2; failure_kind++) {
		for (int with_sentinel = 0; with_sentinel < 2; with_sentinel++) {
			test_restore_base_cwd();
			env_begin();
			test_check(test_platform_make_dirs("work/exe") == TEST_STATUS_OK,
					   "create failure exe dir", "");
			test_check(test_platform_make_dirs("work/cwd") == TEST_STATUS_OK,
					   "create failure cwd dir", "");
			if (with_sentinel)
				test_write_text("work/exe/fun.ini", "SENTINEL\n");
			env_init_config("work/exe", 0, NULL);
			test_check(test_platform_set_cwd("work/cwd") == TEST_STATUS_OK,
					   "enter failure cwd", "");
			env_set_vendor("vendor");
			test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.3.1");
			test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
			if (failure_kind == 0)
				(void)test_add_rule("fundamental", 1,
									FUN_PACKAGE_GITHUB_ERR_NETWORK);
			else
				test_check(test_platform_make_dirs(
							   "vendor/fundamental/.fun-installed") ==
							   TEST_STATUS_OK,
						   "create cmd_init marker failure dir", "");
			int result = cmd_init_execute_with_config(&g.config, g.ops);
			test_restore_base_cwd();
			test_check(result == 1, "cmd_init failure exit 1", "");
			test_expect_capture_absent(&g.out, "Installed fundamental",
									   "cmd_init failure no installed line");
			test_expect_capture_absent(&g.out,
									   "Project initialized successfully",
									   "cmd_init failure no completion banner");
			test_expect_capture_absent(
				&g.out, "Next steps:", "cmd_init failure no next steps");
			if (with_sentinel)
				test_expect_file_text(
					"work/exe/fun.ini", "SENTINEL\n",
					"cmd_init failure sentinel byte-identical");
			else
				test_expect_absent("work/exe/fun.ini",
								   "cmd_init failure creates no manifest");
			env_end();
		}
	}
}

static void test_cmd_init_chmod_failures(void)
{
	for (int mode = 1; mode <= 2; mode++) {
		for (int with_sentinel = 0; with_sentinel < 2; with_sentinel++) {
			test_restore_base_cwd();
			env_begin();
			test_check(test_platform_make_dirs("work/exe") == TEST_STATUS_OK,
					   "create chmod failure exe dir", "");
			test_check(test_platform_make_dirs("work/cwd") == TEST_STATUS_OK,
					   "create chmod failure cwd dir", "");
			if (with_sentinel)
				test_write_text("work/exe/fun.ini", "SENTINEL\n");
			env_init_config("work/exe", 0, NULL);
			test_check(test_platform_set_cwd("work/cwd") == TEST_STATUS_OK,
					   "enter chmod failure cwd", "");
			env_set_vendor("vendor");
			g_init_chmod_failure_mode = mode;
			g_init_chmod_cleanup_calls = 0;
			g_init_chmod_cleanup_mode = -1;
			int result = cmd_init_execute_with_config(&g.config, g.ops);
			test_restore_base_cwd();
			test_check(result == 1, "cmd_init chmod failure exit 1", "");
			test_check(g_init_chmod_cleanup_calls == 1 &&
						   g_init_chmod_cleanup_mode == mode,
					   mode == 1 ?
						   "cmd_init chmod spawn failure cleans process state" :
						   "cmd_init chmod non-zero exit cleans process state",
					   "process cleanup seam not called with injected mode");
			test_expect_capture(
				&g.err, 0,
				"Error: failed to make build-linux-amd64.sh executable",
				"cmd_init chmod failure stderr");
			test_expect_capture_absent(&g.out, "Installed fundamental",
									   "cmd_init chmod failure no installed");
			test_expect_capture_absent(&g.out,
									   "Project initialized successfully",
									   "cmd_init chmod failure no banner");
			test_expect_capture_absent(
				&g.out, "Next steps:", "cmd_init chmod failure no next steps");
			test_check(g.call_count == 0, "cmd_init chmod failure no installer",
					   "");
			test_expect_absent("work/cwd/vendor",
							   "cmd_init chmod failure creates no vendor");
			if (with_sentinel)
				test_expect_file_text(
					"work/exe/fun.ini", "SENTINEL\n",
					"cmd_init chmod failure sentinel identical");
			else
				test_expect_absent(
					"work/exe/fun.ini",
					"cmd_init chmod failure creates no manifest");
			env_end();
		}
	}
}

static void test_cmd_build_failure_reporting(void)
{
	test_restore_base_cwd();
	env_begin();
	test_check(test_platform_make_dirs("work/cwd/src") == TEST_STATUS_OK,
			   "create build failure project dir", "");
	test_write_text("work/cwd/src/main.c",
					"int mainCRTStartup(void){return 0;}\n"
					"void _start(void){}\n");
	test_write_text("work/cwd/fun.ini", "name = my-project\n"
										"version = 0.1.0\n"
										"description = My fundamental CLI app\n"
										"entry = src/main.c\n"
										"output = app.exe\n"
										"standard = -nostdlib\n"
										"flags = -fno-builtin -fno-exceptions\n"
										"cpu = avx512\n\n"
										"; dependencies\n");
	test_check(test_platform_set_cwd("work/cwd") == TEST_STATUS_OK,
			   "enter build failure project", "");
	g_build_capture_enabled = 1;
	const int expected_codes[2] = { 7, 42 };
	for (int i = 0; i < 2; i++) {
		int code = expected_codes[i];
		g.out.count = 0;
		g_build_override = 1;
		g_build_override_value.status = BUILD_EXEC_FAILED;
		g_build_override_value.exit_code = code;
		g_build_override_value.error_message = (String) "";
		int result = cmd_build_execute(0, NULL);
		test_check(result == code, "cmd_build failure returns exact code", "");
		char expected[64];
		test_copy_text(expected, sizeof(expected),
					   "Build failed with exit code: ");
		char number[32];
		test_uint_to_text((unsigned int)code, number);
		test_append_text(expected, sizeof(expected), number);
		test_expect_capture(&g.out, 0, expected,
							"cmd_build failure exact message");
		test_expect_capture_count(&g.out, 1,
								  "cmd_build failure single message line");
		test_expect_capture_absent(&g.out, "{code}",
								   "cmd_build failure no literal placeholder");
	}
	g.out.count = 0;
	g_build_override = 1;
	g_build_override_value.status = BUILD_EXEC_SUCCESS;
	g_build_override_value.exit_code = 0;
	g_build_override_value.error_message = (String) "";
	int success = cmd_build_execute(0, NULL);
	test_check(success == 0, "cmd_build success returns 0", "");
	test_expect_capture_count(&g.out, 0,
							  "cmd_build success prints no failure message");
	g_build_override = 0;
	g_build_capture_enabled = 0;
	test_restore_base_cwd();
	env_end();
}

static void test_cmd_init_write_failures(void)
{
	/* Resolved-manifest-parent-missing always runs. */
	test_restore_base_cwd();
	env_begin();
	test_check(test_platform_make_dirs("work/cwd") == TEST_STATUS_OK,
			   "create write failure cwd", "");
	env_init_config("work/exe", 0, NULL);
	test_check(test_platform_set_cwd("work/cwd") == TEST_STATUS_OK,
			   "enter write failure cwd", "");
	env_set_vendor("vendor");
	test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.3.1");
	test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
	g.def.fundamental_tree = 1;
	int result = cmd_init_execute_with_config(&g.config, g.ops);
	test_restore_base_cwd();
	test_check(result == 1, "cmd_init parent-missing write exit 1", "");
	test_expect_capture(&g.err, 0, "Error: failed to write fun.ini",
						"cmd_init parent-missing stderr");
	test_expect_capture_absent(&g.out, "Installed fundamental",
							   "cmd_init parent-missing no installed");
	test_expect_capture_absent(&g.out, "Project initialized successfully",
							   "cmd_init parent-missing no banner");
	test_expect_capture_absent(
		&g.out, "Next steps:", "cmd_init parent-missing no next steps");
	env_end();

	/* Pre-existing sentinel made unwritable (capability-checked). */
	test_restore_base_cwd();
	env_begin();
	test_check(test_platform_make_dirs("work/exe") == TEST_STATUS_OK,
			   "create readonly exe dir", "");
	test_check(test_platform_make_dirs("work/cwd") == TEST_STATUS_OK,
			   "create readonly cwd dir", "");
	test_write_text("work/exe/fun.ini", "SENTINEL\n");
	env_init_config("work/exe", 0, NULL);
	TestStatus readonly_status =
		test_platform_make_file_readonly("work/exe/fun.ini");
	if (readonly_status == TEST_STATUS_FAIL) {
		test_check(0, "make sentinel readonly helper", "helper failed");
		test_restore_base_cwd();
		env_end();
	} else if (readonly_status == TEST_STATUS_SKIP) {
		test_check(1, "read-only sentinel sub-case skipped", "");
		(void)test_platform_restore_file_writable("work/exe/fun.ini");
		test_restore_base_cwd();
		env_end();
	} else {
		test_check(test_platform_set_cwd("work/cwd") == TEST_STATUS_OK,
				   "enter readonly cwd", "");
		env_set_vendor("vendor");
		test_copy_text(g.def.tag, sizeof(g.def.tag), "v0.3.1");
		test_copy_text(g.def.digest, sizeof(g.def.digest), DIGEST_NEW);
		g.def.fundamental_tree = 1;
		result = cmd_init_execute_with_config(&g.config, g.ops);
		test_restore_base_cwd();
		test_check(result == 1, "cmd_init readonly write exit 1", "");
		test_expect_capture(&g.err, 0, "Error: failed to write fun.ini",
							"cmd_init readonly stderr");
		test_expect_capture_absent(&g.out, "Installed fundamental",
								   "cmd_init readonly no installed");
		test_expect_capture_absent(&g.out, "Project initialized successfully",
								   "cmd_init readonly no banner");
		test_expect_capture_absent(
			&g.out, "Next steps:", "cmd_init readonly no next steps");
		test_check(test_platform_restore_file_writable("work/exe/fun.ini") ==
					   TEST_STATUS_OK,
				   "restore sentinel writability", "restore failed");
		env_end();
	}
}

static bool test_unresolved_exe_dir(char *out_dir, size_t buf_size,
									void *context)
{
	(void)out_dir;
	(void)buf_size;
	(void)context;
	return false;
}

/* ---------------------------------------------------------------------
 * Entry point
 * --------------------------------------------------------------------- */

int test_main(void)
{
	fun_console_write_line("Running dependency-commands tests:");
	test_check(test_platform_get_cwd(g_base_cwd, sizeof(g_base_cwd)) ==
				   TEST_STATUS_OK,
			   "get initial cwd", "get_cwd failed");
	test_marker();
	test_add_file_real_fixture();
	test_add_pinned_kinds();
	test_add_preflight_rejections();
	test_add_failures();
	test_long_tags_and_pin_validation();
	test_named_update_pin_failures();
	test_install_multi_and_identity();
	test_install_failure_aggregation();
	test_install_64_order();
	test_remove_paths();
	test_remove_line_write_failure();
	test_list_rows_and_warnings();
	test_long_dependency_names();
	test_missing_manifest_commands();
	test_update_no_args();
	test_update_named();
	test_init_settings_and_render();
	test_init_project_helper();
	test_init_project_unresolved_config();
	test_cmd_init_direct();
	test_cmd_init_failures();
	test_cmd_init_chmod_failures();
	test_cmd_init_write_failures();
	test_cmd_build_failure_reporting();
	test_restore_base_cwd();
	test_check(test_platform_cleanup_work() == TEST_STATUS_OK,
			   "cleanup work dir", "cleanup failed");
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
		fun_console_write_line("All dependency-commands tests passed!");
		return 0;
	}
	fun_console_write_line("dependency-commands tests FAILED");
	return 1;
}
