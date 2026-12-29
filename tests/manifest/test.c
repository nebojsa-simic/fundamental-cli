/* Dependency manifest tests - unified test runner using fundamental */
#include "package/manifest.h"

#include "config/configInternal.h"
#include "fundamental/console/console.h"
#include "fundamental/error/error.h"
#include "fundamental/memory/memory.h"
#include "fundamental/string/string.h"
#include "platform.h"

#define TEST_MAX_RECORDS 16

static int g_checks = 0;
static int g_failures = 0;

static const char *const DIGEST_LOWER =
	"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
static const char *const DIGEST_UPPER =
	"0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";

static int g_between_passes_mode = 0;

void fun_manifest_test_between_passes(void)
{
	if (g_between_passes_mode == 1)
		fun_config_test_fail_scan_setup(1, ERROR_RESULT_FILE_IO_FAILED);
	else if (g_between_passes_mode == 2)
		fun_config_test_fail_scan_read(1, ERROR_RESULT_FILE_IO_FAILED);
	else if (g_between_passes_mode == 3)
		fun_config_test_fail_scan_close(1, ERROR_RESULT_FILE_IO_FAILED);
}

/* ---------------------------------------------------------------------
 * Test reporting and small assertion helpers
 * --------------------------------------------------------------------- */

static void test_write_int(int value)
{
	char digits[32];
	voidResult converted =
		fun_string_from_int(value, 10, digits, sizeof(digits));
	if (fun_error_is_ok(converted.error))
		fun_console_write(digits);
}

static void test_fail(const char *label, const char *reason)
{
	fun_console_write("FAIL: ");
	fun_console_write(label);
	if (reason != NULL && reason[0] != '\0') {
		fun_console_write(" - ");
		fun_console_write(reason);
	}
	fun_console_write_line("");
}

static void test_check(int condition, const char *label, const char *reason)
{
	g_checks++;
	if (!condition) {
		g_failures++;
		test_fail(label, reason);
	}
}

static size_t test_len(const char *text)
{
	return (size_t)fun_string_length(text);
}

static int test_streq(const char *left, const char *right)
{
	if (left == NULL || right == NULL)
		return left == right;
	return fun_string_compare(left, right) == 0;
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

/* Uses the fundamental memory primitives (fill operates on heap blocks on
 * Windows), never a local libc-style shim. */
static int test_fill_bytes(void *destination, size_t count, unsigned char byte)
{
	if (count == 0)
		return 1;
	MemoryResult allocated = fun_memory_allocate(count);
	if (fun_error_is_error(allocated.error))
		return 0;
	uint64_t repeated = (uint64_t)byte * 0x0101010101010101ULL;
	voidResult filled = fun_memory_fill(allocated.value, count, repeated);
	voidResult copied = fun_memory_copy(allocated.value, destination, count);
	Memory memory = allocated.value;
	(void)fun_memory_free(&memory);
	return fun_error_is_ok(filled.error) && fun_error_is_ok(copied.error);
}

static int test_buffer_is_byte(const void *buffer, size_t size,
							   unsigned char byte)
{
	if (size == 0)
		return 1;
	unsigned char reference[64];
	size_t chunk = sizeof(reference);
	if (!test_fill_bytes(reference, chunk, byte))
		return 0;
	const unsigned char *bytes = (const unsigned char *)buffer;
	size_t offset = 0;
	while (offset < size) {
		size_t amount = size - offset;
		if (amount > chunk)
			amount = chunk;
		if (!test_bytes_eq(bytes + offset, reference, amount))
			return 0;
		offset += amount;
	}
	return 1;
}

static int test_text_contains_byte(const char *text, unsigned char byte)
{
	char needle[2];
	needle[0] = (char)byte;
	needle[1] = '\0';
	return fun_string_index_of(text, needle, 0) >= 0;
}

static void test_expect_file_equals(const char *label, const void *expected,
									size_t length)
{
	int equal = 0;
	TestStatus status = test_platform_file_equals_bytes(
		TEST_MANIFEST_PATH, expected, length, &equal);
	test_check(status == TEST_STATUS_OK && equal, label,
			   "manifest bytes differ");
}

static void test_expect_file_text(const char *label, const char *expected)
{
	test_expect_file_equals(label, expected, test_len(expected));
}

static void test_expect_file_read_back(const char *label, const void *expected,
									   size_t length)
{
	char buffer[4096];
	size_t size = 0;
	TestStatus status = test_platform_read_file(TEST_MANIFEST_PATH, buffer,
												sizeof(buffer), &size);
	test_check(status == TEST_STATUS_OK && size == length &&
				   test_bytes_eq(buffer, expected, size),
			   label, "read-back bytes differ");
}

static void test_expect_absent(const char *label)
{
	int exists = 1;
	TestStatus status = test_platform_file_exists(TEST_MANIFEST_PATH, &exists);
	test_check(status == TEST_STATUS_OK && !exists, label,
			   "manifest should be absent");
}

static void test_expect_directory(const char *label)
{
	int is_directory = 0;
	TestStatus status =
		test_platform_is_directory(TEST_MANIFEST_PATH, &is_directory);
	test_check(status == TEST_STATUS_OK && is_directory, label,
			   "manifest target should remain a directory");
}

static void test_expect_error(FunManifestError actual,
							  FunManifestError expected, const char *label)
{
	test_check(actual == expected, label, "unexpected result code");
}

/* ---------------------------------------------------------------------
 * Diagnostic assertions
 * --------------------------------------------------------------------- */

static void test_expect_diag_plain(const char *label,
								   const FunManifestDiagnostic *diagnostic,
								   FunManifestError expected_error)
{
	test_check(diagnostic->error == expected_error, label,
			   "diagnostic error mismatch");
	test_check(diagnostic->line == 0, label, "diagnostic line should be 0");
	test_check(diagnostic->spec_error == FUN_DEP_SPEC_OK, label,
			   "diagnostic spec_error should be OK");
	test_check(!diagnostic->has_key && diagnostic->key_length == 0, label,
			   "diagnostic key should be absent");
	test_check(!diagnostic->has_value && diagnostic->value_length == 0, label,
			   "diagnostic value should be absent");
}

static void test_expect_diag_name(const char *label,
								  const FunManifestDiagnostic *diagnostic,
								  FunManifestError expected_error, size_t line,
								  const char *expected_key,
								  size_t expected_key_length)
{
	test_check(diagnostic->error == expected_error, label,
			   "diagnostic error mismatch");
	test_check(diagnostic->line == line, label, "diagnostic line mismatch");
	test_check(diagnostic->spec_error == FUN_DEP_SPEC_OK, label,
			   "diagnostic spec_error should be OK");
	test_check(diagnostic->has_key, label, "diagnostic key should be present");
	test_check(diagnostic->key_length == expected_key_length, label,
			   "diagnostic key length mismatch");
	test_check(test_bytes_eq(diagnostic->key, expected_key,
							 expected_key_length) &&
				   diagnostic->key[expected_key_length] == '\0',
			   label, "diagnostic key bytes mismatch");
	test_check(!diagnostic->has_value && diagnostic->value_length == 0, label,
			   "diagnostic value should be absent");
}

/* ---------------------------------------------------------------------
 * Fixture helpers
 * --------------------------------------------------------------------- */

typedef struct {
	Config config;
	int active;
} TestFixture;

typedef struct {
	int delivered;
	int count;
	int setting_spec_checked;
	int setting_spec_zeroed;
	size_t lines[TEST_MAX_RECORDS];
	FunManifestEntryKind kinds[TEST_MAX_RECORDS];
	char keys[TEST_MAX_RECORDS][FUN_MANIFEST_KEY_MAX + 1];
	size_t key_lengths[TEST_MAX_RECORDS];
} TestEntryLog;

static int test_spec_is_zeroed(const FunDepSpec *spec)
{
	if (spec->scheme != 0 || spec->transport != 0 || spec->source != NULL ||
		spec->source_length != 0 || spec->ref != NULL ||
		spec->ref_length != 0 || spec->has_ref != 0 || spec->has_digest != 0)
		return 0;
	for (size_t i = 0; i < sizeof(spec->digest); i++) {
		if (spec->digest[i] != '\0')
			return 0;
	}
	return 1;
}

static void test_log_entry(const FunManifestEntry *entry, void *context)
{
	TestEntryLog *log = (TestEntryLog *)context;
	log->delivered++;
	if (log->count >= TEST_MAX_RECORDS)
		return;
	int index = log->count++;
	log->lines[index] = entry->line;
	log->kinds[index] = entry->kind;
	if (entry->kind == FUN_MANIFEST_ENTRY_SETTING) {
		log->setting_spec_checked++;
		if (test_spec_is_zeroed(&entry->spec))
			log->setting_spec_zeroed++;
	}
	size_t key_length = test_len(entry->key);
	log->key_lengths[index] = key_length;
	(void)fun_string_copy(entry->key, log->keys[index],
						  sizeof(log->keys[index]));
}

static void fixture_destroy(TestFixture *fixture)
{
	if (!fixture->active)
		return;
	(void)fun_config_destroy(&fixture->config);
	fixture->active = 0;
}

static int fixture_init(TestFixture *fixture)
{
	FunConfigInitOps ops = { 0 };
	ops.get_exe_dir = test_platform_get_exe_dir;
	AsyncResult result =
		fun_config_init_with_ops(&fixture->config, "fun", 0, NULL, ops);
	if (result.status != ASYNC_COMPLETED)
		return 0;
	fixture->active = 1;
	return 1;
}

static void case_reset_seams(void)
{
	fun_config_test_reset_ini_seams();
	g_between_passes_mode = 0;
}

static void case_reset_bytes(TestFixture *fixture, const void *content,
							 size_t length)
{
	fixture_destroy(fixture);
	case_reset_seams();
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare scratch work directory", "platform prepare failed");
	if (content != NULL)
		test_check(test_platform_write_file(TEST_MANIFEST_PATH, content,
											length) == TEST_STATUS_OK,
				   "write scratch manifest", "platform write failed");
	test_check(fixture_init(fixture), "init config fixture",
			   "config init failed");
}

static void case_reset_text(TestFixture *fixture, const char *content)
{
	if (content == NULL)
		case_reset_bytes(fixture, NULL, 0);
	else
		case_reset_bytes(fixture, content, test_len(content));
}

static void case_reset_directory(TestFixture *fixture)
{
	fixture_destroy(fixture);
	case_reset_seams();
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare directory target work directory",
			   "platform prepare failed");
	test_check(test_platform_make_dir(TEST_MANIFEST_PATH) == TEST_STATUS_OK,
			   "create directory manifest target", "mkdir failed");
	test_check(fixture_init(fixture), "init config for directory target",
			   "config init failed");
}

static void case_end(TestFixture *fixture)
{
	fixture_destroy(fixture);
	case_reset_seams();
	(void)test_platform_cleanup_work();
}

/* ---------------------------------------------------------------------
 * Task 1.1: settings, messages, initial settings helpers
 * --------------------------------------------------------------------- */

static void test_setting_keys(void)
{
	static const char *const expected[FUN_MANIFEST_SETTING_COUNT] = {
		"name",	  "version",  "description", "entry",
		"output", "standard", "flags",		 "cpu",
	};
	int all_match = 1;
	for (size_t i = 0; i < (size_t)FUN_MANIFEST_SETTING_COUNT; i++) {
		const char *key = fun_manifest_setting_key(i);
		if (key == NULL || !test_streq(key, expected[i]))
			all_match = 0;
		if (!fun_manifest_is_setting(expected[i]))
			all_match = 0;
	}
	test_check(all_match, "setting keys in documented order",
			   "settings order or membership mismatch");
	test_check(fun_manifest_setting_key(FUN_MANIFEST_SETTING_COUNT) == NULL,
			   "setting key past end is NULL", "expected NULL past end");
	test_check(fun_manifest_setting_key(1000) == NULL,
			   "setting key far past end is NULL", "expected NULL");
	test_check(!fun_manifest_is_setting(NULL), "is_setting(NULL) returns 0",
			   "NULL key accepted");
	test_check(!fun_manifest_is_setting("Name"),
			   "is_setting is case-sensitive for Name", "wrong case accepted");
	test_check(!fun_manifest_is_setting("unknown"),
			   "unknown key is not setting", "unknown key accepted");
}

static void test_error_messages(void)
{
	int all_valid = 1;
	for (int i = FUN_MANIFEST_OK; i <= FUN_MANIFEST_ERR_BUFFER_TOO_SMALL; i++) {
		const char *message = fun_manifest_error_message((FunManifestError)i);
		if (message == NULL || message[0] == '\0') {
			all_valid = 0;
			continue;
		}
		for (int j = FUN_MANIFEST_OK; j < i; j++) {
			const char *other = fun_manifest_error_message((FunManifestError)j);
			if (other != NULL && test_streq(message, other))
				all_valid = 0;
		}
	}
	test_check(all_valid, "manifest error messages distinct",
			   "message missing, empty, or duplicated");
	const char *fallback = fun_manifest_error_message((FunManifestError)999);
	test_check(fallback != NULL && fallback[0] != '\0',
			   "manifest error message fallback", "fallback empty");
}

/* ---------------------------------------------------------------------
 * Task 1.3 fixture smoke
 * --------------------------------------------------------------------- */

static void test_fixture_smoke(void)
{
	TestFixture fixture = { 0 };
	case_reset_text(&fixture, NULL);
	FunManifestDiagnostic diagnostic;
	FunManifestDiagnostic *d = &diagnostic;
	*d = (FunManifestDiagnostic){ 0 };
	TestEntryLog log = { 0 };
	FunManifestError error =
		fun_manifest_read(&fixture.config, test_log_entry, &log, d);
	test_expect_error(error, FUN_MANIFEST_OK, "missing manifest read");
	test_check(log.delivered == 0, "missing manifest zero entries",
			   "unexpected callbacks");
	test_check(d->error == FUN_MANIFEST_OK, "missing manifest diag cleared",
			   "diagnostic not cleared");
	case_end(&fixture);
}

/* ---------------------------------------------------------------------
 * Task 2.1: structural validation
 * --------------------------------------------------------------------- */

static void test_expect_structural(const char *label, const char *content,
								   FunManifestError expected_error,
								   size_t expected_line,
								   const char *expected_key, int expect_key)
{
	TestFixture fixture = { 0 };
	case_reset_text(&fixture, content);
	FunManifestDiagnostic diagnostic;
	TestEntryLog log = { 0 };
	FunManifestError error =
		fun_manifest_read(&fixture.config, test_log_entry, &log, &diagnostic);
	test_check(error == expected_error, label, "result code mismatch");
	test_check(diagnostic.error == expected_error, label,
			   "diagnostic error mismatch");
	test_check(diagnostic.line == expected_line, label,
			   "diagnostic line mismatch");
	test_check(diagnostic.spec_error == FUN_DEP_SPEC_OK, label,
			   "diagnostic spec_error should be OK");
	test_check(!diagnostic.has_value && diagnostic.value_length == 0, label,
			   "diagnostic value should be absent");
	if (expect_key) {
		size_t key_length = expected_key != NULL ? test_len(expected_key) : 0;
		test_check(diagnostic.has_key && diagnostic.key_length == key_length &&
					   test_bytes_eq(diagnostic.key, expected_key,
									 key_length) &&
					   diagnostic.key[key_length] == '\0',
				   label, "diagnostic key mismatch");
	} else {
		test_check(!diagnostic.has_key && diagnostic.key_length == 0, label,
				   "diagnostic key should be absent");
	}
	test_check(log.delivered == 0, label,
			   "no entries should be visited on structural failure");
	case_end(&fixture);
}

static void test_structural_validation(void)
{
	test_expect_structural("duplicate key reports later line",
						   "a = https://x/y\n"
						   "b = github://owner/repo@v1\n"
						   "c = file://../c\n"
						   "a = https://x/z\n",
						   FUN_MANIFEST_ERR_DUPLICATE_KEY, 4, "a", 1);

	test_expect_structural("malformed line rejected",
						   "; comment\n\nbad line here\n",
						   FUN_MANIFEST_ERR_MALFORMED_LINE, 3, NULL, 0);
	test_expect_structural("dependencies section header rejected",
						   "[dependencies]\nfundamental = local\n",
						   FUN_MANIFEST_ERR_MALFORMED_LINE, 1, NULL, 0);
	test_expect_structural("build section header rejected",
						   "[build]\nname = Demo\n",
						   FUN_MANIFEST_ERR_MALFORMED_LINE, 1, NULL, 0);
	test_expect_structural("empty key rejected", "; comment\n= https://x/y\n",
						   FUN_MANIFEST_ERR_EMPTY_KEY, 2, NULL, 0);

	{
		char line[600];
		const char *suffix = " = https://x/y\n";
		size_t key_length = 257;
		size_t suffix_length = test_len(suffix);
		(void)test_fill_bytes(line, key_length, (unsigned char)'k');
		(void)fun_memory_copy((void *)suffix, line + key_length, suffix_length);
		TestFixture fixture = { 0 };
		case_reset_bytes(&fixture, line, key_length + suffix_length);
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_KEY_TOO_LONG,
				   "overlong key rejected", "expected KEY_TOO_LONG");
		test_check(diagnostic.line == 1 && !diagnostic.has_key &&
					   diagnostic.key_length == 0,
				   "overlong key diagnostic", "expected line 1 no key");
		test_check(log.delivered == 0, "overlong key no entries",
				   "unexpected callback");
		case_end(&fixture);
	}

	{
		char line[2100];
		const char *prefix = "dep = ";
		size_t prefix_length = test_len(prefix);
		size_t value_length = 2049;
		(void)fun_memory_copy((void *)prefix, line, prefix_length);
		(void)test_fill_bytes(line + prefix_length, value_length,
							  (unsigned char)'v');
		line[prefix_length + value_length] = '\n';
		TestFixture fixture = { 0 };
		case_reset_bytes(&fixture, line, prefix_length + value_length + 1);
		FunManifestDiagnostic diagnostic;
		FunManifestError error =
			fun_manifest_read(&fixture.config, NULL, NULL, &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_VALUE_TOO_LONG,
				   "overlong value rejected", "expected VALUE_TOO_LONG");
		test_check(diagnostic.line == 1 && !diagnostic.has_value &&
					   diagnostic.value_length == 0,
				   "overlong value diagnostic", "expected line 1 no value");
		case_end(&fixture);
	}

	{
		char line[2400];
		const char *base = "dep = https://example.com/x";
		size_t base_length = test_len(base);
		size_t target = 2371;
		(void)fun_memory_copy((void *)base, line, base_length);
		(void)test_fill_bytes(line + base_length, target - base_length,
							  (unsigned char)' ');
		line[target] = '\n';
		TestFixture fixture = { 0 };
		case_reset_bytes(&fixture, line, target + 1);
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_check(error == FUN_MANIFEST_OK,
				   "line at 2371 non-leading bytes accepted", "expected OK");
		test_check(log.delivered == 1 && log.lines[0] == 1 &&
					   log.kinds[0] == FUN_MANIFEST_ENTRY_DEPENDENCY &&
					   test_streq(log.keys[0], "dep"),
				   "line cap boundary entry", "expected dep at line 1");
		case_end(&fixture);
	}

	{
		char line[2400];
		const char *base = "dep = https://example.com/x";
		size_t base_length = test_len(base);
		size_t target = 2372;
		(void)fun_memory_copy((void *)base, line, base_length);
		(void)test_fill_bytes(line + base_length, target - base_length,
							  (unsigned char)' ');
		line[target] = '\n';
		TestFixture fixture = { 0 };
		case_reset_bytes(&fixture, line, target + 1);
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_LINE_TOO_LONG,
				   "line at 2372 non-leading bytes rejected",
				   "expected LINE_TOO_LONG");
		test_check(diagnostic.line == 1 && !diagnostic.has_key &&
					   !diagnostic.has_value,
				   "line too long diagnostic",
				   "expected line 1 without key/value");
		test_check(log.delivered == 0, "line too long no entries",
				   "unexpected callback");
		case_end(&fixture);
	}

	test_expect_structural("structural issue precedes classification",
						   "fundamental = local\nbroken line\n",
						   FUN_MANIFEST_ERR_MALFORMED_LINE, 2, NULL, 0);

	{
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, "; comment\n# comment\n\n  \t \n"
								  "name = Demo\n"
								  "dep = github://owner/repo@v1\n");
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_check(error == FUN_MANIFEST_OK, "blank and comment lines accepted",
				   "expected OK");
		test_check(log.delivered == 2 && log.lines[0] == 5 && log.lines[1] == 6,
				   "blank/comment lines produce no entries",
				   "unexpected entry lines");
		test_check(diagnostic.error == FUN_MANIFEST_OK &&
					   diagnostic.line == 0 && !diagnostic.has_key &&
					   !diagnostic.has_value,
				   "valid read diagnostic cleared", "diagnostic not cleared");
		case_end(&fixture);
	}
}

static void arm_scan_seam(int seam)
{
	if (seam == 0)
		fun_config_test_fail_scan_setup(1, ERROR_RESULT_FILE_IO_FAILED);
	else if (seam == 1)
		fun_config_test_fail_scan_read(1, ERROR_RESULT_FILE_IO_FAILED);
	else
		fun_config_test_fail_scan_close(1, ERROR_RESULT_FILE_IO_FAILED);
}

static void test_scanner_error_mapping(void)
{
	static const char *const valid_manifest =
		"name = Demo\ndep = github://owner/repo@v1\n";
	static const char *const seams[3] = { "setup", "read", "close" };
	for (int seam = 0; seam < 3; seam++) {
		TestFixture fixture = { 0 };
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };

		case_reset_text(&fixture, valid_manifest);
		arm_scan_seam(seam);
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_READ,
						  "structural scan seam maps CONFIG_READ");
		test_expect_diag_plain("structural read error diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_CONFIG_READ);
		test_check(log.delivered == 0, "structural read error no entries",
				   "callbacks visited");
		test_expect_file_text("structural read error file unchanged",
							  valid_manifest);
		case_end(&fixture);

		case_reset_text(&fixture, valid_manifest);
		arm_scan_seam(seam);
		error = fun_manifest_add_dependency(&fixture.config, "newdep",
											"https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_READ,
						  "structural edit validation seam maps CONFIG_READ");
		test_expect_diag_plain("structural edit error diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_CONFIG_READ);
		test_expect_file_text("structural edit error file unchanged",
							  valid_manifest);
		case_end(&fixture);

		case_reset_text(&fixture, valid_manifest);
		arm_scan_seam(seam);
		error = fun_manifest_update_dependency(
			&fixture.config, "dep", "https://host/new@v2", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_READ,
						  "structural update validation seam maps CONFIG_READ");
		test_expect_diag_plain("structural update error diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_CONFIG_READ);
		test_expect_file_text("structural update error file unchanged",
							  valid_manifest);
		case_end(&fixture);

		case_reset_text(&fixture, valid_manifest);
		arm_scan_seam(seam);
		error =
			fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_READ,
						  "structural remove validation seam maps CONFIG_READ");
		test_expect_diag_plain("structural remove error diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_CONFIG_READ);
		test_expect_file_text("structural remove error file unchanged",
							  valid_manifest);
		case_end(&fixture);

		case_reset_text(&fixture, valid_manifest);
		g_between_passes_mode = seam + 1;
		TestEntryLog class_log = { 0 };
		error = fun_manifest_read(&fixture.config, test_log_entry, &class_log,
								  &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_READ,
						  "classification scan seam maps CONFIG_READ");
		test_expect_diag_plain("classification read error diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_CONFIG_READ);
		test_check(class_log.delivered == 0,
				   "classification read error no entries", "callbacks visited");
		test_expect_file_text("classification read error file unchanged",
							  valid_manifest);
		case_end(&fixture);

		case_reset_text(&fixture, valid_manifest);
		g_between_passes_mode = seam + 1;
		error = fun_manifest_add_dependency(&fixture.config, "newdep",
											"https://host/repo", &diagnostic);
		test_expect_error(
			error, FUN_MANIFEST_ERR_CONFIG_READ,
			"classification edit validation seam maps CONFIG_READ");
		test_expect_diag_plain("classification edit error diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_CONFIG_READ);
		test_expect_file_text("classification edit error file unchanged",
							  valid_manifest);
		case_end(&fixture);

		case_reset_text(&fixture, valid_manifest);
		g_between_passes_mode = seam + 1;
		error = fun_manifest_update_dependency(
			&fixture.config, "dep", "https://host/new@v2", &diagnostic);
		test_expect_error(
			error, FUN_MANIFEST_ERR_CONFIG_READ,
			"classification update validation seam maps CONFIG_READ");
		test_expect_diag_plain("classification update error diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_CONFIG_READ);
		test_expect_file_text("classification update error file unchanged",
							  valid_manifest);
		case_end(&fixture);

		case_reset_text(&fixture, valid_manifest);
		g_between_passes_mode = seam + 1;
		error =
			fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
		test_expect_error(
			error, FUN_MANIFEST_ERR_CONFIG_READ,
			"classification remove validation seam maps CONFIG_READ");
		test_expect_diag_plain("classification remove error diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_CONFIG_READ);
		test_expect_file_text("classification remove error file unchanged",
							  valid_manifest);
		case_end(&fixture);
		(void)seams;
	}
}

static void test_read_missing_and_directory(void)
{
	TestFixture fixture = { 0 };
	FunManifestDiagnostic diagnostic;
	TestEntryLog log = { 0 };
	case_reset_text(&fixture, NULL);
	FunManifestError error =
		fun_manifest_read(&fixture.config, test_log_entry, &log, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "missing read target is empty");
	test_check(log.delivered == 0, "missing read target zero entries",
			   "unexpected callbacks");
	test_check(diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				   !diagnostic.has_key && !diagnostic.has_value,
			   "missing read diagnostic cleared", "diagnostic populated");
	case_end(&fixture);

	TestEntryLog dir_log = { 0 };
	case_reset_directory(&fixture);
	error = fun_manifest_read(&fixture.config, test_log_entry, &dir_log,
							  &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "directory read target is empty");
	test_check(dir_log.delivered == 0, "directory read target zero entries",
			   "unexpected callbacks");
	test_expect_directory("directory read target unchanged");
	case_end(&fixture);
}

/* ---------------------------------------------------------------------
 * Task 2.2: classification and read enumeration
 * --------------------------------------------------------------------- */

static int test_append_bytes(char *out, size_t cap, size_t *position,
							 const void *data, size_t length)
{
	if (*position + length + 1 > cap)
		return 0;
	if (length > 0)
		(void)fun_memory_copy((void *)data, out + *position, length);
	*position += length;
	out[*position] = '\0';
	return 1;
}

static int test_append_text(char *out, size_t cap, size_t *position,
							const char *text)
{
	return test_append_bytes(out, cap, position, text, test_len(text));
}

static size_t test_build_dep_line(char *out, const char *name,
								  const char *value)
{
	size_t name_length = test_len(name);
	size_t value_length = test_len(value);
	size_t position = 0;
	if (name_length > 0) {
		(void)fun_memory_copy((void *)name, out, name_length);
		position += name_length;
	}
	const char *separator = " = ";
	size_t separator_length = test_len(separator);
	(void)fun_memory_copy((void *)separator, out + position, separator_length);
	position += separator_length;
	if (value_length > 0) {
		(void)fun_memory_copy((void *)value, out + position, value_length);
		position += value_length;
	}
	out[position++] = '\n';
	out[position] = '\0';
	return position;
}

static void test_expect_dep_error(const char *label, const char *content,
								  FunManifestError expected_error,
								  size_t expected_line,
								  const char *expected_key,
								  const char *expected_value,
								  FunDepSpecError expected_spec_error)
{
	TestFixture fixture = { 0 };
	case_reset_text(&fixture, content);
	FunManifestDiagnostic diagnostic;
	TestEntryLog log = { 0 };
	FunManifestError error =
		fun_manifest_read(&fixture.config, test_log_entry, &log, &diagnostic);
	test_check(error == expected_error, label, "result code mismatch");
	test_check(diagnostic.error == expected_error, label,
			   "diagnostic error mismatch");
	test_check(diagnostic.line == expected_line, label,
			   "diagnostic line mismatch");
	test_check(diagnostic.spec_error == expected_spec_error, label,
			   "diagnostic spec_error mismatch");
	size_t key_length = test_len(expected_key);
	size_t value_length = test_len(expected_value);
	test_check(diagnostic.has_key && diagnostic.key_length == key_length &&
				   test_bytes_eq(diagnostic.key, expected_key, key_length) &&
				   diagnostic.key[key_length] == '\0',
			   label, "diagnostic key mismatch");
	test_check(
		diagnostic.has_value && diagnostic.value_length == value_length &&
			test_bytes_eq(diagnostic.value, expected_value, value_length) &&
			diagnostic.value[value_length] == '\0',
		label, "diagnostic value mismatch");
	test_check(log.delivered == 0, label,
			   "no entries should be visited on classification failure");
	case_end(&fixture);
}

typedef struct {
	int delivered;
	int dependency_seen;
	FunManifestEntryKind kind;
	size_t line;
	FunDepSpecScheme scheme;
	FunDepSpecTransport transport;
	char source[128];
	size_t source_length;
	int has_ref;
	char ref[64];
	size_t ref_length;
	int has_digest;
	char digest[65];
	char key[64];
	char value[256];
} TestSpecProbe;

static void test_probe_entry(const FunManifestEntry *entry, void *context)
{
	TestSpecProbe *probe = (TestSpecProbe *)context;
	probe->delivered++;
	if (entry->kind != FUN_MANIFEST_ENTRY_DEPENDENCY)
		return;
	probe->dependency_seen = 1;
	probe->kind = entry->kind;
	probe->line = entry->line;
	probe->scheme = entry->spec.scheme;
	probe->transport = entry->spec.transport;
	probe->source_length = entry->spec.source_length;
	if (entry->spec.source_length < sizeof(probe->source)) {
		(void)fun_memory_copy((void *)entry->spec.source, probe->source,
							  entry->spec.source_length);
		probe->source[entry->spec.source_length] = '\0';
	}
	probe->has_ref = entry->spec.has_ref;
	probe->ref_length = entry->spec.ref_length;
	if (entry->spec.has_ref && entry->spec.ref_length < sizeof(probe->ref)) {
		(void)fun_memory_copy((void *)entry->spec.ref, probe->ref,
							  entry->spec.ref_length);
		probe->ref[entry->spec.ref_length] = '\0';
	}
	probe->has_digest = entry->spec.has_digest;
	if (entry->spec.has_digest) {
		(void)fun_memory_copy((void *)entry->spec.digest, probe->digest, 64);
		probe->digest[64] = '\0';
	}
	(void)fun_string_copy(entry->key, probe->key, sizeof(probe->key));
	(void)fun_string_copy(entry->value, probe->value, sizeof(probe->value));
}

static void test_classification_and_enumeration(void)
{
	{
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo Project\n"
							   "version = 1.2.3\n"
							   "fundamental = github://owner/repo@v1\n"
							   "flags = -O2 -Wall\n"
							   "description = not a spec: local\n"
							   "data = file://../shared\n";
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK, "mixed classification read");
		test_check(log.delivered == 6 && log.lines[0] == 1 &&
					   log.lines[1] == 2 && log.lines[2] == 3 &&
					   log.lines[3] == 4 && log.lines[4] == 5 &&
					   log.lines[5] == 6,
				   "mixed entries visited in physical file order",
				   "entry order or lines mismatch");
		test_check(log.kinds[0] == FUN_MANIFEST_ENTRY_SETTING &&
					   log.kinds[1] == FUN_MANIFEST_ENTRY_SETTING &&
					   log.kinds[2] == FUN_MANIFEST_ENTRY_DEPENDENCY &&
					   log.kinds[3] == FUN_MANIFEST_ENTRY_SETTING &&
					   log.kinds[4] == FUN_MANIFEST_ENTRY_SETTING &&
					   log.kinds[5] == FUN_MANIFEST_ENTRY_DEPENDENCY,
				   "settings and dependencies classified",
				   "entry kind mismatch");
		test_check(test_streq(log.keys[0], "name") &&
					   test_streq(log.keys[2], "fundamental") &&
					   test_streq(log.keys[5], "data"),
				   "entry keys exposed", "key mismatch");
		test_check(diagnostic.error == FUN_MANIFEST_OK,
				   "classification success diagnostic cleared",
				   "diagnostic not cleared");
		case_end(&fixture);
	}

	{
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo Project\n"
							   "version = 1.2.3\n"
							   "description = arbitrary text with spaces\n"
							   "entry = src/main.txt\n"
							   "output = build/out\n"
							   "standard = c99\n"
							   "flags = --not-a-spec\n"
							   "cpu = some-arch\n";
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(
			error, FUN_MANIFEST_OK,
			"all eight settings read classified without spec parsing");
		int all_match = log.delivered == FUN_MANIFEST_SETTING_COUNT;
		for (size_t i = 0; all_match && i < (size_t)FUN_MANIFEST_SETTING_COUNT;
			 i++) {
			if (log.lines[i] != i + 1 ||
				log.kinds[i] != FUN_MANIFEST_ENTRY_SETTING ||
				!test_streq(log.keys[i], fun_manifest_setting_key(i)))
				all_match = 0;
		}
		test_check(all_match,
				   "all eight settings classified in documented order",
				   "setting classification mismatch");
		test_check(log.setting_spec_checked == FUN_MANIFEST_SETTING_COUNT &&
					   log.setting_spec_zeroed == FUN_MANIFEST_SETTING_COUNT,
				   "setting entries expose zeroed spec",
				   "setting spec not zeroed");
		case_end(&fixture);
	}

	{
		TestFixture fixture = { 0 };
		char content[512];
		const char *prefix = "; header\n";
		const char *spec = "github://owner/repo@v1#sha256=";
		size_t position = 0;
		size_t prefix_length = test_len(prefix);
		(void)fun_memory_copy((void *)prefix, content, prefix_length);
		position = prefix_length;
		const char *setting = "name = Demo\n";
		size_t setting_length = test_len(setting);
		(void)fun_memory_copy((void *)setting, content + position,
							  setting_length);
		position += setting_length;
		const char *key_prefix = "fundamental = ";
		size_t key_prefix_length = test_len(key_prefix);
		(void)fun_memory_copy((void *)key_prefix, content + position,
							  key_prefix_length);
		position += key_prefix_length;
		size_t spec_prefix_length = test_len(spec);
		(void)fun_memory_copy((void *)spec, content + position,
							  spec_prefix_length);
		position += spec_prefix_length;
		size_t digest_length = test_len(DIGEST_UPPER);
		(void)fun_memory_copy((void *)DIGEST_UPPER, content + position,
							  digest_length);
		position += digest_length;
		content[position++] = '\n';
		content[position] = '\0';
		case_reset_bytes(&fixture, content, position);
		FunManifestDiagnostic diagnostic;
		TestSpecProbe probe = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_probe_entry, &probe, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK, "parsed spec read");
		test_check(probe.delivered == 2 && probe.dependency_seen,
				   "spec probe saw dependency", "dependency missing");
		test_check(probe.line == 3, "spec probe line number", "line != 3");
		test_check(probe.scheme == FUN_DEP_SPEC_SCHEME_GITHUB &&
					   probe.transport == FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE,
				   "spec probe scheme and transport",
				   "scheme or transport mismatch");
		test_check(test_streq(probe.source, "github://owner/repo") &&
					   probe.source_length == test_len("github://owner/repo"),
				   "spec source slice exposed", "source mismatch");
		test_check(probe.has_ref && test_streq(probe.ref, "v1") &&
					   probe.ref_length == 2,
				   "spec reference exposed", "ref mismatch");
		test_check(probe.has_digest && test_streq(probe.digest, DIGEST_LOWER),
				   "spec digest normalized and exposed", "digest mismatch");
		char expected_value[256];
		size_t expected_position = 0;
		test_append_text(expected_value, sizeof(expected_value),
						 &expected_position, "github://owner/repo@v1#sha256=");
		test_append_text(expected_value, sizeof(expected_value),
						 &expected_position, DIGEST_UPPER);
		test_check(test_streq(probe.key, "fundamental") &&
					   test_streq(probe.value, expected_value),
				   "dependency key and raw value exposed",
				   "raw key/value mismatch");
		case_end(&fixture);
	}

	test_expect_dep_error("classification is case-sensitive for Name",
						  "Name = not-a-spec\n",
						  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC, 1, "Name",
						  "not-a-spec", FUN_DEP_SPEC_ERR_MISSING_SCHEME);

	test_expect_dep_error("interleaved invalid manifest emits no entries",
						  "name = Demo\n"
						  "first = github://owner/first@v1\n"
						  "second = local\n"
						  "last = file://../last\n",
						  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC, 3, "second",
						  "local", FUN_DEP_SPEC_ERR_MISSING_SCHEME);

	{
		TestFixture fixture = { 0 };
		const char *valid = "name = Demo\ndep = github://owner/repo@v1\n";
		FunManifestDiagnostic diagnostic;
		FunManifestDiagnostic reference;
		TestEntryLog log = { 0 };
		case_reset_text(&fixture, valid);
		FunManifestError error =
			fun_manifest_read(&fixture.config, NULL, NULL, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "validate-only accepts valid manifest");
		test_check(
			diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				!diagnostic.has_key && !diagnostic.has_value &&
				diagnostic.spec_error == FUN_DEP_SPEC_OK,
			"validate-only valid diagnostic cleared", "diagnostic not cleared");
		case_end(&fixture);

		const char *invalid = "name = Demo\ndep = local\n";
		case_reset_text(&fixture, invalid);
		error = fun_manifest_read(&fixture.config, NULL, NULL, &diagnostic);
		reference = diagnostic;
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
						  "validate-only rejects invalid manifest");
		error = fun_manifest_read(&fixture.config, test_log_entry, &log,
								  &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
					   diagnostic.error == reference.error &&
					   diagnostic.line == reference.line &&
					   diagnostic.spec_error == reference.spec_error &&
					   test_streq(diagnostic.key, reference.key) &&
					   test_streq(diagnostic.value, reference.value) &&
					   diagnostic.has_key == reference.has_key &&
					   diagnostic.has_value == reference.has_value,
				   "validate-only matches visitor error and diagnostic",
				   "diagnostic mismatch");
		test_check(log.delivered == 0, "validate-only invalid emits no entries",
				   "callbacks delivered");
		case_end(&fixture);
	}

	{
		FunManifestDiagnostic diagnostic;
		FunManifestError error =
			fun_manifest_read(NULL, NULL, NULL, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
						  "read NULL config returns NULL_ARGUMENT");
		test_expect_diag_plain("read NULL config diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	}

	{
		TestFixture fixture = { 0 };
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		case_reset_text(&fixture, NULL);
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "missing manifest visitor read succeeds empty");
		test_check(log.delivered == 0, "missing manifest visitor zero entries",
				   "unexpected callbacks");
		case_end(&fixture);
	}
}

typedef struct {
	int delivered;
	int armed;
} TestArmContext;

static void test_arm_scan_on_entry(const FunManifestEntry *entry, void *context)
{
	TestArmContext *arm = (TestArmContext *)context;
	(void)entry;
	arm->delivered++;
	if (!arm->armed) {
		arm->armed = 1;
		fun_config_test_fail_scan_read(1, ERROR_RESULT_FILE_IO_FAILED);
	}
}

static void test_enumeration_scanner_error(void)
{
	TestFixture fixture = { 0 };
	char manifest[8192];
	const char *first = "dep = github://owner/repo@v1\n";
	size_t position = test_len(first);
	(void)fun_memory_copy((void *)first, manifest, position);
	const char *padding = "; padding line to exceed the scanner chunk size\n";
	size_t padding_length = test_len(padding);
	while (position < 6000) {
		(void)fun_memory_copy((void *)padding, manifest + position,
							  padding_length);
		position += padding_length;
	}
	case_reset_bytes(&fixture, manifest, position);
	FunManifestDiagnostic diagnostic;
	TestArmContext arm = { 0, 0 };
	FunManifestError error = fun_manifest_read(
		&fixture.config, test_arm_scan_on_entry, &arm, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_READ,
					  "enumeration scanner error maps CONFIG_READ");
	test_expect_diag_plain("enumeration scanner error diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_CONFIG_READ);
	test_check(arm.delivered == 1,
			   "enumeration error after delivered callbacks",
			   "expected exactly one delivered callback");
	test_check(arm.armed, "enumeration seam armed from callback",
			   "callback did not arm seam");
	case_end(&fixture);
}

/* ---------------------------------------------------------------------
 * Task 2.3: dependency name and value validation
 * --------------------------------------------------------------------- */

static void test_dependency_name_validation(void)
{
	static const char *const invalid_names[] = {
		"bad/name", "CON",	  ".fun-x",	 ".Fun-X", ".",
		"..",		"trail.", "bad\xFF", "a\x01b",
	};
	for (size_t i = 0; i < sizeof(invalid_names) / sizeof(invalid_names[0]);
		 i++) {
		char manifest[512];
		const char *value = "github://owner/repo@v1";
		size_t length = test_build_dep_line(manifest, invalid_names[i], value);
		test_expect_dep_error("invalid existing dependency name rejected",
							  manifest,
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME, 1,
							  invalid_names[i], value, FUN_DEP_SPEC_OK);
		(void)length;
	}

	{
		char name[257];
		char manifest[600];
		const char *value = "github://owner/repo@v1";
		(void)test_fill_bytes(name, 256, (unsigned char)'k');
		name[256] = '\0';
		size_t length = test_build_dep_line(manifest, name, value);
		test_expect_dep_error("256-byte existing dependency key rejected",
							  manifest,
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME, 1, name,
							  value, FUN_DEP_SPEC_OK);
		(void)length;
	}

	static const char *const valid_names[] = { ".hidden", "my-lib", "a" };
	for (size_t i = 0; i < sizeof(valid_names) / sizeof(valid_names[0]); i++) {
		char manifest[512];
		const char *value = "github://owner/repo@v1";
		(void)test_build_dep_line(manifest, valid_names[i], value);
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "valid existing dependency name accepted");
		test_check(log.delivered == 1 &&
					   log.kinds[0] == FUN_MANIFEST_ENTRY_DEPENDENCY &&
					   log.lines[0] == 1 &&
					   test_streq(log.keys[0], valid_names[i]),
				   "valid existing dependency name entry", "entry mismatch");
		case_end(&fixture);
	}

	{
		char name[256];
		char manifest[600];
		const char *value = "github://owner/repo@v1";
		(void)test_fill_bytes(name, 255, (unsigned char)'a');
		name[255] = '\0';
		(void)test_build_dep_line(manifest, name, value);
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "255-byte existing dependency name accepted");
		test_check(log.delivered == 1 && log.key_lengths[0] == 255 &&
					   test_streq(log.keys[0], name),
				   "255-byte existing dependency entry", "entry mismatch");
		case_end(&fixture);
	}
}

static void test_dependency_value_validation(void)
{
	typedef struct {
		const char *spec;
		FunDepSpecScheme scheme;
		FunDepSpecTransport transport;
	} ValidSpec;
	static const ValidSpec valid_specs[] = {
		{ "github://owner/repo", FUN_DEP_SPEC_SCHEME_GITHUB,
		  FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE },
		{ "https://host/repo", FUN_DEP_SPEC_SCHEME_HTTPS,
		  FUN_DEP_SPEC_TRANSPORT_GIT },
		{ "http://host/lib", FUN_DEP_SPEC_SCHEME_HTTP,
		  FUN_DEP_SPEC_TRANSPORT_GIT },
		{ "ssh://host/lib", FUN_DEP_SPEC_SCHEME_SSH,
		  FUN_DEP_SPEC_TRANSPORT_GIT },
		{ "git://host/lib", FUN_DEP_SPEC_SCHEME_GIT,
		  FUN_DEP_SPEC_TRANSPORT_GIT },
		{ "git+file://../repo", FUN_DEP_SPEC_SCHEME_GIT_FILE,
		  FUN_DEP_SPEC_TRANSPORT_GIT },
		{ "file://../shared", FUN_DEP_SPEC_SCHEME_FILE,
		  FUN_DEP_SPEC_TRANSPORT_FILE },
	};
	for (size_t i = 0; i < sizeof(valid_specs) / sizeof(valid_specs[0]); i++) {
		char manifest[512];
		(void)test_build_dep_line(manifest, "dep", valid_specs[i].spec);
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		TestSpecProbe probe = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_probe_entry, &probe, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "valid dependency specification accepted");
		test_check(probe.delivered == 1 && probe.dependency_seen &&
					   probe.scheme == valid_specs[i].scheme &&
					   probe.transport == valid_specs[i].transport &&
					   test_streq(probe.source, valid_specs[i].spec),
				   "valid dependency specification exposure",
				   "scheme, transport, or source mismatch");
		case_end(&fixture);
	}

	{
		TestFixture fixture = { 0 };
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		case_reset_text(&fixture, "gh = github://owner/repo@latest\n");
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK, "GitHub @latest accepted");
		test_check(log.delivered == 1 &&
					   log.kinds[0] == FUN_MANIFEST_ENTRY_DEPENDENCY,
				   "GitHub @latest entry", "entry mismatch");
		case_end(&fixture);
	}
	test_expect_dep_error("non-GitHub @latest rejected",
						  "gh = github://owner/repo@latest\n"
						  "web = https://host/repo@latest\n",
						  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC, 2, "web",
						  "https://host/repo@latest",
						  FUN_DEP_SPEC_ERR_LATEST_NOT_SUPPORTED);

	typedef struct {
		const char *value;
		FunDepSpecError spec_error;
	} InvalidSpec;
	static const InvalidSpec invalid_specs[] = {
		{ "local", FUN_DEP_SPEC_ERR_MISSING_SCHEME },
		{ "local:path", FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME },
		{ "local://path", FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME },
		{ "git:path", FUN_DEP_SPEC_ERR_MALFORMED_SCHEME },
		{ "git@host:repo.git", FUN_DEP_SPEC_ERR_MISSING_SCHEME },
		{ "../lib", FUN_DEP_SPEC_ERR_MISSING_SCHEME },
		{ "/opt/lib", FUN_DEP_SPEC_ERR_MISSING_SCHEME },
		{ "C:/libs/lib", FUN_DEP_SPEC_ERR_MISSING_SCHEME },
		{ "ftp://host/repo", FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME },
		{ "github:owner/repo", FUN_DEP_SPEC_ERR_MALFORMED_SCHEME },
		{ "github://owner/repo@", FUN_DEP_SPEC_ERR_EMPTY_REFERENCE },
		{ "github://owner/repo@..", FUN_DEP_SPEC_ERR_INVALID_REFERENCE },
		{ "github://owner", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE },
		{ "github://owner/repo@v1#sha256=xyz", FUN_DEP_SPEC_ERR_DIGEST_LENGTH },
		{ "github://owner/repo@v1#md5=abc", FUN_DEP_SPEC_ERR_DIGEST_FORMAT },
		{ "github://owner/repo@v1#sha256="
		  "gggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggg",
		  FUN_DEP_SPEC_ERR_DIGEST_CHARACTERS },
	};
	for (size_t i = 0; i < sizeof(invalid_specs) / sizeof(invalid_specs[0]);
		 i++) {
		char manifest[1024];
		char line[512];
		size_t position = 0;
		(void)test_build_dep_line(line, "fundamental", invalid_specs[i].value);
		int ok = test_append_text(manifest, sizeof(manifest), &position,
								  "; header\nname = Demo\n") &&
				 test_append_text(manifest, sizeof(manifest), &position, line);
		test_check(ok, "build invalid spec manifest", "manifest build failed");
		test_expect_dep_error("invalid dependency value rejected line-numbered",
							  manifest,
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC, 3,
							  "fundamental", invalid_specs[i].value,
							  invalid_specs[i].spec_error);
	}

	{
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, "dep =\n");
		FunManifestDiagnostic diagnostic;
		TestEntryLog log = { 0 };
		FunManifestError error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
				   "empty dependency value rejected", "error mismatch");
		test_check(
			diagnostic.line == 1 && diagnostic.has_key &&
				test_streq(diagnostic.key, "dep") &&
				diagnostic.key_length == 3 && diagnostic.has_value &&
				diagnostic.value_length == 0 && diagnostic.value[0] == '\0' &&
				diagnostic.spec_error == FUN_DEP_SPEC_ERR_MISSING_SCHEME,
			"empty dependency value diagnostic fields", "diagnostic mismatch");
		test_check(log.delivered == 0, "empty dependency value no callbacks",
				   "callbacks delivered");
		char formatted[512];
		size_t formatted_length = 0;
		const char *expected =
			"fun.ini:1: Manifest dependency value is not a valid dependency "
			"specification: key 'dep': value '': Dependency specification "
			"is missing a URL scheme";
		FunManifestError format_error = fun_manifest_format_diagnostic(
			&diagnostic, formatted, sizeof(formatted), &formatted_length);
		test_check(format_error == FUN_MANIFEST_OK &&
					   formatted_length == test_len(expected) &&
					   test_streq(formatted, expected),
				   "empty dependency value formatting",
				   "formatted diagnostic mismatch");
		case_end(&fixture);
	}

	test_expect_structural("sectioned legacy template rejected at header line",
						   "[dependencies]\n"
						   "fundamental = local\n"
						   "[build]\n"
						   "name = Demo\n",
						   FUN_MANIFEST_ERR_MALFORMED_LINE, 1, NULL, 0);
}

/* ---------------------------------------------------------------------
 * Task 3.1: add dependency
 * --------------------------------------------------------------------- */

static const char *const g_invalid_request_names[] = {
	"",		".",	   "..",	 ".fun-x", ".Fun-X",   "con",	 "NUL",
	"com1", "bad\xFF", "trail.", "trail ", "bad/name", "a\x01b", "=",
	";dep", "#dep",	   " dep",	 "dep ",   "dep\t",	   "\tdep",
};

static void test_expect_diag_spec_error(const char *label,
										const FunManifestDiagnostic *diagnostic,
										FunManifestError expected_error,
										const char *expected_key,
										const char *expected_value,
										FunDepSpecError expected_spec_error)
{
	test_check(diagnostic->error == expected_error, label,
			   "diagnostic error mismatch");
	test_check(diagnostic->line == 0, label,
			   "edit diagnostic line should be 0");
	test_check(diagnostic->spec_error == expected_spec_error, label,
			   "diagnostic spec_error mismatch");
	size_t key_length = test_len(expected_key);
	size_t value_length = test_len(expected_value);
	test_check(diagnostic->has_key && diagnostic->key_length == key_length &&
				   test_bytes_eq(diagnostic->key, expected_key, key_length) &&
				   diagnostic->key[key_length] == '\0',
			   label, "diagnostic key mismatch");
	test_check(
		diagnostic->has_value && diagnostic->value_length == value_length &&
			test_bytes_eq(diagnostic->value, expected_value, value_length) &&
			diagnostic->value[value_length] == '\0',
		label, "diagnostic value mismatch");
}

static void test_expect_diag_value_overlong(
	const char *label, const FunManifestDiagnostic *diagnostic,
	FunManifestError expected_error, const char *expected_key,
	size_t expected_value_length)
{
	test_check(diagnostic->error == expected_error, label,
			   "diagnostic error mismatch");
	test_check(diagnostic->line == 0, label,
			   "edit diagnostic line should be 0");
	test_check(diagnostic->spec_error == FUN_DEP_SPEC_OK, label,
			   "diagnostic spec_error should be OK");
	test_check(diagnostic->has_key &&
				   test_streq(diagnostic->key, expected_key) &&
				   diagnostic->key_length == test_len(expected_key),
			   label, "diagnostic key mismatch");
	test_check(!diagnostic->has_value &&
				   diagnostic->value_length == expected_value_length &&
				   diagnostic->value[0] == '\0',
			   label, "diagnostic value should be absent with full length");
}

static void test_add_invalid_requested_names(void)
{
	for (size_t i = 0; i < sizeof(g_invalid_request_names) /
							   sizeof(g_invalid_request_names[0]);
		 i++) {
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n";
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		FunManifestError error = fun_manifest_add_dependency(
			&fixture.config, g_invalid_request_names[i], "https://host/repo",
			&diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
				   "add invalid requested name rejected", "error mismatch");
		test_expect_diag_name("add invalid requested name diagnostic",
							  &diagnostic,
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME, 0,
							  g_invalid_request_names[i],
							  test_len(g_invalid_request_names[i]));
		test_expect_file_text("add invalid name file unchanged", manifest);
		case_end(&fixture);
	}

	{
		char name[257];
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n";
		(void)test_fill_bytes(name, 256, (unsigned char)'n');
		name[256] = '\0';
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		FunManifestError error = fun_manifest_add_dependency(
			&fixture.config, name, "https://host/repo", &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
				   "add 256-byte name rejected", "error mismatch");
		test_expect_diag_name("add 256-byte name diagnostic", &diagnostic,
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME, 0, name,
							  256);
		test_expect_file_text("add 256-byte name file unchanged", manifest);
		case_end(&fixture);
	}
}

static void test_add_valid_names(void)
{
	static const char *const valid_names[] = { "a", ".hidden", "my-lib" };
	for (size_t i = 0; i < sizeof(valid_names) / sizeof(valid_names[0]); i++) {
		char expected[512];
		size_t position = 0;
		char line[256];
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n";
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		FunManifestError error = fun_manifest_add_dependency(
			&fixture.config, valid_names[i], "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK, "add valid package name");
		test_check(
			diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				!diagnostic.has_key && !diagnostic.has_value,
			"add valid name diagnostic cleared", "diagnostic not cleared");
		(void)test_append_text(expected, sizeof(expected), &position, manifest);
		(void)test_build_dep_line(line, valid_names[i], "https://host/repo");
		(void)test_append_text(expected, sizeof(expected), &position, line);
		test_expect_file_text("add valid name appended bytes", expected);
		TestEntryLog log = { 0 };
		FunManifestError read_error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(read_error, FUN_MANIFEST_OK,
						  "append valid name re-reads");
		test_check(log.delivered == 2 &&
					   test_streq(log.keys[1], valid_names[i]) &&
					   log.kinds[1] == FUN_MANIFEST_ENTRY_DEPENDENCY,
				   "append valid name entry found", "re-read entry mismatch");
		case_end(&fixture);
	}

	{
		char name[256];
		char expected[1024];
		char line[512];
		size_t position = 0;
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n";
		(void)test_fill_bytes(name, 255, (unsigned char)'a');
		name[255] = '\0';
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		FunManifestError error = fun_manifest_add_dependency(
			&fixture.config, name, "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK, "add 255-byte name accepted");
		(void)test_append_text(expected, sizeof(expected), &position, manifest);
		(void)test_build_dep_line(line, name, "https://host/repo");
		(void)test_append_text(expected, sizeof(expected), &position, line);
		test_expect_file_text("add 255-byte name appended bytes", expected);
		TestEntryLog log = { 0 };
		FunManifestError read_error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(read_error, FUN_MANIFEST_OK,
						  "append 255-byte name re-reads");
		test_check(log.delivered == 2 && log.key_lengths[1] == 255 &&
					   test_streq(log.keys[1], name),
				   "append 255-byte name entry found",
				   "re-read entry mismatch");
		case_end(&fixture);
	}
}

static void test_add_dependency(void)
{
	TestFixture fixture = { 0 };
	FunManifestDiagnostic diagnostic;

	case_reset_text(&fixture, "name = Demo\n");
	FunManifestError error = fun_manifest_add_dependency(
		&fixture.config, "dep", "github://owner/repo@v1", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "add LF append");
	test_expect_file_text("add LF append bytes",
						  "name = Demo\n"
						  "dep = github://owner/repo@v1\n");
	{
		const char *expected = "name = Demo\n"
							   "dep = github://owner/repo@v1\n";
		test_expect_file_read_back("add LF append read-back", expected,
								   test_len(expected));
	}
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\r\n");
	error = fun_manifest_add_dependency(&fixture.config, "dep",
										"github://owner/repo@v1", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "add CRLF append");
	test_expect_file_text("add CRLF append bytes",
						  "name = Demo\r\n"
						  "dep = github://owner/repo@v1\r\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\r\nversion = 1.0");
	error = fun_manifest_add_dependency(&fixture.config, "dep",
										"github://owner/repo@v1", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK,
					  "add CRLF dominant EOL missing final");
	test_expect_file_text("add CRLF dominant EOL missing final bytes",
						  "name = Demo\r\n"
						  "version = 1.0\r\n"
						  "dep = github://owner/repo@v1\r\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\nversion = 1.0");
	error = fun_manifest_add_dependency(&fixture.config, "dep",
										"github://owner/repo@v1", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK,
					  "add LF dominant EOL missing final");
	test_expect_file_text("add LF dominant EOL missing final bytes",
						  "name = Demo\n"
						  "version = 1.0\n"
						  "dep = github://owner/repo@v1\n");
	case_end(&fixture);

	case_reset_bytes(&fixture, "", 0);
	error = fun_manifest_add_dependency(&fixture.config, "dep",
										"github://owner/repo@v1", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "add empty file append");
	test_expect_file_text("add empty file append bytes",
						  "dep = github://owner/repo@v1\n");
	case_end(&fixture);

	{
		char spec[256];
		size_t spec_position = 0;
		(void)test_append_text(spec, sizeof(spec), &spec_position,
							   "github://owner/repo@v1#sha256=");
		(void)test_append_text(spec, sizeof(spec), &spec_position,
							   DIGEST_UPPER);
		char expected[512];
		size_t expected_position = 0;
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   "name = Demo\n"
							   "dep = github://owner/repo@v1#sha256=");
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   DIGEST_LOWER);
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   "\n");
		case_reset_text(&fixture, "name = Demo\n");
		error = fun_manifest_add_dependency(&fixture.config, "dep", spec,
											&diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "add canonicalizes uppercase digest");
		test_expect_file_text("add canonical digest bytes", expected);
		TestSpecProbe probe = { 0 };
		FunManifestError read_error = fun_manifest_read(
			&fixture.config, test_probe_entry, &probe, &diagnostic);
		test_expect_error(read_error, FUN_MANIFEST_OK,
						  "add canonical digest re-reads");
		test_check(probe.has_digest && test_streq(probe.digest, DIGEST_LOWER),
				   "add canonical digest stored lowercase", "digest mismatch");
		case_end(&fixture);
	}

	case_reset_text(&fixture, "name = Demo\nexisting = https://host/repo\n");
	error = fun_manifest_add_dependency(&fixture.config, "existing",
										"github://owner/other@v1", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_EXISTS,
					  "add duplicate dependency rejected");
	test_expect_diag_name("add duplicate diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_DEPENDENCY_EXISTS, 0, "existing",
						  test_len("existing"));
	test_expect_file_text("add duplicate file unchanged",
						  "name = Demo\nexisting = https://host/repo\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\n");
	error = fun_manifest_add_dependency(&fixture.config, "name",
										"https://host/repo", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NAME_IS_SETTING,
					  "add setting name rejected");
	test_expect_diag_name("add setting diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_NAME_IS_SETTING, 0, "name",
						  test_len("name"));
	test_expect_file_text("add setting file unchanged", "name = Demo\n");
	case_end(&fixture);

	test_add_invalid_requested_names();
	test_add_valid_names();

	case_reset_text(&fixture, "name = Demo\n");
	error = fun_manifest_add_dependency(&fixture.config, "dep", "local",
										&diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
					  "add invalid spec rejected");
	test_expect_diag_spec_error("add invalid spec diagnostic", &diagnostic,
								FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC, "dep",
								"local", FUN_DEP_SPEC_ERR_MISSING_SCHEME);
	test_expect_file_text("add invalid spec unchanged", "name = Demo\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\n");
	error = fun_manifest_add_dependency(&fixture.config, "dep",
										"file:///opt/lib ", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE,
					  "add unrepresentable spec rejected");
	test_expect_diag_spec_error("add unrepresentable spec diagnostic",
								&diagnostic,
								FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE,
								"dep", "file:///opt/lib ", FUN_DEP_SPEC_OK);
	test_expect_file_text("add unrepresentable spec unchanged",
						  "name = Demo\n");
	case_end(&fixture);

	{
		char spec[2100];
		const char *prefix = "https://example.com/";
		size_t prefix_length = test_len(prefix);
		size_t path_length = 2030;
		(void)fun_memory_copy((void *)prefix, spec, prefix_length);
		(void)test_fill_bytes(spec + prefix_length, path_length,
							  (unsigned char)'a');
		spec[prefix_length + path_length] = '\0';
		size_t expected_length = prefix_length + path_length;
		case_reset_text(&fixture, "name = Demo\n");
		error = fun_manifest_add_dependency(&fixture.config, "dep", spec,
											&diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_VALUE_TOO_LONG,
						  "add overlong canonical spec rejected");
		test_expect_diag_value_overlong("add overlong spec diagnostic",
										&diagnostic,
										FUN_MANIFEST_ERR_VALUE_TOO_LONG, "dep",
										expected_length);
		test_expect_file_text("add overlong spec unchanged", "name = Demo\n");
		case_end(&fixture);
	}

	{
		char spec[2049];
		const char *prefix = "https://example.com/";
		size_t prefix_length = test_len(prefix);
		size_t path_length = 2048 - prefix_length;
		(void)fun_memory_copy((void *)prefix, spec, prefix_length);
		(void)test_fill_bytes(spec + prefix_length, path_length,
							  (unsigned char)'a');
		spec[2048] = '\0';
		char expected[2100];
		size_t expected_position = 0;
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   "name = Demo\ndep = ");
		(void)test_append_bytes(expected, sizeof(expected), &expected_position,
								spec, 2048);
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   "\n");
		case_reset_text(&fixture, "name = Demo\n");
		error = fun_manifest_add_dependency(&fixture.config, "dep", spec,
											&diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "add exact 2048-byte canonical spec accepted");
		test_expect_file_equals("add exact 2048-byte canonical bytes", expected,
								expected_position);
		TestEntryLog log = { 0 };
		FunManifestError read_error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(read_error, FUN_MANIFEST_OK,
						  "add exact 2048-byte spec re-reads");
		test_check(log.delivered == 2 &&
					   log.kinds[1] == FUN_MANIFEST_ENTRY_DEPENDENCY &&
					   test_streq(log.keys[1], "dep"),
				   "add exact 2048-byte entry found", "re-read entry mismatch");
		case_end(&fixture);
	}

	case_reset_text(&fixture, "name = Demo\ndep = local\n");
	error = fun_manifest_add_dependency(&fixture.config, "newdep",
										"https://host/repo", &diagnostic);
	test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				   diagnostic.line == 2 && test_streq(diagnostic.key, "dep") &&
				   test_streq(diagnostic.value, "local") &&
				   diagnostic.spec_error == FUN_DEP_SPEC_ERR_MISSING_SCHEME,
			   "add invalid existing manifest rejected",
			   "existing manifest error mismatch");
	test_expect_file_text("add invalid manifest unchanged",
						  "name = Demo\ndep = local\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\nbroken line\n");
	error = fun_manifest_add_dependency(&fixture.config, "newdep",
										"https://host/repo", &diagnostic);
	test_check(error == FUN_MANIFEST_ERR_MALFORMED_LINE &&
				   diagnostic.line == 2 && !diagnostic.has_key &&
				   !diagnostic.has_value,
			   "add structural invalid manifest rejected",
			   "structural error mismatch");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\nexisting = https://host/repo\n");
	error = fun_manifest_add_dependency(&fixture.config, "existing", "local",
										&diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_EXISTS,
					  "add duplicate wins over invalid spec");
	test_expect_diag_name("add duplicate precedence diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_DEPENDENCY_EXISTS, 0, "existing",
						  test_len("existing"));
	test_expect_file_text("add duplicate precedence unchanged",
						  "name = Demo\nexisting = https://host/repo\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\n");
	error = fun_manifest_add_dependency(&fixture.config, "name", "local",
										&diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NAME_IS_SETTING,
					  "add setting wins over invalid spec");
	test_expect_diag_name("add setting precedence diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_NAME_IS_SETTING, 0, "name",
						  test_len("name"));
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\nbroken line\n");
	error =
		fun_manifest_add_dependency(&fixture.config, "", "local", &diagnostic);
	test_check(error == FUN_MANIFEST_ERR_MALFORMED_LINE && diagnostic.line == 2,
			   "add invalid manifest wins over invalid name/spec",
			   "precedence mismatch");
	test_expect_file_text("add precedence invalid manifest unchanged",
						  "name = Demo\nbroken line\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\n");
	error = fun_manifest_add_dependency(NULL, "dep", "https://host/repo",
										&diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "add NULL config rejected");
	test_expect_diag_plain("add NULL config diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	error = fun_manifest_add_dependency(&fixture.config, NULL,
										"https://host/repo", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "add NULL name rejected");
	test_expect_diag_plain("add NULL name diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	error =
		fun_manifest_add_dependency(&fixture.config, "dep", NULL, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "add NULL spec rejected");
	test_expect_diag_plain("add NULL spec diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	test_expect_file_text("add NULL arguments file unchanged", "name = Demo\n");
	case_end(&fixture);

	case_reset_text(&fixture, NULL);
	error = fun_manifest_add_dependency(&fixture.config, NULL,
										"https://host/repo", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "add NULL name on missing manifest rejected first");
	test_expect_diag_plain("add NULL name missing diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	test_expect_absent("add NULL name does not create manifest");
	case_end(&fixture);

	case_reset_text(&fixture, NULL);
	error = fun_manifest_add_dependency(&fixture.config, "dep",
										"https://host/repo", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NOT_FOUND,
					  "add missing manifest returns NOT_FOUND");
	test_expect_diag_plain("add missing manifest diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NOT_FOUND);
	test_expect_absent("add missing manifest does not create it");
	case_end(&fixture);

	case_reset_directory(&fixture);
	error = fun_manifest_add_dependency(&fixture.config, "dep",
										"https://host/repo", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_WRITE,
					  "add directory target returns CONFIG_WRITE");
	test_expect_diag_plain("add directory target diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_CONFIG_WRITE);
	test_expect_directory("add directory target unchanged");
	case_end(&fixture);

	for (int mode = 1; mode <= 2; mode++) {
		const char *manifest = "name = Demo\n";
		case_reset_text(&fixture, manifest);
		StringResult opened = fun_config_get_string(&fixture.config, "name");
		test_check(
			fun_error_is_ok(opened.error) && test_streq(opened.value, "Demo"),
			"open lazy stream for add close-failure test", "getter failed");
		fun_config_test_set_close_failure(mode, 1, ERROR_RESULT_FILE_IO_FAILED);
		error = fun_manifest_add_dependency(
			&fixture.config, "dep", "github://owner/repo@v1", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_WRITE,
						  "add lazy close failure maps CONFIG_WRITE");
		test_expect_diag_plain("add close failure diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_CONFIG_WRITE);
		test_expect_file_text("add close failure no rollback complete result",
							  "name = Demo\n"
							  "dep = github://owner/repo@v1\n");
		case_end(&fixture);
	}
}

/* ---------------------------------------------------------------------
 * Task 3.2: update dependency
 * --------------------------------------------------------------------- */

static void test_update_invalid_requested_names(void)
{
	const char *manifest = "name = Demo\ndep = https://host/old\n";
	for (size_t i = 0; i < sizeof(g_invalid_request_names) /
							   sizeof(g_invalid_request_names[0]);
		 i++) {
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		FunManifestError error = fun_manifest_update_dependency(
			&fixture.config, g_invalid_request_names[i], "https://host/new@v2",
			&diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
				   "update invalid requested name rejected", "error mismatch");
		test_expect_diag_name("update invalid requested name diagnostic",
							  &diagnostic,
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME, 0,
							  g_invalid_request_names[i],
							  test_len(g_invalid_request_names[i]));
		test_expect_file_text("update invalid name file unchanged", manifest);
		case_end(&fixture);
	}

	{
		char name[257];
		TestFixture fixture = { 0 };
		(void)test_fill_bytes(name, 256, (unsigned char)'n');
		name[256] = '\0';
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		FunManifestError error = fun_manifest_update_dependency(
			&fixture.config, name, "https://host/new@v2", &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
				   "update 256-byte name rejected", "error mismatch");
		test_expect_diag_name("update 256-byte name diagnostic", &diagnostic,
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME, 0, name,
							  256);
		test_expect_file_text("update 256-byte name unchanged", manifest);
		case_end(&fixture);
	}
}

static void test_update_dependency(void)
{
	TestFixture fixture = { 0 };
	FunManifestDiagnostic diagnostic;
	FunManifestError error;

	const char *crlf_manifest = "name = Demo\r\n"
								"; comment\r\n"
								"first = github://owner/first@v1\r\n"
								"dep = https://host/old@v1\r\n"
								"last = file://../last\r\n"
								"\r\n";
	const char *crlf_expected = "name = Demo\r\n"
								"; comment\r\n"
								"first = github://owner/first@v1\r\n"
								"dep = https://host/new@v2\r\n"
								"last = file://../last\r\n"
								"\r\n";
	case_reset_text(&fixture, crlf_manifest);
	error = fun_manifest_update_dependency(&fixture.config, "dep",
										   "https://host/new@v2", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "update CRLF middle line");
	test_check(diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				   !diagnostic.has_key && !diagnostic.has_value,
			   "update success diagnostic cleared", "diagnostic not cleared");
	test_expect_file_text("update CRLF middle bytes", crlf_expected);
	case_end(&fixture);

	const char *mixed_manifest = "; top\r\n"
								 "  first   =   https://host/old   \r\n"
								 "\n"
								 "dep = file://../keep\n"
								 "; mixed comment\r\n"
								 "last = git://host/lib\r\n";
	const char *mixed_expected = "; top\r\n"
								 "  first   =   https://host/new@v2   \r\n"
								 "\n"
								 "dep = file://../keep\n"
								 "; mixed comment\r\n"
								 "last = git://host/lib\r\n";
	case_reset_text(&fixture, mixed_manifest);
	error = fun_manifest_update_dependency(&fixture.config, "first",
										   "https://host/new@v2", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK,
					  "update preserves spacing and mixed endings");
	test_expect_file_text("update preserves formatting bytes", mixed_expected);
	{
		TestEntryLog log = { 0 };
		FunManifestError read_error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(read_error, FUN_MANIFEST_OK,
						  "update normally padded line re-reads");
		test_check(log.delivered == 3 && log.lines[0] == 2 &&
					   log.lines[1] == 4 && log.lines[2] == 6,
				   "updated padded manifest entries", "entry lines mismatch");
	}
	case_end(&fixture);

	case_reset_text(&fixture, "dep\t=\thttps://host/old\t\t\n");
	error = fun_manifest_update_dependency(&fixture.config, "dep",
										   "https://host/new@v2", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "update preserves tab padding");
	test_expect_file_text("update tab padding bytes",
						  "dep\t=\thttps://host/new@v2\t\t\n");
	{
		TestEntryLog log = { 0 };
		FunManifestError read_error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(read_error, FUN_MANIFEST_OK,
						  "update tab padded line re-reads");
		test_check(log.delivered == 1 && test_streq(log.keys[0], "dep"),
				   "update tab padded entry", "entry mismatch");
	}
	case_end(&fixture);

	{
		char spec[256];
		size_t spec_position = 0;
		char expected[512];
		size_t expected_position = 0;
		(void)test_append_text(spec, sizeof(spec), &spec_position,
							   "https://host/repo@v1#sha256=");
		(void)test_append_text(spec, sizeof(spec), &spec_position,
							   DIGEST_UPPER);
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   "dep = https://host/repo@v1#sha256=");
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   DIGEST_LOWER);
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   "\n");
		case_reset_text(&fixture, "dep = https://host/repo@v1\n");
		error = fun_manifest_update_dependency(&fixture.config, "dep", spec,
											   &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "update canonicalizes uppercase digest");
		test_expect_file_text("update canonical digest bytes", expected);
		TestSpecProbe probe = { 0 };
		FunManifestError read_error = fun_manifest_read(
			&fixture.config, test_probe_entry, &probe, &diagnostic);
		test_expect_error(read_error, FUN_MANIFEST_OK,
						  "update canonical digest re-reads");
		test_check(probe.has_digest && test_streq(probe.digest, DIGEST_LOWER),
				   "update digest stored lowercase", "digest mismatch");
		case_end(&fixture);
	}

	{
		static const char *const valid_names[] = { "a", ".hidden", "my-lib" };
		for (size_t i = 0; i < sizeof(valid_names) / sizeof(valid_names[0]);
			 i++) {
			char manifest[512];
			char expected[512];
			char line[256];
			size_t manifest_position = 0;
			size_t expected_position = 0;
			(void)test_append_text(manifest, sizeof(manifest),
								   &manifest_position, "name = Demo\n");
			(void)test_build_dep_line(line, valid_names[i], "https://host/old");
			(void)test_append_text(manifest, sizeof(manifest),
								   &manifest_position, line);
			(void)test_append_text(expected, sizeof(expected),
								   &expected_position, "name = Demo\n");
			(void)test_build_dep_line(line, valid_names[i],
									  "https://host/new@v2");
			(void)test_append_text(expected, sizeof(expected),
								   &expected_position, line);
			case_reset_text(&fixture, manifest);
			error = fun_manifest_update_dependency(&fixture.config,
												   valid_names[i],
												   "https://host/new@v2",
												   &diagnostic);
			test_expect_error(error, FUN_MANIFEST_OK,
							  "update valid package name");
			test_expect_file_text("update valid name bytes", expected);
			TestEntryLog log = { 0 };
			FunManifestError read_error = fun_manifest_read(
				&fixture.config, test_log_entry, &log, &diagnostic);
			test_expect_error(read_error, FUN_MANIFEST_OK,
							  "updated valid name re-reads");
			test_check(log.delivered == 2 &&
						   test_streq(log.keys[1], valid_names[i]),
					   "updated valid name entry", "entry mismatch");
			case_end(&fixture);
		}
	}

	{
		char name[256];
		char manifest[1024];
		char expected[1024];
		char line[512];
		size_t manifest_position = 0;
		size_t expected_position = 0;
		(void)test_fill_bytes(name, 255, (unsigned char)'a');
		name[255] = '\0';
		(void)test_append_text(manifest, sizeof(manifest), &manifest_position,
							   "name = Demo\n");
		(void)test_build_dep_line(line, name, "https://host/old");
		(void)test_append_text(manifest, sizeof(manifest), &manifest_position,
							   line);
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   "name = Demo\n");
		(void)test_build_dep_line(line, name, "https://host/new@v2");
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   line);
		case_reset_text(&fixture, manifest);
		error = fun_manifest_update_dependency(
			&fixture.config, name, "https://host/new@v2", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK, "update 255-byte name");
		test_expect_file_text("update 255-byte name bytes", expected);
		TestEntryLog log = { 0 };
		FunManifestError read_error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(read_error, FUN_MANIFEST_OK,
						  "updated 255-byte name re-reads");
		test_check(log.delivered == 2 && test_streq(log.keys[1], name),
				   "updated 255-byte name entry", "entry mismatch");
		case_end(&fixture);
	}

	{
		char name[256];
		char new_spec[2049];
		const char *spec_prefix = "https://example.com/";
		size_t spec_prefix_length = test_len(spec_prefix);
		(void)test_fill_bytes(name, 255, (unsigned char)'a');
		name[255] = '\0';
		size_t path_length = 2048 - spec_prefix_length;
		(void)fun_memory_copy((void *)spec_prefix, new_spec,
							  spec_prefix_length);
		(void)test_fill_bytes(new_spec + spec_prefix_length, path_length,
							  (unsigned char)'a');
		new_spec[2048] = '\0';
		char manifest[600];
		size_t manifest_position = 0;
		(void)test_append_bytes(manifest, sizeof(manifest), &manifest_position,
								name, 255);
		(void)test_append_text(manifest, sizeof(manifest), &manifest_position,
							   " = file:///x");
		(void)test_fill_bytes(manifest + manifest_position, 70,
							  (unsigned char)' ');
		manifest_position += 70;
		manifest[manifest_position++] = '\n';
		manifest[manifest_position] = '\0';
		char expected[2500];
		size_t expected_position = 0;
		(void)test_append_bytes(expected, sizeof(expected), &expected_position,
								name, 255);
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   " = ");
		(void)test_append_bytes(expected, sizeof(expected), &expected_position,
								new_spec, 2048);
		(void)test_fill_bytes(expected + expected_position, 70,
							  (unsigned char)' ');
		expected_position += 70;
		expected[expected_position++] = '\n';
		expected[expected_position] = '\0';
		case_reset_bytes(&fixture, manifest, manifest_position);
		error = fun_manifest_update_dependency(&fixture.config, name, new_spec,
											   &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "update over-cap rewritten line succeeds");
		test_expect_file_equals("update over-cap bytes preserved", expected,
								expected_position);
		FunManifestDiagnostic read_diagnostic;
		TestEntryLog log = { 0 };
		FunManifestError read_error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &read_diagnostic);
		test_check(read_error == FUN_MANIFEST_ERR_LINE_TOO_LONG &&
					   read_diagnostic.line == 1 && !read_diagnostic.has_key &&
					   !read_diagnostic.has_value && log.delivered == 0,
				   "update over-cap next read rejects line",
				   "expected line-numbered LINE_TOO_LONG");
		case_end(&fixture);
	}

	{
		const char *manifest = "name = Demo\ndep = https://host/old\n";
		case_reset_text(&fixture, manifest);
		error = fun_manifest_update_dependency(&fixture.config, "missing",
											   "https://host/new", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
						  "update missing dependency rejected");
		test_expect_diag_name("update missing diagnostic", &diagnostic,
							  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0,
							  "missing", test_len("missing"));
		test_expect_file_text("update missing file unchanged", manifest);
		case_end(&fixture);
	}

	case_reset_text(&fixture, "name = Demo\n");
	error = fun_manifest_update_dependency(&fixture.config, "name",
										   "https://host/new", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NAME_IS_SETTING,
					  "update setting rejected");
	test_expect_diag_name("update setting diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_NAME_IS_SETTING, 0, "name",
						  test_len("name"));
	test_expect_file_text("update setting file unchanged", "name = Demo\n");
	case_end(&fixture);

	case_reset_text(&fixture, "dep = https://host/old\n");
	error = fun_manifest_update_dependency(&fixture.config, "version",
										   "https://host/new", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NAME_IS_SETTING,
					  "update absent setting rejected as setting");
	test_expect_diag_name("update absent setting diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_NAME_IS_SETTING, 0, "version",
						  test_len("version"));
	test_expect_file_text("update absent setting file unchanged",
						  "dep = https://host/old\n");
	case_end(&fixture);

	test_update_invalid_requested_names();

	{
		const char *manifest = "dep = https://host/old\n";
		case_reset_text(&fixture, manifest);
		error = fun_manifest_update_dependency(&fixture.config, "dep", "local",
											   &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
						  "update invalid spec rejected");
		test_expect_diag_spec_error("update invalid spec diagnostic",
									&diagnostic,
									FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
									"dep", "local",
									FUN_DEP_SPEC_ERR_MISSING_SCHEME);
		test_expect_file_text("update invalid spec unchanged", manifest);
		case_end(&fixture);

		case_reset_text(&fixture, manifest);
		error = fun_manifest_update_dependency(&fixture.config, "dep",
											   "file:///opt/lib ", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE,
						  "update unrepresentable spec rejected");
		test_expect_diag_spec_error("update unrepresentable diagnostic",
									&diagnostic,
									FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE,
									"dep", "file:///opt/lib ", FUN_DEP_SPEC_OK);
		test_expect_file_text("update unrepresentable unchanged", manifest);
		case_end(&fixture);
	}

	{
		char spec[2100];
		const char *prefix = "https://example.com/";
		size_t prefix_length = test_len(prefix);
		size_t path_length = 2030;
		(void)fun_memory_copy((void *)prefix, spec, prefix_length);
		(void)test_fill_bytes(spec + prefix_length, path_length,
							  (unsigned char)'a');
		spec[prefix_length + path_length] = '\0';
		size_t expected_length = prefix_length + path_length;
		const char *manifest = "dep = https://host/old\n";
		case_reset_text(&fixture, manifest);
		error = fun_manifest_update_dependency(&fixture.config, "dep", spec,
											   &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_VALUE_TOO_LONG,
						  "update overlong spec rejected");
		test_expect_diag_value_overlong("update overlong spec diagnostic",
										&diagnostic,
										FUN_MANIFEST_ERR_VALUE_TOO_LONG, "dep",
										expected_length);
		test_expect_file_text("update overlong spec unchanged", manifest);
		case_end(&fixture);
	}

	case_reset_text(&fixture, "name = Demo\ndep = local\n");
	error = fun_manifest_update_dependency(&fixture.config, "dep",
										   "https://host/new", &diagnostic);
	test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				   diagnostic.line == 2 && test_streq(diagnostic.key, "dep") &&
				   test_streq(diagnostic.value, "local") &&
				   diagnostic.spec_error == FUN_DEP_SPEC_ERR_MISSING_SCHEME,
			   "update invalid existing manifest rejected",
			   "existing manifest error mismatch");
	test_expect_file_text("update invalid manifest unchanged",
						  "name = Demo\ndep = local\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\n");
	error = fun_manifest_update_dependency(&fixture.config, "name", "local",
										   &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NAME_IS_SETTING,
					  "update setting wins over invalid spec");
	test_expect_diag_name("update setting precedence diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_NAME_IS_SETTING, 0, "name",
						  test_len("name"));
	test_expect_file_text("update setting precedence unchanged",
						  "name = Demo\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\n");
	error = fun_manifest_update_dependency(&fixture.config, "missing", "local",
										   &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
					  "update missing wins over invalid spec");
	test_expect_diag_name("update missing precedence diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0, "missing",
						  test_len("missing"));
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\ndep = https://host/repo\n");
	error = fun_manifest_update_dependency(&fixture.config, "version", "local",
										   &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NAME_IS_SETTING,
					  "update absent setting wins over invalid spec");
	test_expect_diag_name("update absent setting precedence diagnostic",
						  &diagnostic, FUN_MANIFEST_ERR_NAME_IS_SETTING, 0,
						  "version", test_len("version"));
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\ndep = local\n");
	error = fun_manifest_update_dependency(&fixture.config, "", "local",
										   &diagnostic);
	test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				   diagnostic.line == 2 && test_streq(diagnostic.key, "dep"),
			   "update invalid manifest wins over invalid name/spec",
			   "precedence mismatch");
	test_expect_file_text("update precedence invalid manifest unchanged",
						  "name = Demo\ndep = local\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\ndep = https://host/old\n");
	error = fun_manifest_update_dependency(NULL, "dep", "https://host/new",
										   &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "update NULL config rejected");
	test_expect_diag_plain("update NULL config diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	error = fun_manifest_update_dependency(&fixture.config, NULL,
										   "https://host/new", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "update NULL name rejected");
	test_expect_diag_plain("update NULL name diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	error = fun_manifest_update_dependency(&fixture.config, "dep", NULL,
										   &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "update NULL spec rejected");
	test_expect_diag_plain("update NULL spec diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	test_expect_file_text("update NULL arguments file unchanged",
						  "name = Demo\ndep = https://host/old\n");
	case_end(&fixture);

	case_reset_text(&fixture, NULL);
	error = fun_manifest_update_dependency(&fixture.config, "dep",
										   "https://host/new@v2", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
					  "update missing manifest reports dependency missing");
	test_expect_diag_name("update missing manifest diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0, "dep",
						  test_len("dep"));
	test_expect_absent("update missing manifest does not create it");
	case_end(&fixture);

	case_reset_directory(&fixture);
	error = fun_manifest_update_dependency(&fixture.config, "dep",
										   "https://host/new@v2", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
					  "update directory target reports dependency missing");
	test_expect_diag_name("update directory target diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0, "dep",
						  test_len("dep"));
	test_expect_directory("update directory target unchanged");
	case_end(&fixture);

	for (int mode = 1; mode <= 2; mode++) {
		const char *manifest = "name = Demo\ndep = https://host/old\n";
		case_reset_text(&fixture, manifest);
		StringResult opened = fun_config_get_string(&fixture.config, "name");
		test_check(
			fun_error_is_ok(opened.error) && test_streq(opened.value, "Demo"),
			"open lazy stream for update close-failure test", "getter failed");
		fun_config_test_set_close_failure(mode, 1, ERROR_RESULT_FILE_IO_FAILED);
		error = fun_manifest_update_dependency(
			&fixture.config, "dep", "https://host/new@v2", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_WRITE,
						  "update lazy close failure maps CONFIG_WRITE");
		test_expect_diag_plain("update close failure diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_CONFIG_WRITE);
		test_expect_file_text(
			"update close failure no rollback complete result",
			"name = Demo\ndep = https://host/new@v2\n");
		case_end(&fixture);
	}
}

/* ---------------------------------------------------------------------
 * Task 3.3: remove dependency
 * --------------------------------------------------------------------- */

static void test_remove_invalid_requested_names(void)
{
	const char *manifest = "name = Demo\ndep = https://host/repo\n";
	for (size_t i = 0; i < sizeof(g_invalid_request_names) /
							   sizeof(g_invalid_request_names[0]);
		 i++) {
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		FunManifestError error = fun_manifest_remove_dependency(
			&fixture.config, g_invalid_request_names[i], &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
				   "remove invalid requested name rejected", "error mismatch");
		test_expect_diag_name("remove invalid requested name diagnostic",
							  &diagnostic,
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME, 0,
							  g_invalid_request_names[i],
							  test_len(g_invalid_request_names[i]));
		test_expect_file_text("remove invalid name file unchanged", manifest);
		case_end(&fixture);
	}

	{
		char name[257];
		TestFixture fixture = { 0 };
		(void)test_fill_bytes(name, 256, (unsigned char)'n');
		name[256] = '\0';
		case_reset_text(&fixture, manifest);
		FunManifestDiagnostic diagnostic;
		FunManifestError error =
			fun_manifest_remove_dependency(&fixture.config, name, &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
				   "remove 256-byte name rejected", "error mismatch");
		test_expect_diag_name("remove 256-byte name diagnostic", &diagnostic,
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME, 0, name,
							  256);
		test_expect_file_text("remove 256-byte name unchanged", manifest);
		case_end(&fixture);
	}
}

static void test_remove_dependency(void)
{
	TestFixture fixture = { 0 };
	FunManifestDiagnostic diagnostic;
	FunManifestError error;

	case_reset_text(&fixture, "name = Demo\r\n"
							  "dep = https://host/repo\r\n"
							  "last = file://../x\r\n");
	error = fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "remove CRLF line");
	test_check(diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				   !diagnostic.has_key && !diagnostic.has_value,
			   "remove success diagnostic cleared", "diagnostic not cleared");
	test_expect_file_text("remove CRLF line bytes", "name = Demo\r\n"
													"last = file://../x\r\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\n"
							  "first = github://owner/first@v1\n"
							  "dep = https://host/repo\n"
							  "last = file://../last\n");
	error = fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "remove LF middle line");
	test_expect_file_text("remove LF middle line bytes",
						  "name = Demo\n"
						  "first = github://owner/first@v1\n"
						  "last = file://../last\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\ndep = https://host/repo");
	error = fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "remove unterminated final line");
	test_expect_file_text("remove unterminated final line bytes",
						  "name = Demo\n");
	case_end(&fixture);

	case_reset_text(&fixture, "; top\r\n"
							  "first = github://owner/first@v1\r\n"
							  "\n"
							  "dep = https://host/remove\n"
							  "; mixed comment\r\n"
							  "last = git://host/lib\r\n");
	error = fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK,
					  "remove preserves remaining bytes and endings");
	test_expect_file_text("remove mixed remaining bytes",
						  "; top\r\n"
						  "first = github://owner/first@v1\r\n"
						  "\n"
						  "; mixed comment\r\n"
						  "last = git://host/lib\r\n");
	case_end(&fixture);

	{
		static const char *const valid_names[] = { "a", ".hidden", "my-lib" };
		for (size_t i = 0; i < sizeof(valid_names) / sizeof(valid_names[0]);
			 i++) {
			char manifest[512];
			char line[256];
			size_t position = 0;
			(void)test_append_text(manifest, sizeof(manifest), &position,
								   "name = Demo\n");
			(void)test_build_dep_line(line, valid_names[i],
									  "https://host/repo");
			(void)test_append_text(manifest, sizeof(manifest), &position, line);
			case_reset_text(&fixture, manifest);
			error = fun_manifest_remove_dependency(&fixture.config,
												   valid_names[i], &diagnostic);
			test_expect_error(error, FUN_MANIFEST_OK,
							  "remove valid package name");
			test_expect_file_text("remove valid name bytes", "name = Demo\n");
			TestEntryLog log = { 0 };
			FunManifestError read_error = fun_manifest_read(
				&fixture.config, test_log_entry, &log, &diagnostic);
			test_expect_error(read_error, FUN_MANIFEST_OK,
							  "removed valid name re-reads");
			test_check(log.delivered == 1 &&
						   log.kinds[0] == FUN_MANIFEST_ENTRY_SETTING &&
						   test_streq(log.keys[0], "name"),
					   "removed valid name entry gone",
					   "re-read entries mismatch");
			case_end(&fixture);
		}
	}

	{
		char name[256];
		char manifest[1024];
		char line[512];
		size_t position = 0;
		(void)test_fill_bytes(name, 255, (unsigned char)'a');
		name[255] = '\0';
		(void)test_append_text(manifest, sizeof(manifest), &position,
							   "name = Demo\n");
		(void)test_build_dep_line(line, name, "https://host/repo");
		(void)test_append_text(manifest, sizeof(manifest), &position, line);
		case_reset_text(&fixture, manifest);
		error =
			fun_manifest_remove_dependency(&fixture.config, name, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK, "remove 255-byte name");
		test_expect_file_text("remove 255-byte name bytes", "name = Demo\n");
		TestEntryLog log = { 0 };
		FunManifestError read_error = fun_manifest_read(
			&fixture.config, test_log_entry, &log, &diagnostic);
		test_expect_error(read_error, FUN_MANIFEST_OK,
						  "removed 255-byte name re-reads");
		test_check(log.delivered == 1, "removed 255-byte name entry gone",
				   "re-read entries mismatch");
		case_end(&fixture);
	}

	{
		const char *manifest = "name = Demo\ndep = https://host/repo\n";
		case_reset_text(&fixture, manifest);
		error = fun_manifest_remove_dependency(&fixture.config, "missing",
											   &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
						  "remove missing dependency rejected");
		test_expect_diag_name("remove missing diagnostic", &diagnostic,
							  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0,
							  "missing", test_len("missing"));
		test_expect_file_text("remove missing file unchanged", manifest);
		case_end(&fixture);
	}

	case_reset_text(&fixture, "name = Demo\ndep = https://host/repo\n");
	error =
		fun_manifest_remove_dependency(&fixture.config, "name", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NAME_IS_SETTING,
					  "remove setting rejected");
	test_expect_diag_name("remove setting diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_NAME_IS_SETTING, 0, "name",
						  test_len("name"));
	test_expect_file_text("remove setting file unchanged",
						  "name = Demo\ndep = https://host/repo\n");
	case_end(&fixture);

	test_remove_invalid_requested_names();

	case_reset_text(&fixture, "name = Demo\ndep = local\n");
	error = fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
	test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				   diagnostic.line == 2 && test_streq(diagnostic.key, "dep") &&
				   test_streq(diagnostic.value, "local") &&
				   diagnostic.spec_error == FUN_DEP_SPEC_ERR_MISSING_SCHEME,
			   "remove invalid existing manifest rejected",
			   "existing manifest error mismatch");
	test_expect_file_text("remove invalid manifest unchanged",
						  "name = Demo\ndep = local\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\ndep = local\n");
	error =
		fun_manifest_remove_dependency(&fixture.config, "name", &diagnostic);
	test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				   diagnostic.line == 2 && test_streq(diagnostic.key, "dep"),
			   "remove setting in invalid manifest reports manifest error",
			   "precedence mismatch");
	error =
		fun_manifest_remove_dependency(&fixture.config, "missing", &diagnostic);
	test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				   diagnostic.line == 2 && test_streq(diagnostic.key, "dep"),
			   "remove missing in invalid manifest reports manifest error",
			   "precedence mismatch");
	test_expect_file_text("remove precedence invalid manifest unchanged",
						  "name = Demo\ndep = local\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\ndep = https://host/repo\n");
	error =
		fun_manifest_remove_dependency(&fixture.config, "version", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NAME_IS_SETTING,
					  "remove absent setting reports NAME_IS_SETTING");
	test_expect_diag_name("remove absent setting diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_NAME_IS_SETTING, 0, "version",
						  test_len("version"));
	test_expect_file_text("remove absent setting file unchanged",
						  "name = Demo\ndep = https://host/repo\n");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\ndep = https://host/repo\n");
	error = fun_manifest_remove_dependency(NULL, "dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "remove NULL config rejected");
	test_expect_diag_plain("remove NULL config diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	error = fun_manifest_remove_dependency(&fixture.config, NULL, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "remove NULL name rejected");
	test_expect_diag_plain("remove NULL name diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	test_expect_file_text("remove NULL arguments file unchanged",
						  "name = Demo\ndep = https://host/repo\n");
	case_end(&fixture);

	case_reset_text(&fixture, NULL);
	error = fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
					  "remove missing manifest reports dependency missing");
	test_expect_diag_name("remove missing manifest diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0, "dep",
						  test_len("dep"));
	test_expect_absent("remove missing manifest does not create it");
	case_end(&fixture);

	case_reset_text(&fixture, NULL);
	error = fun_manifest_remove_dependency(&fixture.config, NULL, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "remove NULL name on missing manifest rejected first");
	test_expect_diag_plain("remove NULL name missing diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	test_expect_absent("remove NULL name does not create manifest");
	case_end(&fixture);

	case_reset_directory(&fixture);
	error = fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
					  "remove directory target reports dependency missing");
	test_expect_diag_name("remove directory target diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0, "dep",
						  test_len("dep"));
	test_expect_directory("remove directory target unchanged");
	case_end(&fixture);

	for (int mode = 1; mode <= 2; mode++) {
		const char *manifest = "name = Demo\ndep = https://host/repo\n";
		case_reset_text(&fixture, manifest);
		StringResult opened = fun_config_get_string(&fixture.config, "name");
		test_check(
			fun_error_is_ok(opened.error) && test_streq(opened.value, "Demo"),
			"open lazy stream for remove close-failure test", "getter failed");
		fun_config_test_set_close_failure(mode, 1, ERROR_RESULT_FILE_IO_FAILED);
		error =
			fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_WRITE,
						  "remove lazy close failure maps CONFIG_WRITE");
		test_expect_diag_plain("remove close failure diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_CONFIG_WRITE);
		test_expect_file_text(
			"remove close failure no rollback complete result",
			"name = Demo\n");
		case_end(&fixture);
	}
}

static void test_expect_structural_diag(const char *label,
										const FunManifestDiagnostic *diagnostic,
										FunManifestError expected_error,
										size_t expected_line,
										const char *expected_key,
										int expect_key)
{
	test_check(diagnostic->error == expected_error, label,
			   "diagnostic error mismatch");
	test_check(diagnostic->line == expected_line, label,
			   "diagnostic line mismatch");
	test_check(diagnostic->spec_error == FUN_DEP_SPEC_OK, label,
			   "diagnostic spec_error should be OK");
	if (expect_key) {
		size_t key_length = test_len(expected_key);
		test_check(
			diagnostic->has_key && diagnostic->key_length == key_length &&
				test_bytes_eq(diagnostic->key, expected_key, key_length) &&
				diagnostic->key[key_length] == '\0',
			label, "diagnostic key mismatch");
	} else {
		test_check(!diagnostic->has_key && diagnostic->key_length == 0, label,
				   "diagnostic key should be absent");
	}
	test_check(!diagnostic->has_value && diagnostic->value_length == 0, label,
			   "diagnostic value should be absent");
}

static void test_case_sensitive_existing_names(void)
{
	TestFixture fixture = { 0 };
	FunManifestDiagnostic diagnostic;
	const char *manifest = "name = Demo\ndep = https://host/repo\n";

	case_reset_text(&fixture, manifest);
	FunManifestError error = fun_manifest_add_dependency(
		&fixture.config, "Dep", "https://host/other@v1", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK,
					  "add case-variant dependency appends");
	test_expect_file_text("add case-variant appended bytes",
						  "name = Demo\n"
						  "dep = https://host/repo\n"
						  "Dep = https://host/other@v1\n");
	case_end(&fixture);

	case_reset_text(&fixture, manifest);
	error = fun_manifest_update_dependency(&fixture.config, "Dep",
										   "https://host/new@v2", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
					  "update case-variant dependency not found");
	test_expect_diag_name("update case-variant diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0, "Dep",
						  test_len("Dep"));
	test_expect_file_text("update case-variant file unchanged", manifest);
	case_end(&fixture);

	case_reset_text(&fixture, manifest);
	error = fun_manifest_remove_dependency(&fixture.config, "Dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
					  "remove case-variant dependency not found");
	test_expect_diag_name("remove case-variant diagnostic", &diagnostic,
						  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND, 0, "Dep",
						  test_len("Dep"));
	test_expect_file_text("remove case-variant file unchanged", manifest);
	case_end(&fixture);
}

static void test_edit_structural_invalid_manifests(void)
{
	TestFixture fixture = { 0 };
	FunManifestDiagnostic diagnostic;
	FunManifestError error;
	const char *duplicate_manifest = "name = Demo\ndep = https://host/old\n"
									 "dep = https://host/new\n";
	const char *malformed_manifest = "name = Demo\nbroken line\n";

	case_reset_text(&fixture, duplicate_manifest);
	error = fun_manifest_update_dependency(&fixture.config, "dep",
										   "https://host/newer", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DUPLICATE_KEY,
					  "update duplicate manifest rejected");
	test_expect_structural_diag("update duplicate manifest diagnostic",
								&diagnostic, FUN_MANIFEST_ERR_DUPLICATE_KEY, 3,
								"dep", 1);
	test_expect_file_text("update duplicate manifest unchanged",
						  duplicate_manifest);
	case_end(&fixture);

	case_reset_text(&fixture, duplicate_manifest);
	error = fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_DUPLICATE_KEY,
					  "remove duplicate manifest rejected");
	test_expect_structural_diag("remove duplicate manifest diagnostic",
								&diagnostic, FUN_MANIFEST_ERR_DUPLICATE_KEY, 3,
								"dep", 1);
	test_expect_file_text("remove duplicate manifest unchanged",
						  duplicate_manifest);
	case_end(&fixture);

	case_reset_text(&fixture, malformed_manifest);
	error = fun_manifest_update_dependency(&fixture.config, "dep",
										   "https://host/newer", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_MALFORMED_LINE,
					  "update malformed manifest rejected");
	test_expect_structural_diag("update malformed manifest diagnostic",
								&diagnostic, FUN_MANIFEST_ERR_MALFORMED_LINE, 2,
								NULL, 0);
	test_expect_file_text("update malformed manifest unchanged",
						  malformed_manifest);
	case_end(&fixture);

	case_reset_text(&fixture, malformed_manifest);
	error = fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_MALFORMED_LINE,
					  "remove malformed manifest rejected");
	test_expect_structural_diag("remove malformed manifest diagnostic",
								&diagnostic, FUN_MANIFEST_ERR_MALFORMED_LINE, 2,
								NULL, 0);
	test_expect_file_text("remove malformed manifest unchanged",
						  malformed_manifest);
	case_end(&fixture);

	{
		char line[2400];
		const char *base = "dep = https://host/repo";
		size_t base_length = test_len(base);
		size_t target = 2372;
		(void)fun_memory_copy((void *)base, line, base_length);
		(void)test_fill_bytes(line + base_length, target - base_length,
							  (unsigned char)' ');
		line[target] = '\n';

		case_reset_bytes(&fixture, line, target + 1);
		error = fun_manifest_update_dependency(
			&fixture.config, "dep", "https://host/newer", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_LINE_TOO_LONG,
						  "update overlong manifest rejected");
		test_expect_structural_diag("update overlong manifest diagnostic",
									&diagnostic, FUN_MANIFEST_ERR_LINE_TOO_LONG,
									1, NULL, 0);
		test_expect_file_equals("update overlong manifest unchanged", line,
								target + 1);
		case_end(&fixture);

		case_reset_bytes(&fixture, line, target + 1);
		error =
			fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_LINE_TOO_LONG,
						  "remove overlong manifest rejected");
		test_expect_structural_diag("remove overlong manifest diagnostic",
									&diagnostic, FUN_MANIFEST_ERR_LINE_TOO_LONG,
									1, NULL, 0);
		test_expect_file_equals("remove overlong manifest unchanged", line,
								target + 1);
		case_end(&fixture);
	}
}

/* ---------------------------------------------------------------------
 * Task 4.1: initial template renderer
 * --------------------------------------------------------------------- */

static const char *const k_render_prefix = "name = Demo\n"
										   "version = 1.0\n"
										   "description = Demo project\n"
										   "entry = src/main.c\n"
										   "output = out\n"
										   "standard = c17\n"
										   "flags = -O2\n"
										   "cpu = x86_64\n"
										   "\n"
										   "; dependencies\n";

static FunManifestSettings test_default_settings(void)
{
	FunManifestSettings settings;
	settings.name = "Demo";
	settings.version = "1.0";
	settings.description = "Demo project";
	settings.entry = "src/main.c";
	settings.output = "out";
	settings.standard = "c17";
	settings.flags = "-O2";
	settings.cpu = "x86_64";
	return settings;
}

static void test_expect_render_failure(
	const char *label, FunManifestError actual, FunManifestError expected,
	const FunManifestDiagnostic *diagnostic, size_t expected_line,
	const char *expected_key, size_t expected_key_length,
	int expect_key_present, const char *expected_value,
	size_t expected_value_length, int expect_value_present,
	FunDepSpecError expected_spec_error, size_t output_length,
	const char *output, size_t output_size)
{
	test_check(actual == expected, label, "result code mismatch");
	test_check(diagnostic->error == expected, label,
			   "diagnostic error mismatch");
	test_check(diagnostic->line == expected_line, label,
			   "diagnostic line mismatch");
	test_check(diagnostic->spec_error == expected_spec_error, label,
			   "diagnostic spec_error mismatch");
	if (expect_key_present) {
		test_check(diagnostic->has_key &&
					   diagnostic->key_length == expected_key_length &&
					   test_bytes_eq(diagnostic->key, expected_key,
									 expected_key_length) &&
					   diagnostic->key[expected_key_length] == '\0',
				   label, "diagnostic key mismatch");
	} else {
		test_check(!diagnostic->has_key, label,
				   "diagnostic key should be absent");
	}
	if (expect_value_present) {
		test_check(diagnostic->has_value &&
					   diagnostic->value_length == expected_value_length &&
					   test_bytes_eq(diagnostic->value, expected_value,
									 expected_value_length) &&
					   diagnostic->value[expected_value_length] == '\0',
				   label, "diagnostic value mismatch");
	} else {
		test_check(!diagnostic->has_value &&
					   diagnostic->value_length == expected_value_length,
				   label, "diagnostic value should be absent with full length");
	}
	test_check(output_length == 0, label, "output_length should be reset to 0");
	test_check(test_buffer_is_byte(output, output_size, 0x5A), label,
			   "output buffer should be unchanged");
}

static void test_render_exact_and_digest(void)
{
	FunManifestSettings settings = test_default_settings();
	char expected[1024];
	size_t expected_position = 0;
	(void)test_append_text(expected, sizeof(expected), &expected_position,
						   k_render_prefix);
	(void)test_append_text(
		expected, sizeof(expected), &expected_position,
		"fundamental = github://nebojsa-simic/fundamental@v0.3.1#sha256=");
	(void)test_append_text(expected, sizeof(expected), &expected_position,
						   DIGEST_LOWER);
	(void)test_append_text(expected, sizeof(expected), &expected_position,
						   "\nmylib = git://host/lib@v1\n"
						   "data = file://../shared\n");
	FunManifestDependencySpec dependencies[] = {
		{ "fundamental",
		  "github://nebojsa-simic/fundamental@v0.3.1#sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" },
		{ "mylib", "git://host/lib@v1" },
		{ "data", "file://../shared" },
	};
	char output[1024];
	size_t output_length = 999;
	FunManifestDiagnostic diagnostic;
	FunManifestError error = fun_manifest_render(&settings, dependencies, 3,
												 output, sizeof(output),
												 &output_length, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "render exact template");
	test_check(output_length == test_len(expected) &&
				   test_bytes_eq(output, expected, output_length) &&
				   output[output_length] == '\0',
			   "render exact template bytes", "template bytes mismatch");
	test_check(diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				   !diagnostic.has_key && !diagnostic.has_value &&
				   diagnostic.spec_error == FUN_DEP_SPEC_OK &&
				   diagnostic.key_length == 0 && diagnostic.value_length == 0,
			   "render success diagnostic cleared", "diagnostic not cleared");

	char zero_expected[512];
	size_t zero_position = 0;
	(void)test_append_text(zero_expected, sizeof(zero_expected), &zero_position,
						   k_render_prefix);
	output_length = 999;
	error = fun_manifest_render(&settings, NULL, 0, output, sizeof(output),
								&output_length, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "render zero dependencies");
	test_check(output_length == test_len(zero_expected) &&
				   test_bytes_eq(output, zero_expected, output_length) &&
				   output[output_length] == '\0',
			   "render zero dependencies bytes",
			   "zero dependency bytes mismatch");

	{
		char spec[256];
		size_t spec_position = 0;
		char digest_expected[1024];
		size_t digest_position = 0;
		(void)test_append_text(spec, sizeof(spec), &spec_position,
							   "github://Owner/Repo@V1#sha256=");
		(void)test_append_text(spec, sizeof(spec), &spec_position,
							   DIGEST_UPPER);
		(void)test_append_text(digest_expected, sizeof(digest_expected),
							   &digest_position, k_render_prefix);
		(void)test_append_text(digest_expected, sizeof(digest_expected),
							   &digest_position,
							   "dep = github://Owner/Repo@V1#sha256=");
		(void)test_append_text(digest_expected, sizeof(digest_expected),
							   &digest_position, DIGEST_LOWER);
		(void)test_append_text(digest_expected, sizeof(digest_expected),
							   &digest_position, "\n");
		FunManifestDependencySpec dependency = { "dep", spec };
		output_length = 999;
		error = fun_manifest_render(&settings, &dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "render canonicalizes uppercase digest");
		test_check(output_length == test_len(digest_expected) &&
					   test_bytes_eq(output, digest_expected, output_length) &&
					   output[output_length] == '\0',
				   "render canonical digest bytes", "digest template mismatch");
	}

	{
		FunManifestSettings empty_settings = test_default_settings();
		empty_settings.description = "";
		empty_settings.flags = "";
		char empty_expected[512];
		size_t empty_position = 0;
		(void)test_append_text(empty_expected, sizeof(empty_expected),
							   &empty_position,
							   "name = Demo\n"
							   "version = 1.0\n"
							   "description = \n"
							   "entry = src/main.c\n"
							   "output = out\n"
							   "standard = c17\n"
							   "flags = \n"
							   "cpu = x86_64\n"
							   "\n"
							   "; dependencies\n");
		output_length = 999;
		error = fun_manifest_render(&empty_settings, NULL, 0, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "render empty setting values");
		test_check(output_length == test_len(empty_expected) &&
					   test_bytes_eq(output, empty_expected, output_length) &&
					   output[output_length] == '\0',
				   "render empty setting values bytes",
				   "empty template mismatch");
	}

	{
		FunManifestSettings quoted = test_default_settings();
		quoted.name = "\"foo\"";
		char quoted_expected[512];
		size_t quoted_position = 0;
		(void)test_append_text(quoted_expected, sizeof(quoted_expected),
							   &quoted_position,
							   "name = \"\"foo\"\"\n"
							   "version = 1.0\n"
							   "description = Demo project\n"
							   "entry = src/main.c\n"
							   "output = out\n"
							   "standard = c17\n"
							   "flags = -O2\n"
							   "cpu = x86_64\n"
							   "\n"
							   "; dependencies\n");
		output_length = 999;
		error = fun_manifest_render(&quoted, NULL, 0, output, sizeof(output),
									&output_length, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "render quote-wrapped setting");
		test_check(output_length == test_len(quoted_expected) &&
					   test_bytes_eq(output, quoted_expected, output_length) &&
					   output[output_length] == '\0',
				   "render quote-wrapped setting bytes",
				   "quote-wrapped template mismatch");
		TestFixture fixture = { 0 };
		case_reset_bytes(&fixture, output, output_length);
		StringResult got = fun_config_get_string(&fixture.config, "name");
		test_check(fun_error_is_ok(got.error) &&
					   test_streq(got.value, "\"foo\""),
				   "quote-wrapped setting reads back original",
				   "config reader value mismatch");
		case_end(&fixture);
	}
}

static void test_render_valid_names(void)
{
	char name[256];
	(void)test_fill_bytes(name, 255, (unsigned char)'a');
	name[255] = '\0';
	const char *names[] = { "a", "my-lib", ".hidden", name };
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		FunManifestSettings settings = test_default_settings();
		FunManifestDependencySpec dependency = { names[i],
												 "https://host/repo" };
		char expected[1024];
		size_t expected_position = 0;
		char line[512];
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   k_render_prefix);
		(void)test_build_dep_line(line, names[i], "https://host/repo");
		(void)test_append_text(expected, sizeof(expected), &expected_position,
							   line);
		char output[1024];
		size_t output_length = 999;
		FunManifestDiagnostic diagnostic;
		FunManifestError error =
			fun_manifest_render(&settings, &dependency, 1, output,
								sizeof(output), &output_length, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "render valid dependency name");
		test_check(output_length == test_len(expected) &&
					   test_bytes_eq(output, expected, output_length) &&
					   output[output_length] == '\0',
				   "render valid dependency name bytes",
				   "rendered name template mismatch");
	}
	FunManifestSettings settings = test_default_settings();
	FunManifestDependencySpec dependencies[4] = {
		{ "a", "https://host/a" },
		{ "my-lib", "https://host/b" },
		{ ".hidden", "https://host/c" },
		{ name, "https://host/d" },
	};
	char output[1024];
	size_t output_length = 999;
	FunManifestDiagnostic diagnostic;
	FunManifestError error = fun_manifest_render(&settings, dependencies, 4,
												 output, sizeof(output),
												 &output_length, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK,
					  "render multiple valid dependency names");
}

static void test_render_value_max_boundary(void)
{
	FunManifestSettings settings = test_default_settings();
	char output[8192];
	size_t output_length = 999;
	FunManifestDiagnostic diagnostic;

	char long_value[2049];
	(void)test_fill_bytes(long_value, 2048, (unsigned char)'a');
	long_value[2048] = '\0';
	settings.description = long_value;
	FunManifestError error = fun_manifest_render(&settings, NULL, 0, output,
												 sizeof(output), &output_length,
												 &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK,
					  "render exact 2048-byte setting value accepted");
	test_check(output_length > 2048 && output[output_length] == '\0' &&
				   fun_string_index_of(output, long_value, 0) >= 0,
			   "render exact 2048-byte setting value bytes",
			   "rendered setting value missing");

	char spec[2049];
	const char *prefix = "https://example.com/";
	size_t prefix_length = test_len(prefix);
	(void)fun_memory_copy((void *)prefix, spec, prefix_length);
	(void)test_fill_bytes(spec + prefix_length, 2048 - prefix_length,
						  (unsigned char)'a');
	spec[2048] = '\0';
	FunManifestSettings base_settings = test_default_settings();
	FunManifestDependencySpec dependency = { "longdep", spec };
	output_length = 999;
	error = fun_manifest_render(&base_settings, &dependency, 1, output,
								sizeof(output), &output_length, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK,
					  "render exact 2048-byte dependency value accepted");
	test_check(output_length > 2048 && output[output_length] == '\0' &&
				   fun_string_index_of(output, spec, 0) >= 0,
			   "render exact 2048-byte dependency value bytes",
			   "rendered dependency value missing");
}

static void test_render_rejections(void)
{
	FunManifestSettings settings = test_default_settings();
	char output[512];
	FunManifestDiagnostic diagnostic;
	FunManifestError error;

	for (size_t i = 0; i < sizeof(g_invalid_request_names) /
							   sizeof(g_invalid_request_names[0]);
		 i++) {
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependency = { g_invalid_request_names[i],
												 "https://host/repo" };
		size_t output_length = 999;
		error = fun_manifest_render(&settings, &dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure(
			"render invalid dependency name rejected", error,
			FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME, &diagnostic, 11,
			g_invalid_request_names[i], test_len(g_invalid_request_names[i]), 1,
			NULL, 0, 0, FUN_DEP_SPEC_OK, output_length, output, sizeof(output));
	}

	{
		char name[257];
		(void)test_fill_bytes(name, 256, (unsigned char)'n');
		name[256] = '\0';
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependency = { name, "https://host/repo" };
		size_t output_length = 999;
		error = fun_manifest_render(&settings, &dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure("render 256-byte dependency name rejected",
								   error,
								   FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
								   &diagnostic, 11, name, 256, 1, NULL, 0, 0,
								   FUN_DEP_SPEC_OK, output_length, output,
								   sizeof(output));
	}

	{
		char second_name[257];
		(void)test_fill_bytes(second_name, 256, (unsigned char)'n');
		second_name[256] = '\0';
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependencies[2] = {
			{ "ok", "https://host/ok" }, { second_name, "https://host/repo" }
		};
		size_t output_length = 999;
		error = fun_manifest_render(&settings, dependencies, 2, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure("render second dependency invalid name line",
								   error,
								   FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
								   &diagnostic, 12, second_name, 256, 1, NULL,
								   0, 0, FUN_DEP_SPEC_OK, output_length, output,
								   sizeof(output));
	}

	{
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependency = { "bad", "file:///opt/lib " };
		size_t output_length = 999;
		error = fun_manifest_render(&settings, &dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure(
			"render first dependency unrepresentable spec rejected", error,
			FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE, &diagnostic, 11, "bad",
			3, 1, "file:///opt/lib ", test_len("file:///opt/lib "), 1,
			FUN_DEP_SPEC_OK, output_length, output, sizeof(output));
	}

	{
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependency = { "dep", "local" };
		size_t output_length = 999;
		error = fun_manifest_render(&settings, &dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure(
			"render first dependency invalid spec rejected", error,
			FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC, &diagnostic, 11, "dep", 3,
			1, "local", 5, 1, FUN_DEP_SPEC_ERR_MISSING_SCHEME, output_length,
			output, sizeof(output));
	}

	{
		char spec[2100];
		const char *prefix = "https://example.com/";
		size_t prefix_length = test_len(prefix);
		size_t path_length = 2030;
		(void)fun_memory_copy((void *)prefix, spec, prefix_length);
		(void)test_fill_bytes(spec + prefix_length, path_length,
							  (unsigned char)'a');
		spec[prefix_length + path_length] = '\0';
		size_t canonical_length = prefix_length + path_length;
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependency = { "longdep", spec };
		size_t output_length = 999;
		error = fun_manifest_render(&settings, &dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure(
			"render first dependency overlong spec rejected", error,
			FUN_MANIFEST_ERR_VALUE_TOO_LONG, &diagnostic, 11, "longdep",
			test_len("longdep"), 1, NULL, canonical_length, 0, FUN_DEP_SPEC_OK,
			output_length, output, sizeof(output));
	}

	{
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependencies[2] = {
			{ "ok", "https://host/ok" }, { "bad", "file:///opt/lib " }
		};
		size_t output_length = 999;
		error = fun_manifest_render(&settings, dependencies, 2, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure(
			"render unrepresentable dependency spec rejected", error,
			FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE, &diagnostic, 12, "bad",
			3, 1, "file:///opt/lib ", test_len("file:///opt/lib "), 1,
			FUN_DEP_SPEC_OK, output_length, output, sizeof(output));
	}

	{
		char spec[2100];
		const char *prefix = "https://example.com/";
		size_t prefix_length = test_len(prefix);
		size_t path_length = 2030;
		(void)fun_memory_copy((void *)prefix, spec, prefix_length);
		(void)test_fill_bytes(spec + prefix_length, path_length,
							  (unsigned char)'a');
		spec[prefix_length + path_length] = '\0';
		size_t canonical_length = prefix_length + path_length;
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependencies[2] = {
			{ "ok", "https://host/ok" }, { "longdep", spec }
		};
		size_t output_length = 999;
		error = fun_manifest_render(&settings, dependencies, 2, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure("render overlong dependency spec rejected",
								   error, FUN_MANIFEST_ERR_VALUE_TOO_LONG,
								   &diagnostic, 12, "longdep",
								   test_len("longdep"), 1, NULL,
								   canonical_length, 0, FUN_DEP_SPEC_OK,
								   output_length, output, sizeof(output));
	}

	{
		static const char *const bad_values[] = {
			"\r", "a\nb", " lead", "trail ", "\tlead", "trail\t",
		};
		for (size_t i = 0; i < sizeof(bad_values) / sizeof(bad_values[0]);
			 i++) {
			FunManifestSettings bad_settings = test_default_settings();
			bad_settings.description = bad_values[i];
			(void)test_fill_bytes(output, sizeof(output), 0x5A);
			size_t output_length = 999;
			error = fun_manifest_render(&bad_settings, NULL, 0, output,
										sizeof(output), &output_length,
										&diagnostic);
			test_expect_render_failure(
				"render invalid setting value rejected", error,
				FUN_MANIFEST_ERR_INVALID_SETTING_VALUE, &diagnostic, 3,
				"description", test_len("description"), 1, bad_values[i],
				test_len(bad_values[i]), 1, FUN_DEP_SPEC_OK, output_length,
				output, sizeof(output));
		}
		for (size_t index = 0; index < 8; index++) {
			FunManifestSettings bad_settings = test_default_settings();
			String *fields[8] = {
				&bad_settings.name,		   &bad_settings.version,
				&bad_settings.description, &bad_settings.entry,
				&bad_settings.output,	   &bad_settings.standard,
				&bad_settings.flags,	   &bad_settings.cpu
			};
			*fields[index] = " bad";
			(void)test_fill_bytes(output, sizeof(output), 0x5A);
			size_t output_length = 999;
			error = fun_manifest_render(&bad_settings, NULL, 0, output,
										sizeof(output), &output_length,
										&diagnostic);
			const char *key = fun_manifest_setting_key(index);
			test_expect_render_failure(
				"render setting rejection line mapping", error,
				FUN_MANIFEST_ERR_INVALID_SETTING_VALUE, &diagnostic, index + 1,
				key, test_len(key), 1, " bad", 4, 1, FUN_DEP_SPEC_OK,
				output_length, output, sizeof(output));
		}
	}

	{
		char long_value[2050];
		(void)test_fill_bytes(long_value, 2049, (unsigned char)'a');
		long_value[2049] = '\0';
		FunManifestSettings bad_settings = test_default_settings();
		bad_settings.output = long_value;
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		size_t output_length = 999;
		error = fun_manifest_render(&bad_settings, NULL, 0, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure("render overlong setting value rejected",
								   error, FUN_MANIFEST_ERR_VALUE_TOO_LONG,
								   &diagnostic, 5, "output", 6, 1, NULL, 2049,
								   0, FUN_DEP_SPEC_OK, output_length, output,
								   sizeof(output));
	}

	{
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependency = { "name", "https://host/repo" };
		size_t output_length = 999;
		error = fun_manifest_render(&settings, &dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure("render setting-name collision rejected",
								   error, FUN_MANIFEST_ERR_NAME_IS_SETTING,
								   &diagnostic, 11, "name", 4, 1, NULL, 0, 0,
								   FUN_DEP_SPEC_OK, output_length, output,
								   sizeof(output));
	}

	{
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependencies[2] = { { "a", "https://host/a" },
													  { "a", "local" } };
		size_t output_length = 999;
		error = fun_manifest_render(&settings, dependencies, 2, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure("render duplicate dependency name rejected",
								   error, FUN_MANIFEST_ERR_DUPLICATE_NAME,
								   &diagnostic, 12, "a", 1, 1, NULL, 0, 0,
								   FUN_DEP_SPEC_OK, output_length, output,
								   sizeof(output));
	}

	{
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		FunManifestDependencySpec dependencies[2] = {
			{ "ok", "https://host/ok" }, { "dep", "local" }
		};
		size_t output_length = 999;
		error = fun_manifest_render(&settings, dependencies, 2, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_expect_render_failure("render invalid dependency spec rejected",
								   error,
								   FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
								   &diagnostic, 12, "dep", 3, 1, "local", 5, 1,
								   FUN_DEP_SPEC_ERR_MISSING_SCHEME,
								   output_length, output, sizeof(output));
	}
}

/* ---------------------------------------------------------------------
 * Task 4.2: renderer buffer contract and NULL arguments
 * --------------------------------------------------------------------- */

static void test_render_buffer_contract(void)
{
	FunManifestSettings settings = test_default_settings();
	FunManifestDependencySpec dependency = { "dep", "https://host/repo" };
	char expected[1024];
	size_t expected_position = 0;
	char line[256];
	(void)test_append_text(expected, sizeof(expected), &expected_position,
						   k_render_prefix);
	(void)test_build_dep_line(line, "dep", "https://host/repo");
	(void)test_append_text(expected, sizeof(expected), &expected_position,
						   line);
	FunManifestDiagnostic diagnostic;
	size_t required = 0;
	FunManifestError error = fun_manifest_render(
		&settings, &dependency, 1, NULL, 0, &required, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_BUFFER_TOO_SMALL,
					  "render NULL-output length query");
	test_check(required == test_len(expected),
			   "render length query required length",
			   "required length mismatch");
	test_expect_diag_plain("render length query diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_BUFFER_TOO_SMALL);

	char output[1024];
	(void)test_fill_bytes(output, sizeof(output), 0x5A);
	size_t output_length = 999;
	error = fun_manifest_render(&settings, &dependency, 1, output, required + 1,
								&output_length, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "render exact-size success");
	test_check(output_length == required &&
				   test_bytes_eq(output, expected, required) &&
				   output[required] == '\0',
			   "render exact-size bytes", "exact-size output mismatch");

	for (size_t size = 0; size <= required; size++) {
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		output_length = 999;
		error = fun_manifest_render(&settings, &dependency, 1, output, size,
									&output_length, &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_BUFFER_TOO_SMALL &&
					   output_length == required,
				   "render undersized buffer reports BUFFER_TOO_SMALL",
				   "error or required length mismatch");
		test_expect_diag_plain("render undersized diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_BUFFER_TOO_SMALL);
		test_check(test_buffer_is_byte(output, sizeof(output), 0x5A),
				   "render undersized buffer unchanged",
				   "partial bytes written");
	}

	(void)test_fill_bytes(output, sizeof(output), 0x5A);
	output_length = 999;
	error = fun_manifest_render(&settings, &dependency, 1, NULL, 10,
								&output_length, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "render NULL output nonzero size rejected");
	test_expect_diag_plain("render NULL output nonzero diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	test_check(output_length == 0, "render NULL output nonzero resets length",
			   "output_length not reset");

	(void)test_fill_bytes(output, sizeof(output), 0x5A);
	output_length = 999;
	error = fun_manifest_render(&settings, &dependency, 1, output,
								sizeof(output), NULL, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "render NULL output_length rejected");
	test_expect_diag_plain("render NULL output_length diagnostic", &diagnostic,
						   FUN_MANIFEST_ERR_NULL_ARGUMENT);
	test_check(test_buffer_is_byte(output, sizeof(output), 0x5A),
			   "render NULL output_length writes nothing", "output modified");

	{
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		output_length = 999;
		error = fun_manifest_render(NULL, &dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_check(
			error == FUN_MANIFEST_ERR_NULL_ARGUMENT && output_length == 0,
			"render NULL settings rejected", "error or length reset mismatch");
		test_expect_diag_plain("render NULL settings diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_NULL_ARGUMENT);
		test_check(test_buffer_is_byte(output, sizeof(output), 0x5A),
				   "render NULL settings unchanged", "output modified");
	}

	for (size_t index = 0; index < 8; index++) {
		FunManifestSettings bad_settings = test_default_settings();
		String *fields[8] = { &bad_settings.name,		 &bad_settings.version,
							  &bad_settings.description, &bad_settings.entry,
							  &bad_settings.output,		 &bad_settings.standard,
							  &bad_settings.flags,		 &bad_settings.cpu };
		*fields[index] = NULL;
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		output_length = 999;
		error = fun_manifest_render(&bad_settings, &dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_check(error == FUN_MANIFEST_ERR_NULL_ARGUMENT &&
					   output_length == 0,
				   "render NULL setting field rejected",
				   "error or length reset mismatch");
		test_expect_diag_plain("render NULL setting field diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_NULL_ARGUMENT);
		test_check(test_buffer_is_byte(output, sizeof(output), 0x5A),
				   "render NULL setting field unchanged", "output modified");
	}

	{
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		output_length = 999;
		error = fun_manifest_render(&settings, NULL, 1, output, sizeof(output),
									&output_length, &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_NULL_ARGUMENT &&
					   output_length == 0,
				   "render NULL dependencies with count rejected",
				   "error or length reset mismatch");
		test_expect_diag_plain("render NULL dependencies diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_NULL_ARGUMENT);
		test_check(test_buffer_is_byte(output, sizeof(output), 0x5A),
				   "render NULL dependencies unchanged", "output modified");
	}

	{
		FunManifestDependencySpec bad_dependency = { NULL,
													 "https://host/repo" };
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		output_length = 999;
		error = fun_manifest_render(&settings, &bad_dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_check(error == FUN_MANIFEST_ERR_NULL_ARGUMENT &&
					   output_length == 0,
				   "render dependency NULL name rejected",
				   "error or length reset mismatch");
		test_expect_diag_plain("render dependency NULL name diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_NULL_ARGUMENT);
		test_check(test_buffer_is_byte(output, sizeof(output), 0x5A),
				   "render dependency NULL name unchanged", "output modified");

		bad_dependency.name = "dep";
		bad_dependency.spec = NULL;
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		output_length = 999;
		error = fun_manifest_render(&settings, &bad_dependency, 1, output,
									sizeof(output), &output_length,
									&diagnostic);
		test_check(error == FUN_MANIFEST_ERR_NULL_ARGUMENT &&
					   output_length == 0,
				   "render dependency NULL spec rejected",
				   "error or length reset mismatch");
		test_expect_diag_plain("render dependency NULL spec diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_NULL_ARGUMENT);
		test_check(test_buffer_is_byte(output, sizeof(output), 0x5A),
				   "render dependency NULL spec unchanged", "output modified");
	}

	{
		char zero_expected[512];
		size_t zero_position = 0;
		(void)test_append_text(zero_expected, sizeof(zero_expected),
							   &zero_position, k_render_prefix);
		output_length = 999;
		error = fun_manifest_render(&settings, NULL, 0, output, sizeof(output),
									&output_length, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "render NULL dependencies zero count succeeds");
		test_check(output_length == test_len(zero_expected) &&
					   test_bytes_eq(output, zero_expected, output_length) &&
					   output[output_length] == '\0',
				   "render NULL dependencies zero count bytes",
				   "zero dependency output mismatch");
	}
}

/* ---------------------------------------------------------------------
 * Task 5.1: diagnostics and formatting
 * --------------------------------------------------------------------- */

static void test_expect_format(const char *label,
							   const FunManifestDiagnostic *diagnostic,
							   const char *expected)
{
	char output[1024];
	size_t output_length = 999;
	FunManifestError error = fun_manifest_format_diagnostic(
		diagnostic, output, sizeof(output), &output_length);
	test_check(error == FUN_MANIFEST_OK, label, "format result not OK");
	test_check(output_length == test_len(expected) &&
				   test_bytes_eq(output, expected, output_length) &&
				   output[output_length] == '\0',
			   label, "formatted diagnostic mismatch");
}

static void test_diagnostics_clearing_and_null(void)
{
	TestFixture fixture = { 0 };
	FunManifestDiagnostic diagnostic;

	case_reset_text(&fixture, "name = Demo\n");
	FunManifestError error = fun_manifest_add_dependency(&fixture.config, "dep",
														 "local", &diagnostic);
	test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				   diagnostic.error ==
					   FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				   diagnostic.line == 0 && diagnostic.has_key &&
				   test_streq(diagnostic.key, "dep") && diagnostic.has_value &&
				   test_streq(diagnostic.value, "local") &&
				   diagnostic.spec_error == FUN_DEP_SPEC_ERR_MISSING_SCHEME,
			   "diagnostic populated for add invalid spec",
			   "diagnostic fields mismatch");
	error = fun_manifest_add_dependency(&fixture.config, "dep",
										"https://host/repo", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK,
					  "diagnostic success after prior error");
	test_check(diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				   diagnostic.spec_error == FUN_DEP_SPEC_OK &&
				   !diagnostic.has_key && !diagnostic.has_value &&
				   diagnostic.key_length == 0 && diagnostic.value_length == 0 &&
				   diagnostic.key[0] == '\0' && diagnostic.value[0] == '\0',
			   "success clears prior diagnostic fields",
			   "diagnostic not fully cleared");
	error = fun_manifest_read(&fixture.config, NULL, NULL, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "read success diagnostic");
	test_check(diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				   !diagnostic.has_key && !diagnostic.has_value,
			   "read success clears diagnostic", "diagnostic populated");
	error = fun_manifest_update_dependency(&fixture.config, "dep",
										   "https://host/new", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "update success diagnostic");
	test_check(diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				   !diagnostic.has_key && !diagnostic.has_value,
			   "update success clears diagnostic", "diagnostic populated");
	error = fun_manifest_remove_dependency(&fixture.config, "dep", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "remove success diagnostic");
	test_check(diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				   !diagnostic.has_key && !diagnostic.has_value,
			   "remove success clears diagnostic", "diagnostic populated");
	FunManifestSettings settings = test_default_settings();
	char output[512];
	size_t output_length = 999;
	error = fun_manifest_render(&settings, NULL, 0, output, sizeof(output),
								&output_length, &diagnostic);
	test_expect_error(error, FUN_MANIFEST_OK, "render success diagnostic");
	test_check(diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				   diagnostic.spec_error == FUN_DEP_SPEC_OK &&
				   !diagnostic.has_key && !diagnostic.has_value,
			   "render success clears diagnostic", "diagnostic populated");
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\n");
	error = fun_manifest_add_dependency(&fixture.config, "dep", "local",
										&diagnostic);
	test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				   diagnostic.spec_error == FUN_DEP_SPEC_ERR_MISSING_SCHEME,
			   "arrange stale diagnostic for NOT_FOUND",
			   "diagnostic setup failed");
	case_reset_text(&fixture, NULL);
	error = fun_manifest_add_dependency(&fixture.config, "dep",
										"https://host/repo", &diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NOT_FOUND,
					  "add missing clears stale diagnostic to NOT_FOUND");
	test_expect_diag_plain("stale diagnostic cleared by NOT_FOUND", &diagnostic,
						   FUN_MANIFEST_ERR_NOT_FOUND);
	case_end(&fixture);

	case_reset_text(&fixture, "name = Demo\n");
	error = fun_manifest_add_dependency(&fixture.config, "dep", "local",
										&diagnostic);
	test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
			   "arrange stale diagnostic for NULL_ARGUMENT",
			   "diagnostic setup failed");
	error = fun_manifest_add_dependency(NULL, "dep", "https://host/repo",
										&diagnostic);
	test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
					  "NULL config clears stale diagnostic");
	test_expect_diag_plain("stale diagnostic cleared by NULL_ARGUMENT",
						   &diagnostic, FUN_MANIFEST_ERR_NULL_ARGUMENT);
	error =
		fun_manifest_add_dependency(&fixture.config, "", "local", &diagnostic);
	test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME &&
				   diagnostic.has_key && diagnostic.key_length == 0 &&
				   diagnostic.key[0] == '\0' && !diagnostic.has_value &&
				   diagnostic.spec_error == FUN_DEP_SPEC_OK,
			   "empty requested name diagnostic context",
			   "empty name diagnostic mismatch");
	case_end(&fixture);

	/* NULL diagnostic accepted on all operations without crash. */
	case_reset_text(&fixture, "name = Demo\n");
	test_expect_error(fun_manifest_read(&fixture.config, NULL, NULL, NULL),
					  FUN_MANIFEST_OK, "read NULL diagnostic");
	test_expect_error(fun_manifest_add_dependency(&fixture.config, "dep",
												  "https://host/repo", NULL),
					  FUN_MANIFEST_OK, "add NULL diagnostic");
	test_expect_error(fun_manifest_update_dependency(&fixture.config, "dep",
													 "https://host/new", NULL),
					  FUN_MANIFEST_OK, "update NULL diagnostic");
	test_expect_error(fun_manifest_remove_dependency(&fixture.config, "dep",
													 NULL),
					  FUN_MANIFEST_OK, "remove NULL diagnostic");
	case_reset_text(&fixture, "name = Demo\ndep = local\n");
	test_expect_error(fun_manifest_read(&fixture.config, NULL, NULL, NULL),
					  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
					  "read NULL diagnostic invalid manifest");
	case_reset_text(&fixture, "name = Demo\n");
	test_expect_error(fun_manifest_add_dependency(&fixture.config, "dep",
												  "local", NULL),
					  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
					  "add NULL diagnostic invalid spec");
	test_expect_error(fun_manifest_render(&settings, NULL, 0, output,
										  sizeof(output), &output_length, NULL),
					  FUN_MANIFEST_OK, "render NULL diagnostic");
	FunManifestSettings bad_settings = test_default_settings();
	bad_settings.name = " bad";
	test_expect_error(fun_manifest_render(&bad_settings, NULL, 0, output,
										  sizeof(output), &output_length, NULL),
					  FUN_MANIFEST_ERR_INVALID_SETTING_VALUE,
					  "render NULL diagnostic invalid setting");
	case_reset_text(&fixture, "name = Demo\n");
	test_expect_error(fun_manifest_update_dependency(&fixture.config, "name",
													 "https://host/new", NULL),
					  FUN_MANIFEST_ERR_NAME_IS_SETTING,
					  "update NULL diagnostic setting");
	test_expect_error(fun_manifest_update_dependency(&fixture.config, "missing",
													 "https://host/new", NULL),
					  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
					  "update NULL diagnostic dependency not found");
	test_expect_error(fun_manifest_update_dependency(&fixture.config,
													 "bad/name",
													 "https://host/new", NULL),
					  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
					  "update NULL diagnostic invalid name");
	test_expect_error(
		fun_manifest_remove_dependency(&fixture.config, "name", NULL),
		FUN_MANIFEST_ERR_NAME_IS_SETTING, "remove NULL diagnostic setting");
	test_expect_error(fun_manifest_remove_dependency(&fixture.config, "missing",
													 NULL),
					  FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
					  "remove NULL diagnostic dependency not found");
	test_expect_error(fun_manifest_remove_dependency(&fixture.config,
													 "bad/name", NULL),
					  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
					  "remove NULL diagnostic invalid name");
	case_reset_text(&fixture, "name = Demo\ndep = https://host/repo\n");
	test_expect_error(fun_manifest_update_dependency(&fixture.config, "dep",
													 "local", NULL),
					  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
					  "update NULL diagnostic invalid spec");
	case_reset_text(&fixture, "name = Demo\ndep = local\n");
	test_expect_error(fun_manifest_update_dependency(&fixture.config, "dep",
													 "https://host/new", NULL),
					  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
					  "update NULL diagnostic invalid manifest");
	test_expect_error(fun_manifest_remove_dependency(&fixture.config, "dep",
													 NULL),
					  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
					  "remove NULL diagnostic invalid manifest");
	case_end(&fixture);
}

static void test_diagnostic_copy_boundaries(void)
{
	TestFixture fixture = { 0 };
	FunManifestDiagnostic diagnostic;
	FunManifestError error;

	{
		char name[257];
		(void)test_fill_bytes(name, 256, (unsigned char)'k');
		name[256] = '\0';
		case_reset_text(&fixture, "name = Demo\n");
		error = fun_manifest_add_dependency(&fixture.config, name,
											"https://host/repo", &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME &&
					   diagnostic.has_key && diagnostic.key_length == 256 &&
					   test_bytes_eq(diagnostic.key, name, 256) &&
					   diagnostic.key[256] == '\0',
				   "256-byte key fits diagnostic copy",
				   "256-byte key diagnostic mismatch");
		case_end(&fixture);
	}

	{
		char name[258];
		(void)test_fill_bytes(name, 257, (unsigned char)'k');
		name[257] = '\0';
		case_reset_text(&fixture, "name = Demo\n");
		error = fun_manifest_add_dependency(&fixture.config, name,
											"https://host/repo", &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME &&
					   !diagnostic.has_key && diagnostic.key_length == 257 &&
					   test_buffer_is_byte(diagnostic.key,
										   sizeof(diagnostic.key), 0),
				   "257-byte key not copied with full length",
				   "257-byte key diagnostic mismatch");
		test_expect_format("257-byte key formatter omits key clause",
						   &diagnostic,
						   "fun.ini: Manifest dependency name is invalid");
		case_end(&fixture);
	}

	{
		char spec[2049];
		(void)test_fill_bytes(spec, 2048, (unsigned char)'x');
		spec[2048] = '\0';
		case_reset_text(&fixture, "name = Demo\n");
		error = fun_manifest_add_dependency(&fixture.config, "dep", spec,
											&diagnostic);
		test_check(
			error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				diagnostic.has_key && test_streq(diagnostic.key, "dep") &&
				diagnostic.has_value && diagnostic.value_length == 2048 &&
				test_bytes_eq(diagnostic.value, spec, 2048) &&
				diagnostic.value[2048] == '\0' &&
				diagnostic.spec_error == FUN_DEP_SPEC_ERR_MISSING_SCHEME,
			"2048-byte value fits diagnostic copy",
			"2048-byte value diagnostic mismatch");
		case_end(&fixture);
	}

	{
		char spec[2050];
		(void)test_fill_bytes(spec, 2049, (unsigned char)'x');
		spec[2049] = '\0';
		case_reset_text(&fixture, "name = Demo\n");
		error = fun_manifest_add_dependency(&fixture.config, "dep", spec,
											&diagnostic);
		test_check(
			error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
				diagnostic.has_key && test_streq(diagnostic.key, "dep") &&
				!diagnostic.has_value && diagnostic.value_length == 2049 &&
				test_buffer_is_byte(diagnostic.value, sizeof(diagnostic.value),
									0) &&
				diagnostic.spec_error == FUN_DEP_SPEC_ERR_MISSING_SCHEME,
			"2049-byte value not copied with full length",
			"2049-byte value diagnostic mismatch");
		test_expect_format(
			"2049-byte value formatter omits value clause", &diagnostic,
			"fun.ini: Manifest dependency value is not a valid dependency "
			"specification: key 'dep': Dependency specification is missing "
			"a URL scheme");
		case_end(&fixture);
	}
}

static void test_diagnostic_formatting(void)
{
	{
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, "; line1\n"
								  "name = Demo\n"
								  "\n"
								  "version = 1\n"
								  "fundamental = local\n");
		FunManifestDiagnostic diagnostic;
		FunManifestError error =
			fun_manifest_read(&fixture.config, NULL, NULL, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
						  "read line 5 invalid spec");
		test_expect_format(
			"line-numbered format includes context", &diagnostic,
			"fun.ini:5: Manifest dependency value is not a valid dependency "
			"specification: key 'fundamental': value 'local': Dependency "
			"specification is missing a URL scheme");
		case_end(&fixture);
	}

	{
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, "name = Demo\n");
		FunManifestDiagnostic diagnostic;
		FunManifestError error = fun_manifest_add_dependency(
			&fixture.config, "dep", "local", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
						  "add invalid spec for line-0 formatting");
		test_expect_format(
			"line-0 edit format keeps key/value/spec context", &diagnostic,
			"fun.ini: Manifest dependency value is not a valid dependency "
			"specification: key 'dep': value 'local': Dependency "
			"specification is missing a URL scheme");
		case_end(&fixture);

		case_reset_text(&fixture, "name = Demo\n");
		error = fun_manifest_remove_dependency(&fixture.config, "missing",
											   &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_NOT_FOUND,
						  "remove missing for line-0 key-only format");
		test_expect_format(
			"line-0 key-only format", &diagnostic,
			"fun.ini: Dependency does not exist in the manifest: key "
			"'missing'");
		case_end(&fixture);
	}

	{
		TestFixture fixture = { 0 };
		const char *manifest =
			"a\x01\x1B\x7F\xC3\xA9 = bad\x01\x1B\x7F\xC3\xA9\n";
		case_reset_bytes(&fixture, manifest, test_len(manifest));
		FunManifestDiagnostic diagnostic;
		FunManifestError error =
			fun_manifest_read(&fixture.config, NULL, NULL, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
						  "control-byte key read rejected");
		const char *expected =
			"fun.ini:1: Manifest dependency name is invalid: key "
			"'a\\x01\\x1B\\x7F\xC3\xA9': value "
			"'bad\\x01\\x1B\\x7F\xC3\xA9'";
		test_expect_format("control-byte escaping and UTF-8", &diagnostic,
						   expected);
		char formatted[512];
		size_t formatted_length = 0;
		error = fun_manifest_format_diagnostic(
			&diagnostic, formatted, sizeof(formatted), &formatted_length);
		test_check(
			error == FUN_MANIFEST_OK &&
				!test_text_contains_byte(formatted, (unsigned char)0x01) &&
				!test_text_contains_byte(formatted, (unsigned char)0x1B) &&
				!test_text_contains_byte(formatted, (unsigned char)0x7F),
			"formatted output has no raw control bytes",
			"raw control byte found");
		case_end(&fixture);
	}

	{
		FunManifestDiagnostic diagnostic = { 0 };
		diagnostic.error = FUN_MANIFEST_ERR_NOT_FOUND;
		diagnostic.line = 0;
		test_expect_format("non-line error format", &diagnostic,
						   "fun.ini: Manifest file fun.ini was not found");
	}

	{
		FunManifestDiagnostic diagnostic = { 0 };
		diagnostic.error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
		diagnostic.line = 0;
		diagnostic.spec_error = FUN_DEP_SPEC_ERR_MISSING_SCHEME;
		test_expect_format(
			"spec-error-only format omits key and value clauses", &diagnostic,
			"fun.ini: Manifest dependency value is not a valid dependency "
			"specification: Dependency specification is missing a URL "
			"scheme");
	}

	{
		FunManifestDiagnostic diagnostic = { 0 };
		diagnostic.error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
		diagnostic.line = 3;
		diagnostic.spec_error = FUN_DEP_SPEC_ERR_MISSING_SCHEME;
		diagnostic.has_key = 1;
		diagnostic.key_length = 3;
		(void)fun_string_copy("dep", diagnostic.key, sizeof(diagnostic.key));
		test_expect_format(
			"key and spec-error format omits value clause", &diagnostic,
			"fun.ini:3: Manifest dependency value is not a valid dependency "
			"specification: key 'dep': Dependency specification is missing "
			"a URL scheme");
	}

	{
		FunManifestDiagnostic diagnostic = { 0 };
		diagnostic.error = FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC;
		diagnostic.line = 0;
		diagnostic.spec_error = FUN_DEP_SPEC_OK;
		test_expect_format(
			"spec-error clause omitted when spec_error is OK", &diagnostic,
			"fun.ini: Manifest dependency value is not a valid dependency "
			"specification");
	}

	{
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, "dep = local\n");
		FunManifestDiagnostic diagnostic;
		FunManifestError error =
			fun_manifest_read(&fixture.config, NULL, NULL, &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
				   "arrange diagnostic for formatter buffer tests",
				   "read failed unexpectedly");
		const char *expected =
			"fun.ini:1: Manifest dependency value is not a valid dependency "
			"specification: key 'dep': value 'local': Dependency "
			"specification is missing a URL scheme";
		size_t required = 0;
		FunManifestError format_error =
			fun_manifest_format_diagnostic(&diagnostic, NULL, 0, &required);
		test_expect_error(format_error, FUN_MANIFEST_ERR_BUFFER_TOO_SMALL,
						  "formatter length query");
		test_check(required == test_len(expected),
				   "formatter length query required length",
				   "required length mismatch");
		char output[512];
		for (size_t size = 0; size <= required; size++) {
			(void)test_fill_bytes(output, sizeof(output), 0x5A);
			size_t output_length = 999;
			format_error = fun_manifest_format_diagnostic(&diagnostic, output,
														  size, &output_length);
			test_check(format_error == FUN_MANIFEST_ERR_BUFFER_TOO_SMALL &&
						   output_length == required,
					   "formatter undersized reports required length",
					   "formatter error or length mismatch");
			test_check(test_buffer_is_byte(output, sizeof(output), 0x5A),
					   "formatter undersized writes nothing",
					   "formatter wrote partial bytes");
		}
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		size_t output_length = 999;
		format_error = fun_manifest_format_diagnostic(
			&diagnostic, output, required + 1, &output_length);
		test_check(format_error == FUN_MANIFEST_OK &&
					   output_length == required &&
					   test_bytes_eq(output, expected, required) &&
					   output[required] == '\0',
				   "formatter exact buffer success",
				   "formatter exact output mismatch");
		case_end(&fixture);
	}

	{
		FunManifestDiagnostic diagnostic = { 0 };
		diagnostic.error = FUN_MANIFEST_ERR_NOT_FOUND;
		diagnostic.line = 0;
		char output[256];
		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		size_t output_length = 999;
		FunManifestError error = fun_manifest_format_diagnostic(
			&diagnostic, output, sizeof(output), NULL);
		test_check(error == FUN_MANIFEST_ERR_NULL_ARGUMENT,
				   "formatter NULL output_length rejected", "error mismatch");
		test_check(test_buffer_is_byte(output, sizeof(output), 0x5A),
				   "formatter NULL output_length writes nothing",
				   "output modified");

		(void)test_fill_bytes(output, sizeof(output), 0x5A);
		output_length = 999;
		error = fun_manifest_format_diagnostic(NULL, output, sizeof(output),
											   &output_length);
		test_check(error == FUN_MANIFEST_ERR_NULL_ARGUMENT &&
					   output_length == 0,
				   "formatter NULL diagnostic rejected and resets length",
				   "error or length mismatch");
		test_check(test_buffer_is_byte(output, sizeof(output), 0x5A),
				   "formatter NULL diagnostic writes nothing",
				   "output modified");

		output_length = 999;
		error = fun_manifest_format_diagnostic(&diagnostic, NULL, 10,
											   &output_length);
		test_check(error == FUN_MANIFEST_ERR_NULL_ARGUMENT &&
					   output_length == 0,
				   "formatter NULL output nonzero rejected and resets",
				   "error or length mismatch");

		output_length = 999;
		error = fun_manifest_format_diagnostic(&diagnostic, NULL, 0,
											   &output_length);
		test_check(error == FUN_MANIFEST_ERR_BUFFER_TOO_SMALL &&
					   output_length ==
						   test_len("fun.ini: Manifest file fun.ini was not "
									"found"),
				   "formatter NULL output zero size length query",
				   "length query mismatch");
	}
}

static void test_validate_name_helper(void)
{
	{
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, "name = Demo\n");
		test_expect_error(fun_manifest_validate_name("my-lib"), FUN_MANIFEST_OK,
						  "validate_name valid my-lib");
		test_expect_error(fun_manifest_validate_name(".hidden"),
						  FUN_MANIFEST_OK, "validate_name valid .hidden");
		char name255[256];
		(void)test_fill_bytes(name255, 255, (unsigned char)'a');
		name255[255] = '\0';
		test_expect_error(fun_manifest_validate_name(name255), FUN_MANIFEST_OK,
						  "validate_name valid 255 bytes");
		const char *invalid_names[] = {
			"",			 ".fun-stage", "CON",	 "com1",   "bad/name",
			"bad\\name", "a\x01b",	   "trail.", "trail ", "bad\xFF",
			"a=b",		 ";dep",	   "#dep",	 " dep",   "dep ",
		};
		for (size_t i = 0; i < sizeof(invalid_names) / sizeof(invalid_names[0]);
			 i++) {
			test_expect_error(fun_manifest_validate_name(invalid_names[i]),
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
							  "validate_name invalid rejected");
		}
		char name256[257];
		(void)test_fill_bytes(name256, 256, (unsigned char)'a');
		name256[256] = '\0';
		test_expect_error(fun_manifest_validate_name(name256),
						  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
						  "validate_name overlong rejected");
		test_expect_error(fun_manifest_validate_name(NULL),
						  FUN_MANIFEST_ERR_NULL_ARGUMENT,
						  "validate_name NULL rejected");
		test_expect_file_text("validate_name leaves manifest untouched",
							  "name = Demo\n");
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, NULL);
		test_expect_error(fun_manifest_validate_name(".hidden"),
						  FUN_MANIFEST_OK,
						  "validate_name works with no manifest file");
		test_expect_absent("validate_name creates no manifest");
		case_end(&fixture);
	}
}

static bool test_unavailable_exe_dir(char *out_dir, size_t buf_size,
									 void *context)
{
	(void)out_dir;
	(void)buf_size;
	(void)context;
	return false;
}

static void test_precheck_add(void)
{
	FunManifestDiagnostic diagnostic;
	{
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n";
		case_reset_text(&fixture, manifest);
		(void)test_fill_bytes(&diagnostic, sizeof(diagnostic), 0x5A);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "dep", "github://owner/repo@v1", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_OK,
						  "precheck valid add succeeds");
		test_check(
			diagnostic.error == FUN_MANIFEST_OK && diagnostic.line == 0 &&
				!diagnostic.has_key && !diagnostic.has_value,
			"precheck valid clears diagnostic", "diagnostic not cleared");
		test_expect_file_text("precheck valid leaves manifest byte-identical",
							  manifest);
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n"
							   "existing = https://host/repo\n";
		case_reset_text(&fixture, manifest);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "existing", "https://host/other", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_DEPENDENCY_EXISTS,
						  "precheck duplicate rejected");
		test_expect_diag_name("precheck duplicate diagnostic", &diagnostic,
							  FUN_MANIFEST_ERR_DEPENDENCY_EXISTS, 0, "existing",
							  test_len("existing"));
		test_expect_file_text("precheck duplicate leaves manifest unchanged",
							  manifest);
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n";
		case_reset_text(&fixture, manifest);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "name", "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_NAME_IS_SETTING,
						  "precheck setting name rejected");
		test_expect_diag_name("precheck setting diagnostic", &diagnostic,
							  FUN_MANIFEST_ERR_NAME_IS_SETTING, 0, "name",
							  test_len("name"));
		test_expect_file_text("precheck setting leaves manifest unchanged",
							  manifest);
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n";
		case_reset_text(&fixture, manifest);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, ".fun-stage", "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
						  "precheck invalid name rejected");
		test_expect_diag_name("precheck invalid name diagnostic", &diagnostic,
							  FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME, 0,
							  ".fun-stage", test_len(".fun-stage"));
		test_expect_file_text("precheck invalid name leaves manifest unchanged",
							  manifest);
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n";
		case_reset_text(&fixture, manifest);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "dep", "local", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
						  "precheck invalid spec rejected");
		test_expect_diag_spec_error("precheck invalid spec diagnostic",
									&diagnostic,
									FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
									"dep", "local",
									FUN_DEP_SPEC_ERR_MISSING_SCHEME);
		test_expect_file_text("precheck invalid spec leaves manifest unchanged",
							  manifest);
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n";
		case_reset_text(&fixture, manifest);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "dep", "file:///opt/lib ", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE,
						  "precheck unrepresentable spec rejected");
		test_expect_diag_spec_error("precheck unrepresentable diagnostic",
									&diagnostic,
									FUN_MANIFEST_ERR_INVALID_DEPENDENCY_VALUE,
									"dep", "file:///opt/lib ", FUN_DEP_SPEC_OK);
		test_expect_file_text(
			"precheck unrepresentable leaves manifest unchanged", manifest);
		case_end(&fixture);
	}
	{
		char spec[2100];
		const char *prefix = "https://example.com/";
		size_t prefix_length = test_len(prefix);
		size_t path_length = 2030;
		(void)fun_memory_copy((void *)prefix, spec, prefix_length);
		(void)test_fill_bytes(spec + prefix_length, path_length,
							  (unsigned char)'a');
		spec[prefix_length + path_length] = '\0';
		size_t expected_length = prefix_length + path_length;
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\n";
		case_reset_text(&fixture, manifest);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "dep", spec, &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_VALUE_TOO_LONG,
						  "precheck overlong spec rejected");
		test_expect_diag_value_overlong("precheck overlong spec diagnostic",
										&diagnostic,
										FUN_MANIFEST_ERR_VALUE_TOO_LONG, "dep",
										expected_length);
		test_expect_file_text("precheck overlong leaves manifest unchanged",
							  manifest);
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		const char *manifest = "name = Demo\ndep = local\n";
		case_reset_text(&fixture, manifest);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "newdep", "https://host/repo", &diagnostic);
		test_check(error == FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC &&
					   diagnostic.line == 2 &&
					   test_streq(diagnostic.key, "dep") &&
					   test_streq(diagnostic.value, "local"),
				   "precheck invalid manifest rejected", "error mismatch");
		test_expect_file_text("precheck invalid manifest leaves unchanged",
							  manifest);
		case_end(&fixture);
	}
	/* Target probe: missing, uncaptured, directory, regular file. */
	{
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, NULL);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "dep", "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_NOT_FOUND,
						  "precheck missing target rejected");
		test_expect_diag_plain("precheck missing target diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_NOT_FOUND);
		test_expect_absent("precheck missing target creates nothing");
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		FunConfigInitOps ops = { 0 };
		ops.get_exe_dir = test_unavailable_exe_dir;
		case_reset_seams();
		test_check(test_platform_prepare_work() == TEST_STATUS_OK,
				   "prepare uncaptured work dir", "prepare failed");
		const char *sentinel = "sentinel bytes\n";
		test_check(test_platform_write_file(TEST_MANIFEST_PATH, sentinel,
											test_len(sentinel)) ==
					   TEST_STATUS_OK,
				   "write uncaptured sentinel", "write failed");
		AsyncResult init =
			fun_config_init_with_ops(&fixture.config, "fun", 0, NULL, ops);
		test_check(init.status == ASYNC_COMPLETED, "init uncaptured config",
				   "config init failed");
		fixture.active = 1;
		test_check(!fixture.config.ini_path_valid &&
					   fixture.config.ini_path_buf[0] == '\0',
				   "uncaptured config has no manifest path",
				   "path unexpectedly captured");
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "dep", "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_NOT_FOUND,
						  "precheck uncaptured target rejected");
		test_expect_diag_plain("precheck uncaptured diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_NOT_FOUND);
		test_expect_file_text("precheck uncaptured leaves sentinel unchanged",
							  sentinel);
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		case_reset_directory(&fixture);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "dep", "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_CONFIG_WRITE,
						  "precheck directory target rejected");
		test_expect_diag_plain("precheck directory target diagnostic",
							   &diagnostic, FUN_MANIFEST_ERR_CONFIG_WRITE);
		test_expect_directory("precheck directory target untouched");
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		test_check(test_platform_prepare_work() == TEST_STATUS_OK,
				   "prepare link target work dir", "prepare failed");
		test_check(test_platform_make_dir("work/link-target") == TEST_STATUS_OK,
				   "create link target dir", "mkdir failed");
		TestCreateResult link = test_platform_create_dir_link(
			TEST_MANIFEST_PATH, "work/link-target");
		if (link.status == TEST_STATUS_OK) {
			test_check(fixture_init(&fixture), "init config for link target",
					   "config init failed");
			FunManifestError error = fun_manifest_precheck_add(
				&fixture.config, "dep", "https://host/repo", &diagnostic);
			test_expect_error(error, FUN_MANIFEST_ERR_NOT_FOUND,
							  "precheck linked target rejected");
			test_expect_diag_plain("precheck linked target diagnostic",
								   &diagnostic, FUN_MANIFEST_ERR_NOT_FOUND);
			int target_is_dir = 0;
			test_platform_is_directory("work/link-target", &target_is_dir);
			test_check(target_is_dir == 1,
					   "precheck link target directory untouched",
					   "target directory missing");
			(void)test_platform_remove_tree(TEST_MANIFEST_PATH);
			case_end(&fixture);
		} else if (link.status == TEST_STATUS_SKIP) {
			(void)test_platform_remove_tree("work/link-target");
			(void)test_platform_cleanup_work();
		} else {
			test_check(0, "create directory link fixture", "helper failed");
			(void)test_platform_cleanup_work();
		}
	}
	/* Validation precedes the target probe. */
	{
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, NULL);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "dep", "local", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
						  "missing target invalid spec precedence");
		test_expect_diag_spec_error("missing target invalid spec diagnostic",
									&diagnostic,
									FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
									"dep", "local",
									FUN_DEP_SPEC_ERR_MISSING_SCHEME);
		error = fun_manifest_precheck_add(&fixture.config, ".fun-stage",
										  "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
						  "missing target invalid name precedence");
		test_expect_absent("missing target precedence creates nothing");
		case_end(&fixture);
	}
	{
		TestFixture fixture = { 0 };
		case_reset_directory(&fixture);
		FunManifestError error = fun_manifest_precheck_add(
			&fixture.config, "dep", "local", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_SPEC,
						  "directory target invalid spec precedence");
		error = fun_manifest_precheck_add(&fixture.config, ".fun-stage",
										  "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_INVALID_DEPENDENCY_NAME,
						  "directory target invalid name precedence");
		test_expect_directory("directory target precedence leaves directory");
		case_end(&fixture);
	}
	/* NULL arguments with line-0 diagnostics and no file access. */
	{
		TestFixture fixture = { 0 };
		case_reset_text(&fixture, NULL);
		(void)test_fill_bytes(&diagnostic, sizeof(diagnostic), 0x5A);
		FunManifestError error = fun_manifest_precheck_add(
			NULL, "dep", "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
						  "precheck NULL config rejected");
		test_expect_diag_plain("precheck NULL config diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_NULL_ARGUMENT);
		error = fun_manifest_precheck_add(&fixture.config, NULL,
										  "https://host/repo", &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
						  "precheck NULL name rejected");
		test_expect_diag_plain("precheck NULL name diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_NULL_ARGUMENT);
		error = fun_manifest_precheck_add(&fixture.config, "dep", NULL,
										  &diagnostic);
		test_expect_error(error, FUN_MANIFEST_ERR_NULL_ARGUMENT,
						  "precheck NULL spec rejected");
		test_expect_diag_plain("precheck NULL spec diagnostic", &diagnostic,
							   FUN_MANIFEST_ERR_NULL_ARGUMENT);
		error = fun_manifest_precheck_add(&fixture.config, "dep",
										  "https://host/repo", NULL);
		test_expect_error(error, FUN_MANIFEST_ERR_NOT_FOUND,
						  "precheck NULL diagnostic allowed");
		test_expect_absent("precheck NULL arguments create nothing");
		case_end(&fixture);
	}
}

int test_main(void)
{
	test_setting_keys();
	test_error_messages();
	test_fixture_smoke();
	test_structural_validation();
	test_scanner_error_mapping();
	test_read_missing_and_directory();
	test_classification_and_enumeration();
	test_enumeration_scanner_error();
	test_dependency_name_validation();
	test_dependency_value_validation();
	test_add_dependency();
	test_update_dependency();
	test_remove_dependency();
	test_case_sensitive_existing_names();
	test_edit_structural_invalid_manifests();
	test_render_exact_and_digest();
	test_render_valid_names();
	test_render_value_max_boundary();
	test_render_rejections();
	test_render_buffer_contract();
	test_diagnostics_clearing_and_null();
	test_diagnostic_copy_boundaries();
	test_diagnostic_formatting();
	test_validate_name_helper();
	test_precheck_add();
	fun_console_write("Checks: ");
	test_write_int(g_checks);
	fun_console_write(", Failures: ");
	test_write_int(g_failures);
	fun_console_write_line("");
	return g_failures == 0 ? 0 : 1;
}
