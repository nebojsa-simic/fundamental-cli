/* file-dependency-copy shared integration tests (no platform headers, no C stdlib) */
#include "platform.h"

#include "package/copy_internal.h"

#include "fundamental/console/console.h"

static int g_checks = 0;
static int g_failures = 0;
static int g_passes = 0;
static int g_group_failures = 0;
static char g_base_cwd[2048];

/* ─── Local string/format helpers ────────────────────────────────── */

static size_t test_strlen(const char *text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

static void test_write_uint(unsigned int value)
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
	char out[17];
	for (size_t i = 0; i < count; i++)
		out[i] = digits[count - 1 - i];
	out[count] = '\0';
	fun_console_write(out);
}

static int test_bytes_equal(const char *a, const char *b, size_t length)
{
	for (size_t i = 0; i < length; i++) {
		if (a[i] != b[i])
			return 0;
	}
	return 1;
}

static int test_streq(const char *a, const char *b)
{
	size_t la = test_strlen(a);
	size_t lb = test_strlen(b);
	return la == lb && test_bytes_equal(a, b, la);
}

static void test_copy(char *out, const char *input)
{
	size_t i = 0;
	while (input[i] != '\0') {
		out[i] = input[i];
		i++;
	}
	out[i] = '\0';
}

static void test_append(char *out, const char *suffix)
{
	size_t at = test_strlen(out);
	size_t i = 0;
	while (suffix[i] != '\0') {
		out[at + i] = suffix[i];
		i++;
	}
	out[at + i] = '\0';
}

static void test_append_bytes(char *out, const char *bytes, size_t length)
{
	size_t at = test_strlen(out);
	for (size_t i = 0; i < length; i++)
		out[at + i] = bytes[i];
	out[at + length] = '\0';
}

static void test_fill_repeat(char *out, const char *unit, size_t unit_len,
							 size_t count)
{
	size_t position = 0;
	for (size_t i = 0; i < count; i++) {
		for (size_t j = 0; j < unit_len; j++)
			out[position++] = unit[j];
	}
	out[position] = '\0';
}

static void test_join_path(char *out, const char *parent, const char *child)
{
	size_t position = 0;
	while (parent[position] != '\0') {
		out[position] = parent[position];
		position++;
	}
	if (position == 0 || parent[position - 1] != '/')
		out[position++] = '/';
	size_t i = 0;
	while (child[i] != '\0') {
		out[position++] = child[i];
		i++;
	}
	out[position] = '\0';
}

static int test_contains_slice(const char *haystack, size_t haystack_length,
							   const char *needle)
{
	size_t needle_length = test_strlen(needle);
	if (needle_length == 0)
		return 1;
	if (needle_length > haystack_length)
		return 0;
	for (size_t i = 0; i + needle_length <= haystack_length; i++) {
		if (test_bytes_equal(haystack + i, needle, needle_length))
			return 1;
	}
	return 0;
}

static int test_slice_equals(const char *data, size_t length,
							 const char *literal)
{
	size_t literal_length = test_strlen(literal);
	if (length != literal_length)
		return 0;
	return test_bytes_equal(data, literal, length);
}

static const char *test_error_name(FunPackageCopyError error)
{
	switch (error) {
	case FUN_PACKAGE_COPY_OK:
		return "OK";
	case FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT:
		return "NULL_ARGUMENT";
	case FUN_PACKAGE_COPY_ERR_INVALID_PATH:
		return "INVALID_PATH";
	case FUN_PACKAGE_COPY_ERR_INVALID_NAME:
		return "INVALID_NAME";
	case FUN_PACKAGE_COPY_ERR_INVALID_SPEC:
		return "INVALID_SPEC";
	case FUN_PACKAGE_COPY_ERR_UNSUPPORTED_TRANSPORT:
		return "UNSUPPORTED_TRANSPORT";
	case FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND:
		return "SOURCE_NOT_FOUND";
	case FUN_PACKAGE_COPY_ERR_SOURCE_NOT_DIRECTORY:
		return "SOURCE_NOT_DIRECTORY";
	case FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK:
		return "SOURCE_SYMLINK";
	case FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY:
		return "SOURCE_UNSUPPORTED_ENTRY";
	case FUN_PACKAGE_COPY_ERR_SOURCE_OVERLAP:
		return "SOURCE_OVERLAP";
	case FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG:
		return "PATH_TOO_LONG";
	case FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS:
		return "DESTINATION_EXISTS";
	case FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID:
		return "DESTINATION_INVALID";
	case FUN_PACKAGE_COPY_ERR_IO:
		return "IO";
	case FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY:
		return "OUT_OF_MEMORY";
	case FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED:
		return "ROLLBACK_FAILED";
	}
	return "UNKNOWN";
}

/* ─── Assertions ─────────────────────────────────────────────────── */

static void test_fail(const char *label, const char *reason)
{
	fun_console_write("FAIL: ");
	fun_console_write(label);
	fun_console_write(" - ");
	fun_console_write_line(reason);
	g_failures++;
}

static void test_check(int condition, const char *label, const char *reason)
{
	g_checks++;
	if (!condition)
		test_fail(label, reason);
}

static void test_expect(FunPackageCopyError actual,
						FunPackageCopyError expected, const char *label)
{
	g_checks++;
	if (actual != expected) {
		fun_console_write("FAIL: ");
		fun_console_write(label);
		fun_console_write(" - expected ");
		fun_console_write(test_error_name(expected));
		fun_console_write(" got ");
		fun_console_write_line(test_error_name(actual));
		g_failures++;
	}
}

static FunPackageCopyError test_copy_paths(const char *source,
										   const char *destination)
{
	return fun_package_copy_tree(source, test_strlen(source), destination,
								 test_strlen(destination));
}

static FunPackageCopyError test_copy_paths_ops(const FunPackageOps *ops,
											   const char *source,
											   const char *destination)
{
	return fun_package_copy_tree_with_ops(ops, source, test_strlen(source),
										  destination,
										  test_strlen(destination));
}

static void test_group_begin(void)
{
	g_group_failures = g_failures;
}

static void test_group_end(const char *name)
{
	if (g_failures == g_group_failures) {
		fun_console_write("PASS: ");
		fun_console_write_line(name);
		g_passes++;
	}
}

static void test_base_cwd(void)
{
	test_check(test_platform_set_cwd(g_base_cwd) == TEST_STATUS_OK,
			   "restore base cwd", "set_cwd failed");
}

static void test_prepare_case_dir(const char *relative_path)
{
	test_base_cwd();
	test_check(test_platform_remove_tree(relative_path) == TEST_STATUS_OK,
			   "prepare case remove", relative_path);
	test_check(test_platform_make_dirs(relative_path) == TEST_STATUS_OK,
			   "prepare case mkdir", relative_path);
}

static void test_expect_kind(const char *path, TestPathKind expected,
							 const char *label)
{
	TestPathKind kind = TEST_PATH_MISSING;
	TestStatus status = test_platform_path_kind(path, &kind);
	g_checks++;
	if (status != TEST_STATUS_OK) {
		test_fail(label, "path_kind query failed");
		return;
	}
	if (kind != expected) {
		fun_console_write("FAIL: ");
		fun_console_write(label);
		fun_console_write(" - unexpected path kind ");
		test_write_uint((unsigned int)kind);
		fun_console_write_line("");
		g_failures++;
	}
}

static void test_expect_file_text(const char *path, const char *text,
								  const char *label)
{
	int equal = 0;
	TestStatus status =
		test_platform_file_equals_bytes(path, text, test_strlen(text), &equal);
	g_checks++;
	if (status != TEST_STATUS_OK || !equal)
		test_fail(label, "file content mismatch");
}

static void test_make_spec(FunDepSpec *spec, const char *source,
						   size_t source_length)
{
	spec->scheme = FUN_DEP_SPEC_SCHEME_FILE;
	spec->transport = FUN_DEP_SPEC_TRANSPORT_FILE;
	spec->source = source;
	spec->source_length = source_length;
	spec->ref = NULL;
	spec->ref_length = 0;
	spec->has_ref = 0;
	for (size_t i = 0; i < 64; i++)
		spec->digest[i] = '\0';
	spec->has_digest = 0;
}

/* ─── FNV-1a candidate name helper ───────────────────────────────── */

static unsigned long long test_fnv1a64(const char *data, size_t length)
{
	unsigned long long hash = 14695981039346656037ULL;
	for (size_t i = 0; i < length; i++) {
		hash ^= (unsigned char)data[i];
		hash *= 1099511628211ULL;
	}
	return hash;
}

static void test_hash_hex(unsigned long long hash, char out[17])
{
	static const char digits[] = "0123456789abcdef";
	for (size_t i = 0; i < 16; i++) {
		unsigned shift = (unsigned)((15 - i) * 4);
		out[i] = digits[(hash >> shift) & 0x0F];
	}
	out[16] = '\0';
}

static void test_candidate_path(char *out, size_t out_size, const char *vendor,
								const char *name, const char *prefix,
								unsigned int index)
{
	unsigned long long hash = test_fnv1a64(name, test_strlen(name));
	char hex[17];
	test_hash_hex(hash, hex);
	char leaf[64];
	leaf[0] = '\0';
	test_append(leaf, prefix);
	test_append(leaf, hex);
	test_append(leaf, "-");
	char digits[8];
	size_t count = 0;
	unsigned int value = index;
	if (value == 0) {
		digits[count++] = '0';
	} else {
		while (value > 0) {
			digits[count++] = (char)('0' + (value % 10u));
			value /= 10u;
		}
	}
	size_t leaf_length = test_strlen(leaf);
	for (size_t i = 0; i < count; i++)
		leaf[leaf_length + i] = digits[count - 1 - i];
	leaf[leaf_length + count] = '\0';
	test_join_path(out, vendor, leaf);
	(void)out_size;
}

/* ─── Ops injection state ────────────────────────────────────────── */

static FunPackageCopyError g_rename_results[8];
static int g_rename_call_count = 0;
static const char *g_remove_tree_fail_contains = NULL;
static int g_remove_tree_fail_all = 0;
static int g_remove_tree_call_count = 0;
static int g_remove_empty_fail = 0;
static FunPackageCopyError g_remove_empty_result = FUN_PACKAGE_COPY_OK;
static const char *g_entry_kind_fail_contains = NULL;
static FunPackageCopyError g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_IO;
static int g_entry_kind_fail_match_index = 1;
static int g_entry_kind_override_match_index = 0;
static FunPackageEntryKind g_entry_kind_override_kind =
	FUN_PACKAGE_ENTRY_MISSING;
static int g_entry_kind_match_count = 0;
static const char *g_validate_path_fail_contains = NULL;
static int g_create_dir_collision_after = 0;
static int g_create_dir_call_count = 0;
static const char *g_create_dir_exists_path = NULL;
static const char *g_create_dir_exists_contains = NULL;
static int g_create_dir_exists_action = 0;
static FunPackageCopyError g_same_directory_fail_error = FUN_PACKAGE_COPY_OK;
static FunPackageCopyError g_copy_file_fail_error = FUN_PACKAGE_COPY_OK;
static const char *g_after_copy_file_create_dest = NULL;

static void test_reset_injections(void)
{
	for (size_t i = 0; i < 8; i++)
		g_rename_results[i] = FUN_PACKAGE_COPY_OK;
	g_rename_call_count = 0;
	g_remove_tree_fail_contains = NULL;
	g_remove_tree_fail_all = 0;
	g_remove_tree_call_count = 0;
	g_remove_empty_fail = 0;
	g_remove_empty_result = FUN_PACKAGE_COPY_OK;
	g_entry_kind_fail_contains = NULL;
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_IO;
	g_entry_kind_fail_match_index = 1;
	g_entry_kind_override_match_index = 0;
	g_entry_kind_override_kind = FUN_PACKAGE_ENTRY_MISSING;
	g_entry_kind_match_count = 0;
	g_validate_path_fail_contains = NULL;
	g_create_dir_collision_after = 0;
	g_create_dir_call_count = 0;
	g_create_dir_exists_path = NULL;
	g_create_dir_exists_contains = NULL;
	g_create_dir_exists_action = 0;
	g_same_directory_fail_error = FUN_PACKAGE_COPY_OK;
	g_copy_file_fail_error = FUN_PACKAGE_COPY_OK;
	g_after_copy_file_create_dest = NULL;
}

static FunPackageCopyError injected_rename(const char *from, size_t from_len,
										   const char *to, size_t to_len)
{
	int call = g_rename_call_count++;
	FunPackageCopyError result =
		call >= 0 && call < 8 ? g_rename_results[call] : FUN_PACKAGE_COPY_OK;
	if (result != FUN_PACKAGE_COPY_OK)
		return result;
	return fun_package_arch_rename(from, from_len, to, to_len);
}

static FunPackageCopyError injected_remove_tree(const char *path, size_t length)
{
	g_remove_tree_call_count++;
	if (g_remove_tree_fail_all)
		return FUN_PACKAGE_COPY_ERR_IO;
	if (g_remove_tree_fail_contains != NULL &&
		test_contains_slice(path, length, g_remove_tree_fail_contains))
		return FUN_PACKAGE_COPY_ERR_IO;
	return fun_package_arch_remove_tree(path, length);
}

static FunPackageCopyError injected_remove_empty(const char *path,
												 size_t length)
{
	if (g_remove_empty_result != FUN_PACKAGE_COPY_OK)
		return g_remove_empty_result;
	if (g_remove_empty_fail)
		return FUN_PACKAGE_COPY_ERR_IO;
	return fun_package_arch_remove_empty_directory(path, length);
}

static FunPackageCopyError injected_entry_kind(const char *path, size_t length,
											   FunPackageEntryKind *out)
{
	if (g_entry_kind_fail_contains != NULL &&
		test_contains_slice(path, length, g_entry_kind_fail_contains)) {
		g_entry_kind_match_count++;
		if (g_entry_kind_fail_match_index > 0 &&
			g_entry_kind_match_count == g_entry_kind_fail_match_index)
			return g_entry_kind_fail_error;
		if (g_entry_kind_override_match_index > 0 &&
			g_entry_kind_match_count == g_entry_kind_override_match_index) {
			if (out != NULL)
				*out = g_entry_kind_override_kind;
			return FUN_PACKAGE_COPY_OK;
		}
	}
	return fun_package_arch_entry_kind(path, length, out);
}

static FunPackageCopyError injected_validate_path(const char *path,
												  size_t length)
{
	if (g_validate_path_fail_contains != NULL &&
		test_contains_slice(path, length, g_validate_path_fail_contains))
		return FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	return fun_package_arch_validate_path(path, length);
}

static FunPackageCopyError injected_create_directory(const char *path,
													 size_t length)
{
	g_create_dir_call_count++;
	if (g_create_dir_collision_after > 0 &&
		g_create_dir_call_count >= g_create_dir_collision_after)
		return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	int match = 0;
	if (g_create_dir_exists_path != NULL &&
		test_slice_equals(path, length, g_create_dir_exists_path))
		match = 1;
	if (g_create_dir_exists_contains != NULL &&
		test_contains_slice(path, length, g_create_dir_exists_contains))
		match = 1;
	if (match) {
		if (g_create_dir_exists_action == 1) {
			FunPackageCopyError error =
				fun_package_arch_create_directory(path, length);
			if (error != FUN_PACKAGE_COPY_OK)
				return error;
			return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
		}
		if (g_create_dir_exists_action == 2) {
			char buffer[FUN_PACKAGE_PATH_MAX_BYTES];
			if (length >= sizeof(buffer))
				return FUN_PACKAGE_COPY_ERR_IO;
			for (size_t i = 0; i < length; i++)
				buffer[i] = path[i];
			buffer[length] = '\0';
			if (test_platform_write_file(buffer, "x", 1) != TEST_STATUS_OK)
				return FUN_PACKAGE_COPY_ERR_IO;
			return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
		}
		return FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	}
	return fun_package_arch_create_directory(path, length);
}

static FunPackageCopyError injected_same_directory(const char *a,
												   size_t a_length,
												   const char *b,
												   size_t b_length, int *same)
{
	if (g_same_directory_fail_error != FUN_PACKAGE_COPY_OK)
		return g_same_directory_fail_error;
	return fun_package_arch_same_directory(a, a_length, b, b_length, same);
}

static FunPackageCopyError injected_copy_file(const char *source,
											  size_t source_len,
											  const char *destination,
											  size_t destination_len)
{
	if (g_copy_file_fail_error != FUN_PACKAGE_COPY_OK)
		return g_copy_file_fail_error;
	FunPackageCopyError error = fun_package_arch_copy_file(
		source, source_len, destination, destination_len);
	if (error == FUN_PACKAGE_COPY_OK && g_after_copy_file_create_dest != NULL) {
		const char *marker = "intruder";
		(void)test_platform_write_file(g_after_copy_file_create_dest, marker,
									   test_strlen(marker));
		g_after_copy_file_create_dest = NULL;
	}
	return error;
}

static FunPackageOps test_ops_with_injections(void)
{
	FunPackageOps ops = *fun_package_default_ops();
	ops.rename_path = injected_rename;
	ops.remove_tree = injected_remove_tree;
	ops.remove_empty_directory = injected_remove_empty;
	ops.entry_kind = injected_entry_kind;
	ops.validate_path = injected_validate_path;
	ops.create_directory = injected_create_directory;
	ops.copy_file = injected_copy_file;
	ops.same_directory = injected_same_directory;
	return ops;
}

/* ─── Link helper ────────────────────────────────────────────────── */

static int test_make_link(const char *link_path, const char *target, int kind,
						  const char *label)
{
	TestCreateResult result;
	if (kind == 2)
		result = test_platform_create_junction(link_path, target);
	else if (kind == 1)
		result = test_platform_create_dir_symlink(link_path, target);
	else
		result = test_platform_create_file_symlink(link_path, target);
	if (result.status == TEST_STATUS_SKIP) {
		test_platform_report_skip(result.skip_reason);
		return 0;
	}
	test_check(result.status == TEST_STATUS_OK, label, "link creation failed");
	return result.status == TEST_STATUS_OK;
}

/* ─── Group 1: error messages ────────────────────────────────────── */

static void test_error_messages(void)
{
	test_group_begin();
	const int count = (int)FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED + 1;
	const char *messages[32];
	for (int i = 0; i < count; i++) {
		const char *message =
			fun_package_copy_error_message((FunPackageCopyError)i);
		messages[i] = message;
		test_check(message != NULL, "error message non-null",
				   "message is NULL");
		if (message != NULL)
			test_check(test_strlen(message) > 0, "error message non-empty",
					   "message is empty");
	}
	for (int i = 0; i < count; i++) {
		for (int j = i + 1; j < count; j++) {
			if (messages[i] != NULL && messages[j] != NULL)
				test_check(!test_streq(messages[i], messages[j]),
						   "error messages distinct",
						   "duplicate error messages");
		}
	}
	const char *unknown =
		fun_package_copy_error_message((FunPackageCopyError)999);
	test_check(unknown != NULL && test_strlen(unknown) > 0,
			   "unknown error message", "fallback message empty");
	test_group_end("Error messages");
}

/* ─── Group 2: name and basic path validation ────────────────────── */

static void test_name_validation(void)
{
	test_group_begin();
	test_base_cwd();
	test_prepare_case_dir("work/validation");
	const char *source = "file://definitely-missing-source-dir";
	FunDepSpec spec;
	test_make_spec(&spec, source, test_strlen(source));

	const char *valid_names[] = {
		"shared",		  "my-lib",		 ".hidden",
		"name.with.dots", "caf\xC3\xA9", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E"
	};
	for (size_t i = 0; i < sizeof(valid_names) / sizeof(valid_names[0]); i++) {
		FunPackageCopyError error =
			fun_package_install_file(&spec, valid_names[i]);
		test_expect(error, FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND,
					"valid name passes name validation");
	}
	char name255[256];
	for (int i = 0; i < 255; i++)
		name255[i] = 'a';
	name255[255] = '\0';
	test_expect(fun_package_install_file(&spec, name255),
				FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND,
				"255-byte name accepted");
	char name256[257];
	for (int i = 0; i < 256; i++)
		name256[i] = 'a';
	name256[256] = '\0';
	test_expect(fun_package_install_file(&spec, name256),
				FUN_PACKAGE_COPY_ERR_INVALID_NAME, "256-byte name rejected");

	const char *invalid_names[] = {
		"",		   ".",		   "..",		   "a/b",		"a\\b",
		"a:b",	   "C:foo",	   "a<b",		   "a>b",		"a:b",
		"a\"b",	   "a|b",	   "a?b",		   "a*b",		"bad.",
		"bad ",	   "CON",	   "con.txt",	   "PRN",		"AUX",
		"NUL",	   "COM1",	   "com9.log",	   "LPT9.log",	"CONIN$",
		"CONOUT$", ".fun-lib", ".fun-stage-x", ".Fun-test", ".FUN-test"
	};
	for (size_t i = 0; i < sizeof(invalid_names) / sizeof(invalid_names[0]);
		 i++) {
		test_expect(fun_package_install_file(&spec, invalid_names[i]),
					FUN_PACKAGE_COPY_ERR_INVALID_NAME, "invalid name rejected");
	}
	char control_name[4];
	control_name[0] = 'a';
	control_name[1] = 0x01;
	control_name[2] = '\0';
	test_expect(fun_package_install_file(&spec, control_name),
				FUN_PACKAGE_COPY_ERR_INVALID_NAME,
				"control 0x01 name rejected");
	control_name[1] = 0x1F;
	test_expect(fun_package_install_file(&spec, control_name),
				FUN_PACKAGE_COPY_ERR_INVALID_NAME,
				"control 0x1F name rejected");
	control_name[1] = 0x7F;
	test_expect(fun_package_install_file(&spec, control_name),
				FUN_PACKAGE_COPY_ERR_INVALID_NAME,
				"control 0x7F name rejected");

	char bad_utf8_a[3];
	bad_utf8_a[0] = (char)0xC0;
	bad_utf8_a[1] = (char)0xAF;
	bad_utf8_a[2] = '\0';
	test_expect(fun_package_install_file(&spec, bad_utf8_a),
				FUN_PACKAGE_COPY_ERR_INVALID_NAME,
				"overlong UTF-8 name rejected");
	char bad_utf8_b[2];
	bad_utf8_b[0] = (char)0x80;
	bad_utf8_b[1] = '\0';
	test_expect(fun_package_install_file(&spec, bad_utf8_b),
				FUN_PACKAGE_COPY_ERR_INVALID_NAME,
				"stray continuation name rejected");
	char bad_utf8_c[3];
	bad_utf8_c[0] = (char)0xE2;
	bad_utf8_c[1] = (char)0x82;
	bad_utf8_c[2] = '\0';
	test_expect(fun_package_install_file(&spec, bad_utf8_c),
				FUN_PACKAGE_COPY_ERR_INVALID_NAME,
				"truncated UTF-8 name rejected");

	/* Direct pointer arguments. */
	test_expect(fun_package_install_file(NULL, "x"),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT, "null spec rejected");
	test_expect(fun_package_install_file(&spec, NULL),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT, "null name rejected");
	test_expect(fun_package_copy_tree(NULL, 1, "dest", 4),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT, "null source rejected");
	test_expect(fun_package_copy_tree("src", 3, NULL, 4),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT,
				"null destination rejected");

	/* Zero-length, embedded NUL, and invalid UTF-8 path slices. */
	test_expect(fun_package_copy_tree("", 0, "work/validation/dest", 21),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"zero-length source rejected");
	test_expect(fun_package_copy_tree("work/validation", 15, "", 0),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"zero-length destination rejected");
	const char nul_path[3] = { 'a', '\0', 'b' };
	test_expect(fun_package_copy_tree(nul_path, 3, "work/validation/dest", 21),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"embedded NUL source rejected");
	test_expect(fun_package_copy_tree("work/validation", 15, nul_path, 3),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"embedded NUL destination rejected");
	const char invalid_utf8_path[3] = { (char)0xC0, (char)0xAF, 'x' };
	test_expect(
		fun_package_copy_tree(invalid_utf8_path, 3, "work/validation/dest", 21),
		FUN_PACKAGE_COPY_ERR_INVALID_PATH, "invalid UTF-8 source rejected");
	test_expect(fun_package_copy_tree("work/validation", 15, invalid_utf8_path,
									  3),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"invalid UTF-8 destination rejected");
	test_expect_kind("work/validation/dest", TEST_PATH_MISSING,
					 "validation failures create nothing");
	test_group_end("Name and basic path validation");
}

/* ─── Group 3: path length limits and raw path handling ──────────── */

static void test_path_limits(void)
{
	test_group_begin();
	test_prepare_case_dir("work/paths");
	char path[8192];
	char long_name[512];

	/* 256 ASCII component source and destination. */
	test_copy(path, "work/paths/");
	size_t path_length = test_strlen(path);
	for (int i = 0; i < 256; i++)
		path[path_length + (size_t)i] = 'a';
	path[path_length + 256] = '\0';
	test_expect(test_copy_paths(path, "work/paths/out1"),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"256-byte component source rejected");
	test_expect_kind("work/paths/out1", TEST_PATH_MISSING,
					 "component too long creates no destination");
	test_expect(test_copy_paths("work/paths/out1", path),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"256-byte component destination rejected");

	/* 200 e-acute (400 UTF-8 bytes) component. */
	test_copy(path, "work/paths/");
	test_fill_repeat(long_name, "\xC3\xA9", 2, 200);
	test_append(path, long_name);
	test_expect(test_copy_paths(path, "work/paths/out2"),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"200-acute component source rejected");
	test_expect(test_copy_paths("work/paths/out2", path),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"200-acute component destination rejected");

	/* 100 e-acute (200 bytes) nonexistent component passes checks. */
	test_copy(path, "work/paths/");
	test_fill_repeat(long_name, "\xC3\xA9", 2, 100);
	test_append(path, long_name);
	test_expect(test_copy_paths(path, "work/paths/out3"),
				FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND,
				"100-acute component passes length checks");

	/* Raw top-level 4096-byte paths fail before qualification/traversal. */
	char huge[4097];
	for (int i = 0; i < 4096; i++)
		huge[i] = 'a';
	huge[4096] = '\0';
	test_expect(fun_package_copy_tree(huge, 4096, "work/paths/out4", 14),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"4096-byte source rejected");
	test_expect(fun_package_copy_tree("work/paths", 10, huge, 4096),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"4096-byte destination rejected");
	test_expect_kind("work/paths/out4", TEST_PATH_MISSING,
					 "oversized path creates nothing");

	/* Absolute 4095-byte nonexistent source with <=255-byte components. */
	char absolute_base[2048];
	if (test_platform_get_absolute("work/paths", absolute_base,
								   sizeof(absolute_base)) == TEST_STATUS_OK) {
		char boundary[4096];
		test_copy(boundary, absolute_base);
		size_t boundary_length = test_strlen(boundary);
		while (boundary_length < 4095) {
			size_t remaining = 4095 - boundary_length;
			boundary[boundary_length++] = '/';
			size_t chunk = remaining - 1;
			if (chunk > 200)
				chunk = 200;
			for (size_t i = 0; i < chunk && boundary_length < 4095; i++)
				boundary[boundary_length++] = 'b';
		}
		boundary[4095] = '\0';
		test_expect(fun_package_copy_tree(boundary, 4095, "work/paths/out5",
										  14),
					FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND,
					"4095-byte absolute source passes checks");
	} else {
		test_fail("absolute 4095-byte path", "get_absolute failed");
	}
	test_expect_kind("work/paths/out5", TEST_PATH_MISSING,
					 "boundary path creates nothing");

	/* Deep valid path longer than legacy MAX_PATH (260) copies. */
	char deep_source[2048];
	char deep_dest_parent[2048];
	test_copy(deep_source, "work/paths/deep");
	test_copy(deep_dest_parent, "work/paths/deepcopy");
	char component[64];
	for (int i = 0; i < 12; i++) {
		test_copy(component, "/component_");
		test_append(component, "abcdefghijklm");
		test_append(deep_source, component);
		test_append(deep_dest_parent, component);
	}
	test_check(test_strlen(deep_source) > 260, "deep path length",
			   "deep source path not > 260 bytes");
	test_check(test_platform_make_dirs(deep_source) == TEST_STATUS_OK,
			   "deep source mkdir", "make_dirs failed");
	char deep_file[2304];
	test_join_path(deep_file, deep_source, "payload.txt");
	test_check(test_platform_write_file(deep_file, "deep-data", 9) ==
				   TEST_STATUS_OK,
			   "deep source write", "write_file failed");
	char deep_dest[2304];
	test_copy(deep_dest, deep_dest_parent);
	test_append(deep_dest, "/copyroot");
	test_check(test_platform_make_dirs(deep_dest_parent) == TEST_STATUS_OK,
			   "deep dest parent mkdir", "make_dirs failed");
	test_check(test_strlen(deep_dest) > 260, "deep dest path length",
			   "deep destination path not > 260 bytes");
	test_expect(test_copy_paths(deep_source, deep_dest), FUN_PACKAGE_COPY_OK,
				"deep path copy succeeds");
	char deep_dest_file[2400];
	test_join_path(deep_dest_file, deep_dest, "payload.txt");
	test_expect_file_text(deep_dest_file, "deep-data",
						  "deep path copy content");

	test_reset_injections();
	test_group_end("Path length limits and raw path handling");
}

/* ─── Group 4: raw path handling (tasks 2.5, 3.1 forms) ──────────── */

static void test_raw_paths(void)
{
	test_group_begin();
	test_prepare_case_dir("work/raw");

	/* Relative copy. */
	test_check(test_platform_make_dirs("work/raw/rel-src/sub") ==
				   TEST_STATUS_OK,
			   "rel source mkdir", "failed");
	test_check(test_platform_write_file("work/raw/rel-src/file.txt", "rel",
										3) == TEST_STATUS_OK,
			   "rel source write", "failed");
	test_check(test_platform_write_file("work/raw/rel-src/sub/deep.txt", "deep",
										4) == TEST_STATUS_OK,
			   "rel source deep write", "failed");
	test_expect(test_copy_paths("work/raw/rel-src", "work/raw/rel-dest"),
				FUN_PACKAGE_COPY_OK, "relative source copy");
	test_expect_file_text("work/raw/rel-dest/file.txt", "rel",
						  "relative source content");
	test_expect_file_text("work/raw/rel-dest/sub/deep.txt", "deep",
						  "relative source nested content");

	/* Source relative with ../ shared/lib and destination ../dest. */
	test_prepare_case_dir("work/raw/proj/shared/lib");
	test_check(test_platform_write_file("work/raw/proj/shared/lib/a.txt",
										"shared", 6) == TEST_STATUS_OK,
			   "dotdot shared write", "failed");
	test_prepare_case_dir("work/raw/proj/app");
	test_check(test_platform_set_cwd("work/raw/proj/app") == TEST_STATUS_OK,
			   "dotdot cwd", "set_cwd failed");
	test_expect(test_copy_paths("../shared/lib", "../dest"),
				FUN_PACKAGE_COPY_OK, "relative ../shared/lib copy");
	test_base_cwd();
	test_expect_file_text("work/raw/proj/dest/a.txt", "shared",
						  "relative ../shared/lib content");

	/* Absolute copy. */
	char abs_source[2048];
	char abs_dest[2048];
	test_check(test_platform_get_absolute("work/raw/rel-src", abs_source,
										  sizeof(abs_source)) == TEST_STATUS_OK,
			   "absolute source build", "get_absolute failed");
	test_check(test_platform_get_absolute("work/raw/abs-dest", abs_dest,
										  sizeof(abs_dest)) == TEST_STATUS_OK,
			   "absolute destination build", "get_absolute failed");
	test_expect(test_copy_paths(abs_source, abs_dest), FUN_PACKAGE_COPY_OK,
				"absolute source copy");
	test_expect_file_text("work/raw/abs-dest/file.txt", "rel",
						  "absolute copy content");

	/* Literal %20, @, duplicate separators, and .. parent resolution. */
	test_check(test_platform_make_dirs("work/raw/percent%20dir") ==
				   TEST_STATUS_OK,
			   "percent dir mkdir", "failed");
	test_check(test_platform_write_file("work/raw/percent%20dir/p.txt", "pct",
										3) == TEST_STATUS_OK,
			   "percent file write", "failed");
	test_expect(test_copy_paths("work/raw/percent%20dir",
								"work/raw/percent-copy"),
				FUN_PACKAGE_COPY_OK, "literal %20 directory copy");
	test_expect_file_text("work/raw/percent-copy/p.txt", "pct",
						  "literal %20 content");
	test_check(test_platform_make_dirs("work/raw/at@dir") == TEST_STATUS_OK,
			   "at dir mkdir", "failed");
	test_check(test_platform_write_file("work/raw/at@dir/a.txt", "at", 2) ==
				   TEST_STATUS_OK,
			   "at file write", "failed");
	test_expect(test_copy_paths("work//raw/at@dir", "work/raw/at-copy"),
				FUN_PACKAGE_COPY_OK, "duplicate separator copy");
	test_expect_file_text("work/raw/at-copy/a.txt", "at", "literal @ content");
	test_expect(test_copy_paths("work/raw/proj/../rel-src",
								"work/raw/dotdot-copy"),
				FUN_PACKAGE_COPY_OK, "dotdot parent path copy");
	test_expect_file_text("work/raw/dotdot-copy/file.txt", "rel",
						  "dotdot parent content");

	/* Child join with trailing slash on source path. */
	test_expect(test_copy_paths("work/raw/rel-src/", "work/raw/slash-dest"),
				FUN_PACKAGE_COPY_OK, "trailing slash source copy");
	test_expect_file_text("work/raw/slash-dest/file.txt", "rel",
						  "trailing slash content");

	/* Windows trailing backslash and mixed separators. */
	TestCapability drive_cap = test_platform_capability(TEST_CAP_DRIVE_PATHS);
	if (drive_cap.applicable) {
		test_expect(test_copy_paths("work\\raw\\rel-src\\",
									"work\\raw\\win-slash-dest"),
					FUN_PACKAGE_COPY_OK, "windows trailing backslash copy");
		test_expect_file_text("work/raw/win-slash-dest/file.txt", "rel",
							  "windows trailing backslash content");
		test_expect(test_copy_paths("work\\raw/rel-src\\",
									"work/raw/mixed-dest"),
					FUN_PACKAGE_COPY_OK, "windows mixed separator copy");
		test_expect_file_text("work/raw/mixed-dest/file.txt", "rel",
							  "windows mixed separator content");
	}

	/* Windows drive-rooted forms C:\... and C:/... */
	if (drive_cap.applicable) {
		char drive_source[2048];
		char drive_dest_back[2048];
		char drive_dest_fwd[2048];
		test_check(test_platform_get_absolute("work/raw/rel-src", drive_source,
											  sizeof(drive_source)) ==
					   TEST_STATUS_OK,
				   "drive source build", "get_absolute failed");
		test_check(test_platform_get_absolute(
					   "work/raw/drive-back-dest", drive_dest_back,
					   sizeof(drive_dest_back)) == TEST_STATUS_OK,
				   "drive back dest build", "get_absolute failed");
		test_check(test_platform_get_absolute(
					   "work/raw/drive-fwd-dest", drive_dest_fwd,
					   sizeof(drive_dest_fwd)) == TEST_STATUS_OK,
				   "drive fwd dest build", "get_absolute failed");
		test_expect(test_copy_paths(drive_source, drive_dest_back),
					FUN_PACKAGE_COPY_OK, "drive backslash copy");
		test_expect_file_text("work/raw/drive-back-dest/file.txt", "rel",
							  "drive backslash content");
		char drive_source_fwd[2048];
		test_copy(drive_source_fwd, drive_source);
		for (size_t i = 0; drive_source_fwd[i] != '\0'; i++) {
			if (drive_source_fwd[i] == '\\')
				drive_source_fwd[i] = '/';
		}
		test_expect(test_copy_paths(drive_source_fwd, drive_dest_fwd),
					FUN_PACKAGE_COPY_OK, "drive forward slash copy");
		test_expect_file_text("work/raw/drive-fwd-dest/file.txt", "rel",
							  "drive forward slash content");
	}

	/* Windows UNC loopback copy when accessible, and missing-UNC trap. */
	TestCapability unc_cap = test_platform_capability(TEST_CAP_UNC_LOOPBACK);
	if (unc_cap.applicable) {
		if (unc_cap.available) {
			char unc_source[2048];
			if (test_platform_build_unc_loopback_path(
					"work/raw/rel-src", unc_source, sizeof(unc_source)) ==
				TEST_STATUS_OK) {
				test_expect(test_copy_paths(unc_source, "work/raw/unc-dest"),
							FUN_PACKAGE_COPY_OK, "UNC loopback copy");
				test_expect_file_text("work/raw/unc-dest/file.txt", "rel",
									  "UNC loopback content");
			} else {
				test_fail("UNC loopback path build",
						  "build_unc_loopback_path failed");
			}
		} else {
			test_platform_report_skip(unc_cap.skip_reason);
		}
		test_prepare_case_dir("work/raw/trapproj");
		test_check(test_platform_set_cwd("work/raw/trapproj") == TEST_STATUS_OK,
				   "missing UNC trap cwd", "failed");
		test_check(test_platform_make_dirs(
					   "localhost\\fun-cli-missing-share-xyz\\dir") ==
					   TEST_STATUS_OK,
				   "missing UNC trap mkdir", "failed");
		test_check(test_platform_write_file(
					   "localhost\\fun-cli-missing-share-xyz\\dir\\trap.txt",
					   "trap", 4) == TEST_STATUS_OK,
				   "missing UNC trap write", "failed");
		test_expect(
			test_copy_paths("\\\\localhost\\fun-cli-missing-share-xyz\\dir",
							"trap-dest"),
			FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND,
			"missing UNC source is not relative");
		test_expect_kind("trap-dest", TEST_PATH_MISSING,
						 "missing UNC destination absent");
		test_expect_file_text(
			"localhost\\fun-cli-missing-share-xyz\\dir\\trap.txt", "trap",
			"missing UNC trap untouched");
		test_base_cwd();
	}

	/* Prefixed extended and device namespace source paths. */
	TestExpectation prefixed_expect =
		test_platform_expect(TEST_EXPECT_PATH_PREFIXED_EXTENDED);
	if (prefixed_expect.applicable) {
		const char *sources[] = { "\\\\?\\C:\\missing",
								  "\\\\?\\UNC\\localhost\\C$\\missing" };
		for (size_t i = 0; i < 2; i++) {
			test_expect(test_copy_paths(sources[i], "work/raw/prefixed-dest"),
						prefixed_expect.expected,
						"prefixed extended source rejected");
			test_expect_kind("work/raw/prefixed-dest", TEST_PATH_MISSING,
							 "prefixed extended leaves no destination");
		}
	}
	TestExpectation device_expect =
		test_platform_expect(TEST_EXPECT_PATH_DEVICE_NAMESPACE);
	if (device_expect.applicable) {
		const char *sources[] = { "\\\\.\\pipe\\x", "//./pipe/x", "\\/./pipe/x",
								  "//?/C:/x" };
		for (size_t i = 0; i < 4; i++) {
			test_expect(test_copy_paths(sources[i], "work/raw/device-dest"),
						device_expect.expected,
						"device namespace source rejected");
			test_expect_kind("work/raw/device-dest", TEST_PATH_MISSING,
							 "device namespace leaves no destination");
		}
	}

	/* Windows prefixed/device destination raw paths rejected. */
	TestCapability device_cap =
		test_platform_capability(TEST_CAP_DEVICE_NAMESPACE);
	if (device_cap.applicable) {
		const char *destinations[] = {
			"\\\\?\\C:\\x",	  "\\\\?\\UNC\\localhost\\C$\\x",
			"\\\\.\\pipe\\x", "//./pipe/x",
			"\\/./pipe/x",	  "//?/C:/x"
		};
		for (size_t i = 0; i < 6; i++) {
			test_expect(test_copy_paths("work/raw/rel-src", destinations[i]),
						FUN_PACKAGE_COPY_ERR_INVALID_PATH,
						"prefixed/device destination rejected");
		}
		test_expect_kind("work/raw/rel-src", TEST_PATH_DIRECTORY,
						 "prefixed destination leaves source intact");
	}

	/* Platform-divergent forbidden filename syntax. */
	TestExpectation syntax_expect =
		test_platform_expect(TEST_EXPECT_PATH_FORBIDDEN_SYNTAX);
	if (syntax_expect.applicable) {
		const char *names[] = { "bad*name", "bad?name", "bad|name" };
		for (size_t i = 0; i < 3; i++) {
			char literal_source[128];
			test_copy(literal_source, "work/raw/");
			test_append(literal_source, names[i]);
			if (syntax_expect.expected == FUN_PACKAGE_COPY_OK) {
				char child[160];
				test_join_path(child, literal_source, "literal.txt");
				test_check(test_platform_make_dirs(literal_source) ==
							   TEST_STATUS_OK,
						   "forbidden syntax literal mkdir",
						   "failed to create literal dir");
				test_check(test_platform_write_file(child, "lit", 3) ==
							   TEST_STATUS_OK,
						   "forbidden syntax literal write", "failed");
				char dest[160];
				test_copy(dest, "work/raw/forb-dest-");
				size_t dest_length = test_strlen(dest);
				dest[dest_length] = (char)('0' + i);
				dest[dest_length + 1] = '\0';
				test_expect(test_copy_paths(literal_source, dest),
							FUN_PACKAGE_COPY_OK,
							"forbidden syntax literal copies");
			} else {
				test_expect(test_copy_paths(literal_source,
											"work/raw/forb-dest"),
							syntax_expect.expected,
							"Windows invalid syntax source rejected");
				test_expect(test_copy_paths("work/raw/rel-src", literal_source),
							syntax_expect.expected,
							"Windows invalid syntax destination rejected");
			}
		}
	}

	/* Linux literal backslash / drive-like directory names. */
	TestExpectation literal_drive =
		test_platform_expect(TEST_EXPECT_LITERAL_DRIVE_NAME);
	if (literal_drive.applicable) {
		test_check(test_platform_make_dirs("work/raw/C:\\libs\\shared") ==
					   TEST_STATUS_OK,
				   "linux literal drive mkdir", "failed");
		test_check(
			test_platform_write_file("work/raw/C:\\libs\\shared/file.txt",
									 "drive", 5) == TEST_STATUS_OK,
			"linux literal drive write", "failed");
		test_check(test_platform_set_cwd("work/raw") == TEST_STATUS_OK,
				   "linux literal drive cwd", "failed");
		test_expect(test_copy_paths("C:\\libs\\shared", "drive-literal-dest"),
					literal_drive.expected,
					"linux literal drive-like path copies");
		test_base_cwd();
		test_expect_file_text("work/raw/drive-literal-dest/file.txt", "drive",
							  "linux literal drive-like content");
	}

	/* Root-only/dot source paths "." and ".." copy from cwd. */
	test_prepare_case_dir("work/raw/dotproj");
	test_check(test_platform_write_file("work/raw/dotproj/hello.txt", "hi",
										2) == TEST_STATUS_OK,
			   "dotproj write", "failed");
	test_check(test_platform_set_cwd("work/raw/dotproj") == TEST_STATUS_OK,
			   "dotproj cwd", "failed");
	test_expect(test_copy_paths(".", "../dot-copy"), FUN_PACKAGE_COPY_OK,
				"dot source copy");
	test_base_cwd();
	test_expect_file_text("work/raw/dot-copy/hello.txt", "hi",
						  "dot source content");
	test_prepare_case_dir("work/raw/parentproj/child");
	test_check(test_platform_write_file("work/raw/parentproj/top.txt", "top",
										3) == TEST_STATUS_OK,
			   "parentproj top write", "failed");
	test_check(test_platform_write_file("work/raw/parentproj/child/in.txt",
										"in", 2) == TEST_STATUS_OK,
			   "parentproj child write", "failed");
	test_check(test_platform_set_cwd("work/raw/parentproj/child") ==
				   TEST_STATUS_OK,
			   "parentproj cwd", "failed");
	test_expect(test_copy_paths("..", "../../dotdot-src-copy"),
				FUN_PACKAGE_COPY_OK, "dotdot source copy");
	test_base_cwd();
	test_expect_file_text("work/raw/dotdot-src-copy/top.txt", "top",
						  "dotdot source top content");
	test_expect_file_text("work/raw/dotdot-src-copy/child/in.txt", "in",
						  "dotdot source child content");
	test_group_end("Raw path handling");
}

/* ─── Group 5: generic tree copy and entry names ─────────────────── */

static int test_make_default_dir_link(const char *link_path, const char *target,
									  const char *label)
{
	TestCapability junction =
		test_platform_capability(TEST_CAP_JUNCTION_CREATE);
	if (junction.applicable)
		return test_make_link(link_path, target, 2, label);
	return test_make_link(link_path, target, 1, label);
}

static void test_create_deep_path(char *out, size_t cap, const char *base,
								  size_t target_length, const char *unit)
{
	test_copy(out, base);
	size_t unit_length = test_strlen(unit);
	while (test_strlen(out) + 1 + unit_length <= target_length) {
		test_append(out, "/");
		test_append(out, unit);
	}
	(void)cap;
}

static void test_copy_tree_group(void)
{
	test_group_begin();
	test_prepare_case_dir("work/copy/basic/src");
	test_check(test_platform_make_dirs("work/copy/basic/src/empty") ==
				   TEST_STATUS_OK,
			   "basic empty mkdir", "failed");
	test_check(test_platform_make_dirs("work/copy/basic/src/nested/deeper") ==
				   TEST_STATUS_OK,
			   "basic nested mkdir", "failed");
	test_check(test_platform_make_dirs("work/copy/basic/src/nested/empty2") ==
				   TEST_STATUS_OK,
			   "basic nested empty mkdir", "failed");
	test_check(test_platform_write_file("work/copy/basic/src/root.txt", "root",
										4) == TEST_STATUS_OK,
			   "basic root write", "failed");
	const unsigned char binary[] = { 0x00, 0x01, 0xFF, 0x80, 0x7F, 0x41,
									 0x00, 0xFE, 0x10, 0x20, 0x00, 0x7F };
	test_check(test_platform_write_file("work/copy/basic/src/nested/deep.bin",
										binary,
										sizeof(binary)) == TEST_STATUS_OK,
			   "basic binary write", "failed");
	test_check(test_platform_write_pattern_file(
				   "work/copy/basic/src/nested/large.bin", 1024u * 1024u + 123u,
				   7u) == TEST_STATUS_OK,
			   "basic large write", "failed");
	test_expect(test_copy_paths("work/copy/basic/src", "work/copy/basic/dest"),
				FUN_PACKAGE_COPY_OK, "nested tree copy succeeds");
	int clean = 0;
	test_check(test_platform_tree_has_only_real_entries(
				   "work/copy/basic/dest", &clean) == TEST_STATUS_OK &&
				   clean,
			   "copied tree only real entries", "link or non-real entry");
	test_expect_kind("work/copy/basic/dest/empty", TEST_PATH_DIRECTORY,
					 "empty directory preserved");
	test_expect_kind("work/copy/basic/dest/nested/empty2", TEST_PATH_DIRECTORY,
					 "nested empty directory preserved");
	test_expect_kind("work/copy/basic/dest/nested/deeper", TEST_PATH_DIRECTORY,
					 "nested directory preserved");
	test_expect_file_text("work/copy/basic/dest/root.txt", "root",
						  "root file copied");
	int equal = 0;
	test_check(test_platform_file_equals_bytes(
				   "work/copy/basic/dest/nested/deep.bin", binary,
				   sizeof(binary), &equal) == TEST_STATUS_OK &&
				   equal,
			   "binary content preserved", "binary mismatch");
	test_check(
		test_platform_files_equal("work/copy/basic/src/nested/large.bin",
								  "work/copy/basic/dest/nested/large.bin",
								  &equal) == TEST_STATUS_OK &&
			equal,
		"large file copied byte-for-byte", "large file mismatch");

	/* Existing destination untouched. */
	test_prepare_case_dir("work/copy/existing");
	test_check(test_platform_write_file("work/copy/existing/marker.txt", "keep",
										4) == TEST_STATUS_OK,
			   "existing marker write", "failed");
	test_expect(test_copy_paths("work/copy/basic/src", "work/copy/existing"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
				"existing destination rejected");
	test_expect_file_text("work/copy/existing/marker.txt", "keep",
						  "existing destination untouched");

	/* Source validation errors. */
	test_expect(
		test_copy_paths("work/copy/missing", "work/copy/basic/missing-dest"),
		FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND, "missing source rejected");
	test_expect_kind("work/copy/basic/missing-dest", TEST_PATH_MISSING,
					 "missing source creates no destination");
	test_check(test_platform_write_file("work/copy/sourcefile", "x", 1) ==
				   TEST_STATUS_OK,
			   "source file write", "failed");
	test_expect(
		test_copy_paths("work/copy/sourcefile", "work/copy/basic/file-dest"),
		FUN_PACKAGE_COPY_ERR_SOURCE_NOT_DIRECTORY, "file source rejected");
	test_expect(test_copy_paths("work/copy/sourcefile/child",
								"work/copy/basic/child-dest"),
				FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND,
				"source under regular file not found");
	test_expect_kind("work/copy/basic/child-dest", TEST_PATH_MISSING,
					 "file/child creates no destination");

	/* Linux FIFO source -> unsupported entry. */
	TestExpectation fifo_expect = test_platform_expect(TEST_EXPECT_ENTRY_FIFO);
	TestCapability fifo_cap = test_platform_capability(TEST_CAP_FIFO_CREATE);
	test_check(fifo_cap.applicable == fifo_expect.applicable,
			   "FIFO capability and expectation parity", "capability mismatch");
	if (fifo_expect.applicable) {
		test_check(test_platform_create_fifo("work/copy/fifo-source") ==
					   TEST_STATUS_OK,
				   "fifo create", "failed");
		test_expect(test_copy_paths("work/copy/fifo-source",
									"work/copy/basic/fifo-dest"),
					fifo_expect.expected, "FIFO source rejected");
		test_expect_kind("work/copy/basic/fifo-dest", TEST_PATH_MISSING,
						 "FIFO source creates no destination");
		/* Nested FIFO / OTHER source entry rejected with cleanup. */
		test_prepare_case_dir("work/copy/nested-fifo/src");
		test_check(
			test_platform_write_file("work/copy/nested-fifo/src/keep.txt",
									 "keep", 4) == TEST_STATUS_OK,
			"nested fifo marker write", "failed");
		test_check(test_platform_create_fifo(
					   "work/copy/nested-fifo/src/pipe") == TEST_STATUS_OK,
				   "nested fifo create", "failed");
		test_expect(test_copy_paths("work/copy/nested-fifo/src",
									"work/copy/nested-fifo/dest"),
					FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY,
					"nested FIFO source entry rejected");
		test_expect_kind("work/copy/nested-fifo/dest", TEST_PATH_MISSING,
						 "nested FIFO failure cleans destination");
		test_expect_file_text("work/copy/nested-fifo/src/keep.txt", "keep",
							  "nested FIFO source unchanged");
		test_expect_kind("work/copy/nested-fifo/src/pipe", TEST_PATH_OTHER,
						 "nested FIFO source entry remains");
	}

	/* Invalid UTF-8 entry name on Linux. */
	TestExpectation invalid_entry =
		test_platform_expect(TEST_EXPECT_ENTRY_INVALID_UTF8_NAME);
	TestCapability utf8_entry_cap =
		test_platform_capability(TEST_CAP_INVALID_UTF8_NAME);
	test_check(utf8_entry_cap.applicable == invalid_entry.applicable,
			   "invalid UTF-8 entry capability and expectation parity",
			   "capability mismatch");
	if (invalid_entry.applicable) {
		test_prepare_case_dir("work/copy/badname-linux/src");
		test_check(
			test_platform_write_file("work/copy/badname-linux/src/keep.txt",
									 "keep", 4) == TEST_STATUS_OK,
			"invalid entry marker write", "failed");
		test_check(test_platform_create_invalid_utf8_entry(
					   "work/copy/badname-linux/src") == TEST_STATUS_OK,
				   "invalid UTF-8 entry create", "failed");
		test_expect(test_copy_paths("work/copy/badname-linux/src",
									"work/copy/badname-linux/dest"),
					invalid_entry.expected,
					"invalid UTF-8 source entry rejected");
		test_expect_kind("work/copy/badname-linux/dest", TEST_PATH_MISSING,
						 "invalid UTF-8 entry cleans destination");
		test_expect_file_text("work/copy/badname-linux/src/keep.txt", "keep",
							  "invalid UTF-8 source unchanged");
	}

	/* Unpaired surrogate entry name on Windows. */
	TestExpectation surrogate_entry =
		test_platform_expect(TEST_EXPECT_ENTRY_SURROGATE_NAME);
	if (surrogate_entry.applicable) {
		test_prepare_case_dir("work/copy/surrogate/src");
		test_check(test_platform_write_file("work/copy/surrogate/src/keep.txt",
											"keep", 4) == TEST_STATUS_OK,
				   "surrogate marker write", "failed");
		test_check(test_platform_create_surrogate_entry(
					   "work/copy/surrogate/src") == TEST_STATUS_OK,
				   "surrogate entry create", "failed");
		test_expect(test_copy_paths("work/copy/surrogate/src",
									"work/copy/surrogate/dest"),
					surrogate_entry.expected,
					"surrogate source entry rejected");
		test_expect_kind("work/copy/surrogate/dest", TEST_PATH_MISSING,
						 "surrogate entry cleans destination");
		test_expect_file_text("work/copy/surrogate/src/keep.txt", "keep",
							  "surrogate source marker unchanged");
		int found = 0;
		test_check(test_platform_dir_has_prefix("work/copy/surrogate/src",
												"bad",
												&found) == TEST_STATUS_OK &&
					   found,
				   "surrogate source entry remains", "entry missing");
	}

	/* Overlap destination inside source. */
	test_prepare_case_dir("work/copy/overlap/src/sub");
	test_check(test_platform_write_file("work/copy/overlap/src/top.txt", "top",
										3) == TEST_STATUS_OK,
			   "overlap source write", "failed");
	test_expect(test_copy_paths("work/copy/overlap/src",
								"work/copy/overlap/src/sub/dest"),
				FUN_PACKAGE_COPY_ERR_SOURCE_OVERLAP,
				"destination inside source rejected");
	test_expect_kind("work/copy/overlap/src/sub/dest", TEST_PATH_MISSING,
					 "overlap removes destination");
	test_expect_file_text("work/copy/overlap/src/top.txt", "top",
						  "overlap leaves source unchanged");
	test_expect(test_copy_paths("work/copy/overlap/src",
								"work/copy/overlap/src/dest2"),
				FUN_PACKAGE_COPY_ERR_SOURCE_OVERLAP,
				"direct child destination overlap rejected");
	test_expect_kind("work/copy/overlap/src/dest2", TEST_PATH_MISSING,
					 "direct overlap removes destination");

	/* Injected cleanup failure returns IO instead of SOURCE_SYMLINK. */
	test_prepare_case_dir("work/copy/inject/src");
	test_check(test_platform_write_file("work/copy/inject/src/file.txt", "data",
										4) == TEST_STATUS_OK,
			   "inject source write", "failed");
	test_check(test_platform_make_dirs("work/copy/inject/target") ==
				   TEST_STATUS_OK,
			   "inject target mkdir", "failed");
	char inject_abs_target[2048];
	test_check(
		test_platform_get_absolute("work/copy/inject/target", inject_abs_target,
								   sizeof(inject_abs_target)) == TEST_STATUS_OK,
		"inject target absolute", "failed");
	test_check(test_make_default_dir_link("work/copy/inject/src/link",
										  inject_abs_target,
										  "inject nested link") != 0,
			   "inject link created", "failed");
	test_reset_injections();
	g_remove_tree_fail_all = 1;
	FunPackageOps ops = test_ops_with_injections();
	test_expect(test_copy_paths_ops(&ops, "work/copy/inject/src",
									"work/copy/inject/dest"),
				FUN_PACKAGE_COPY_ERR_IO, "cleanup removal failure returns IO");
	test_check(test_platform_remove_tree("work/copy/inject/dest") ==
				   TEST_STATUS_OK,
			   "cleanup failed destination removed", "failed");
	test_reset_injections();

	/* Injected child directory collision maps DESTINATION_EXISTS to IO. */
	test_prepare_case_dir("work/copy/childcoll/src/sub");
	test_check(test_platform_write_file("work/copy/childcoll/src/sub/file.txt",
										"x", 1) == TEST_STATUS_OK,
			   "child collision write", "failed");
	test_reset_injections();
	g_create_dir_collision_after = 2;
	ops = test_ops_with_injections();
	test_expect(test_copy_paths_ops(&ops, "work/copy/childcoll/src",
									"work/copy/childcoll/dest"),
				FUN_PACKAGE_COPY_ERR_IO, "child collision mapped to IO");
	test_expect_kind("work/copy/childcoll/dest", TEST_PATH_MISSING,
					 "child collision cleanup removes destination");
	test_reset_injections();

	/* Injected child validate_path PATH_TOO_LONG cleaned up. */
	test_prepare_case_dir("work/copy/childvalid/src/child");
	test_check(
		test_platform_write_file("work/copy/childvalid/src/child/file.txt", "x",
								 1) == TEST_STATUS_OK,
		"child validate write", "failed");
	test_reset_injections();
	g_validate_path_fail_contains = "/child";
	ops = test_ops_with_injections();
	test_expect(test_copy_paths_ops(&ops, "work/copy/childvalid/src",
									"work/copy/childvalid/dest"),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"injected child component too long");
	test_expect_kind("work/copy/childvalid/dest", TEST_PATH_MISSING,
					 "injected child path failure cleans destination");
	test_expect_kind("work/copy/childvalid/src/child/file.txt",
					 TEST_PATH_REGULAR_FILE, "injected child source unchanged");
	test_reset_injections();

	/* Injected copy_file IO failure propagates IO and cleans destination. */
	test_prepare_case_dir("work/copy/copyio/src");
	test_check(test_platform_write_file("work/copy/copyio/src/a.txt", "data",
										4) == TEST_STATUS_OK,
			   "copyio source write", "failed");
	test_reset_injections();
	g_copy_file_fail_error = FUN_PACKAGE_COPY_ERR_IO;
	ops = test_ops_with_injections();
	test_expect(test_copy_paths_ops(&ops, "work/copy/copyio/src",
									"work/copy/copyio/dest"),
				FUN_PACKAGE_COPY_ERR_IO,
				"injected copy_file IO failure propagated");
	test_expect_kind("work/copy/copyio/dest", TEST_PATH_MISSING,
					 "copy_file IO failure cleans destination");
	test_expect_file_text("work/copy/copyio/src/a.txt", "data",
						  "copy_file IO failure leaves source unchanged");
	test_reset_injections();

	/* Child copy_file DESTINATION_EXISTS maps to IO with cleanup. */
	test_prepare_case_dir("work/copy/copycoll/src");
	test_check(test_platform_write_file("work/copy/copycoll/src/a.txt", "data",
										4) == TEST_STATUS_OK,
			   "copycoll source write", "failed");
	test_reset_injections();
	g_copy_file_fail_error = FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	ops = test_ops_with_injections();
	test_expect(test_copy_paths_ops(&ops, "work/copy/copycoll/src",
									"work/copy/copycoll/dest"),
				FUN_PACKAGE_COPY_ERR_IO, "child file collision mapped to IO");
	test_expect_kind("work/copy/copycoll/dest", TEST_PATH_MISSING,
					 "child file collision cleans destination");
	test_expect_file_text("work/copy/copycoll/src/a.txt", "data",
						  "child file collision leaves source unchanged");
	test_reset_injections();

	/* Copy-tree ops seam rejects NULL ops before touching filesystem. */
	test_expect(fun_package_copy_tree_with_ops(
					NULL, "work/copy/basic/src",
					test_strlen("work/copy/basic/src"),
					"work/copy/basic/nullops-dest",
					test_strlen("work/copy/basic/nullops-dest")),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT,
				"copy_tree_with_ops null ops rejected");
	test_expect_kind("work/copy/basic/nullops-dest", TEST_PATH_MISSING,
					 "null ops copy creates nothing");

	/* Copy-tree destination entry_kind error propagates unchanged. */
	test_prepare_case_dir("work/copy/ekdest/src");
	test_check(test_platform_write_file("work/copy/ekdest/src/a.txt", "a", 1) ==
				   TEST_STATUS_OK,
			   "copy-tree dest ek write", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = "work/copy/ekdest/dest";
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	ops = test_ops_with_injections();
	test_expect(test_copy_paths_ops(&ops, "work/copy/ekdest/src",
									"work/copy/ekdest/dest"),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"copy-tree destination entry_kind error propagates");
	test_expect_kind("work/copy/ekdest/dest", TEST_PATH_MISSING,
					 "copy-tree dest entry_kind error creates nothing");
	test_expect_file_text("work/copy/ekdest/src/a.txt", "a",
						  "copy-tree dest entry_kind error source unchanged");
	test_reset_injections();

	/* Copy-tree same_directory error propagates and cleans destination. */
	test_prepare_case_dir("work/copy/sameerr/src/sub");
	test_check(test_platform_write_file("work/copy/sameerr/src/sub/file.txt",
										"x", 1) == TEST_STATUS_OK,
			   "copy-tree same_directory write", "failed");
	test_reset_injections();
	g_same_directory_fail_error = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	ops = test_ops_with_injections();
	test_expect(test_copy_paths_ops(&ops, "work/copy/sameerr/src",
									"work/copy/sameerr/dest"),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"copy-tree same_directory error propagates");
	test_expect_kind("work/copy/sameerr/dest", TEST_PATH_MISSING,
					 "copy-tree same_directory error cleans destination");
	test_expect_file_text("work/copy/sameerr/src/sub/file.txt", "x",
						  "copy-tree same_directory error source unchanged");
	test_reset_injections();

	/* Windows source entry named 150 e-acute (300 UTF-8 byte component). */
	TestCapability wide_component =
		test_platform_capability(TEST_CAP_WIDE_COMPONENT_NAME);
	if (wide_component.applicable) {
		test_prepare_case_dir("work/copy/wide/src");
		test_check(test_platform_write_file("work/copy/wide/src/keep.txt",
											"keep", 4) == TEST_STATUS_OK,
				   "wide component marker write", "failed");
		char wide_name[301];
		test_fill_repeat(wide_name, "\xC3\xA9", 2, 150);
		char wide_path[400];
		test_join_path(wide_path, "work/copy/wide/src", wide_name);
		test_check(test_platform_write_file(wide_path, "wide", 4) ==
					   TEST_STATUS_OK,
				   "wide component entry create", "failed");
		test_expect(test_copy_paths("work/copy/wide/src",
									"work/copy/wide/dest"),
					FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
					"300-byte component child rejected");
		test_expect_kind("work/copy/wide/dest", TEST_PATH_MISSING,
						 "wide component failure cleans destination");
		test_expect_file_text("work/copy/wide/src/keep.txt", "keep",
							  "wide component source unchanged");
	}

	/* Composed source child path crossing 4096 bytes. */
	test_prepare_case_dir("work/copy/overflow");
	char deep_unit[240];
	for (int i = 0; i < 200; i++)
		deep_unit[i] = 'd';
	deep_unit[200] = '\0';
	char deep_source[4096];
	test_create_deep_path(deep_source, sizeof(deep_source),
						  "work/copy/overflow/src", 4045, deep_unit);
	test_check(test_platform_make_dirs(deep_source) == TEST_STATUS_OK,
			   "overflow deep source mkdir", "failed");
	char child_name[256];
	for (int i = 0; i < 250; i++)
		child_name[i] = 'c';
	child_name[250] = '\0';
	int child_created = 0;
	if (test_platform_set_cwd(deep_source) == TEST_STATUS_OK) {
		if (test_platform_write_file(child_name, "child", 5) == TEST_STATUS_OK)
			child_created = 1;
		test_base_cwd();
	}
	if (!child_created) {
		char child_path[4300];
		test_join_path(child_path, deep_source, child_name);
		if (test_platform_write_file(child_path, "child", 5) == TEST_STATUS_OK)
			child_created = 1;
	}
	test_check(child_created, "overflow source child create", "failed");
	test_expect(test_copy_paths(deep_source, "work/copy/overflow/short-dest"),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"composed source child overflow rejected");
	test_expect_kind("work/copy/overflow/short-dest", TEST_PATH_MISSING,
					 "source child overflow cleans destination");
	int deep_child_exists = 0;
	if (test_platform_set_cwd(deep_source) == TEST_STATUS_OK) {
		TestPathKind kind = TEST_PATH_MISSING;
		if (test_platform_path_kind(child_name, &kind) == TEST_STATUS_OK &&
			kind == TEST_PATH_REGULAR_FILE)
			deep_child_exists = 1;
		test_base_cwd();
	}
	if (!deep_child_exists) {
		char child_path[4300];
		test_join_path(child_path, deep_source, child_name);
		TestPathKind kind = TEST_PATH_MISSING;
		if (test_platform_path_kind(child_path, &kind) == TEST_STATUS_OK &&
			kind == TEST_PATH_REGULAR_FILE)
			deep_child_exists = 1;
	}
	test_check(deep_child_exists, "source child overflow source unchanged",
			   "source child missing after failure");
	if (test_platform_set_cwd(deep_source) == TEST_STATUS_OK) {
		(void)test_platform_remove_tree(child_name);
		test_base_cwd();
	}

	/* Composed destination child path crossing 4096 bytes. */
	test_prepare_case_dir("work/copy/overflow2/src");
	char source_child_name[256];
	for (int i = 0; i < 250; i++)
		source_child_name[i] = 's';
	source_child_name[250] = '\0';
	char source_child_path[400];
	test_join_path(source_child_path, "work/copy/overflow2/src",
				   source_child_name);
	test_check(test_platform_write_file(source_child_path, "short", 5) ==
				   TEST_STATUS_OK,
			   "destination overflow source write", "failed");
	char deep_dest_parent[4096];
	test_create_deep_path(deep_dest_parent, sizeof(deep_dest_parent),
						  "work/copy/overflow2/destroot", 3870, deep_unit);
	test_check(test_platform_make_dirs(deep_dest_parent) == TEST_STATUS_OK,
			   "destination overflow parent mkdir", "failed");
	char deep_destination[4096];
	test_copy(deep_destination, deep_dest_parent);
	test_append(deep_destination, "/dest");
	test_expect(test_copy_paths("work/copy/overflow2/src", deep_destination),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"composed destination child overflow rejected");
	test_expect_kind(deep_destination, TEST_PATH_MISSING,
					 "destination child overflow cleans destination");
	test_expect_kind(source_child_path, TEST_PATH_REGULAR_FILE,
					 "destination child overflow source unchanged");
	test_group_end("Generic tree copy and entry names");
}

/* ─── Group 6: symlink and reparse rejection ─────────────────────── */

static void test_symlink_rejection(void)
{
	test_group_begin();
	test_prepare_case_dir("work/links/target");
	test_check(test_platform_write_file("work/links/target/inside.txt",
										"inside", 6) == TEST_STATUS_OK,
			   "link target write", "failed");
	char abs_target[2048];
	test_check(test_platform_get_absolute("work/links/target", abs_target,
										  sizeof(abs_target)) == TEST_STATUS_OK,
			   "link target absolute", "failed");
	test_check(test_make_default_dir_link("work/links/link", abs_target,
										  "root directory link") != 0,
			   "root link created", "failed");

	const char *root_forms[] = { "work/links/link", "work/links/link/",
								 "work/links/link//", "work/links/link/.",
								 "work/links/link/./" };
	for (size_t i = 0; i < sizeof(root_forms) / sizeof(root_forms[0]); i++) {
		char destination[128];
		test_copy(destination, "work/links/root-out-");
		size_t destination_length = test_strlen(destination);
		destination[destination_length] = (char)('0' + i);
		destination[destination_length + 1] = '\0';
		test_expect(test_copy_paths(root_forms[i], destination),
					FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
					"root link form rejected");
		test_expect_kind(destination, TEST_PATH_MISSING,
						 "root link form creates no destination");
	}
	test_expect_file_text("work/links/target/inside.txt", "inside",
						  "root link target untouched");
	const char *ancestor_forms[] = { "work/links/link/sub",
									 "work/links/link/../target" };
	for (size_t i = 0; i < 2; i++) {
		test_expect(
			test_copy_paths(ancestor_forms[i], "work/links/ancestor-out"),
			FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK, "link ancestor rejected");
		test_expect_kind("work/links/ancestor-out", TEST_PATH_MISSING,
						 "link ancestor creates no destination");
	}
	test_expect_file_text("work/links/target/inside.txt", "inside",
						  "link ancestor target untouched");

	TestCapability drive_cap = test_platform_capability(TEST_CAP_DRIVE_PATHS);
	if (drive_cap.applicable) {
		const char *windows_forms[] = { "work/links/link\\",
										"work/links/link\\.",
										"work/links/link\\sub",
										"work\\links/link\\sub" };
		for (size_t i = 0; i < 4; i++) {
			test_expect(test_copy_paths(windows_forms[i], "work/links/win-out"),
						FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
						"Windows link form rejected");
			test_expect_kind("work/links/win-out", TEST_PATH_MISSING,
							 "Windows link form leaves no destination");
		}
		char abs_link[2048];
		test_check(test_platform_get_absolute("work/links/link", abs_link,
											  sizeof(abs_link)) ==
					   TEST_STATUS_OK,
				   "drive link absolute", "failed");
		char drive_ancestor[2300];
		test_copy(drive_ancestor, abs_link);
		test_append(drive_ancestor, "\\sub");
		test_expect(test_copy_paths(drive_ancestor, "work/links/drive-out"),
					FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
					"drive ancestor link rejected");
		TestCapability unc_cap =
			test_platform_capability(TEST_CAP_UNC_LOOPBACK);
		if (unc_cap.applicable && unc_cap.available) {
			char unc_link[2048];
			if (test_platform_build_unc_loopback_path(
					"work/links/link", unc_link, sizeof(unc_link)) ==
				TEST_STATUS_OK) {
				char unc_ancestor[2300];
				test_copy(unc_ancestor, unc_link);
				test_append(unc_ancestor, "\\sub");
				test_expect(test_copy_paths(unc_ancestor, "work/links/unc-out"),
							FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
							"UNC ancestor link rejected");
			}
		}
		test_check(test_platform_set_cwd("work/links") == TEST_STATUS_OK,
				   "relative link cwd", "failed");
		test_expect(test_copy_paths("link/sub", "rel-out"),
					FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
					"relative link ancestor rejected");
		test_expect(test_copy_paths("link/../target", "rel-out"),
					FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
					"relative link dotdot rejected");
		test_base_cwd();
		test_expect_kind("work/links/rel-out", TEST_PATH_MISSING,
						 "relative link creates no destination");
	}

	/* Nested directory link/junction rejected with cleanup. */
	test_prepare_case_dir("work/links/nested-dir/src");
	test_check(test_platform_write_file("work/links/nested-dir/src/keep.txt",
										"keep", 4) == TEST_STATUS_OK,
			   "nested dir link marker write", "failed");
	test_check(test_make_default_dir_link("work/links/nested-dir/src/nested",
										  abs_target,
										  "nested directory link") != 0,
			   "nested dir link created", "failed");
	test_expect(test_copy_paths("work/links/nested-dir/src",
								"work/links/nested-dir/dest"),
				FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
				"nested directory link rejected");
	test_expect_kind("work/links/nested-dir/dest", TEST_PATH_MISSING,
					 "nested directory link cleans destination");
	test_expect_file_text("work/links/target/inside.txt", "inside",
						  "nested directory link target untouched");

	/* Nested file symlink (SKIP only when creation privilege denied). */
	TestCapability symlink_cap =
		test_platform_capability(TEST_CAP_SYMLINK_CREATE);
	if (symlink_cap.applicable) {
		test_prepare_case_dir("work/links/nested-file/src");
		test_check(
			test_platform_write_file("work/links/nested-file/src/keep.txt",
									 "keep", 4) == TEST_STATUS_OK,
			"nested file link marker write", "failed");
		char abs_file_target[2048];
		test_check(test_platform_get_absolute(
					   "work/links/target/inside.txt", abs_file_target,
					   sizeof(abs_file_target)) == TEST_STATUS_OK,
				   "file link target absolute", "failed");
		if (test_make_link("work/links/nested-file/src/filelink",
						   abs_file_target, 0, "nested file symlink")) {
			test_expect(test_copy_paths("work/links/nested-file/src",
										"work/links/nested-file/dest"),
						FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
						"nested file symlink rejected");
			test_expect_kind("work/links/nested-file/dest", TEST_PATH_MISSING,
							 "nested file symlink cleans destination");
			test_expect_file_text("work/links/target/inside.txt", "inside",
								  "nested file symlink target untouched");
		}
		/* Directory symbolic link attempt (SKIP only when denied). */
		if (test_make_link("work/links/dir-symlink", abs_target, 1,
						   "root directory symlink")) {
			test_expect(test_copy_paths("work/links/dir-symlink",
										"work/links/dirsym-out"),
						FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
						"directory symlink root rejected");
			test_expect_kind("work/links/dirsym-out", TEST_PATH_MISSING,
							 "directory symlink root cleans destination");
			test_prepare_case_dir("work/links/nested-dirsym/src");
			test_check(test_platform_write_file(
						   "work/links/nested-dirsym/src/keep.txt", "keep",
						   4) == TEST_STATUS_OK,
					   "nested dir symlink marker write", "failed");
			if (test_make_link("work/links/nested-dirsym/src/link", abs_target,
							   1, "nested directory symlink")) {
				test_expect(test_copy_paths("work/links/nested-dirsym/src",
											"work/links/nested-dirsym/dest"),
							FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
							"nested directory symlink rejected");
				test_expect_kind("work/links/nested-dirsym/dest",
								 TEST_PATH_MISSING,
								 "nested directory symlink cleans destination");
			}
		}
	}
	test_group_end("Symlink and reparse rejection");
}

static FunPackageCopyError test_arch_entry_kind(const char *path,
												FunPackageEntryKind *kind)
{
	return fun_package_arch_entry_kind(path, test_strlen(path), kind);
}

static FunPackageCopyError test_arch_source_kind(const char *path,
												 FunPackageEntryKind *kind)
{
	return fun_package_arch_source_kind(path, test_strlen(path), kind);
}

static FunPackageCopyError test_arch_create_directory(const char *path)
{
	return fun_package_arch_create_directory(path, test_strlen(path));
}

static FunPackageCopyError test_arch_rename(const char *from, const char *to)
{
	return fun_package_arch_rename(from, test_strlen(from), to,
								   test_strlen(to));
}

static FunPackageCopyError test_arch_same_directory(const char *a,
													const char *b, int *same)
{
	return fun_package_arch_same_directory(a, test_strlen(a), b, test_strlen(b),
										   same);
}

static FunPackageCopyError
test_arch_list_directory(const char *path, FunPackageListCallback callback,
						 void *context)
{
	return fun_package_arch_list_directory(path, test_strlen(path), callback,
										   context);
}

static FunPackageCopyError test_arch_remove_tree(const char *path)
{
	return fun_package_arch_remove_tree(path, test_strlen(path));
}

/* ─── Group 7: direct backend mapping tests ──────────────────────── */

static int test_list_counter(const char *name, size_t name_length,
							 FunPackageEntryKind kind, void *context)
{
	(void)name;
	(void)name_length;
	(void)kind;
	int *count = (int *)context;
	(*count)++;
	return 0;
}

static void test_direct_backend(void)
{
	test_group_begin();
	test_prepare_case_dir("work/direct");

	/* validate_path component limits on both platforms. */
	char path[512];
	test_copy(path, "work/direct/");
	size_t base = test_strlen(path);
	for (int i = 0; i < 256; i++)
		path[base + (size_t)i] = 'a';
	path[base + 256] = '\0';
	test_expect(fun_package_arch_validate_path(path, test_strlen(path)),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"arch validate_path 256 ASCII component");
	char acutes[600];
	test_copy(acutes, "work/direct/");
	base = test_strlen(acutes);
	for (int i = 0; i < 200; i++) {
		acutes[base + (size_t)i * 2] = (char)0xC3;
		acutes[base + (size_t)i * 2 + 1] = (char)0xA9;
	}
	acutes[base + 400] = '\0';
	test_expect(fun_package_arch_validate_path(acutes, test_strlen(acutes)),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"arch validate_path 200 e-acute component");
	acutes[base + 200] = '\0';
	test_expect(fun_package_arch_validate_path(acutes, test_strlen(acutes)),
				FUN_PACKAGE_COPY_OK,
				"arch validate_path 100 e-acute component");
	TestExpectation syntax_expect =
		test_platform_expect(TEST_EXPECT_PATH_FORBIDDEN_SYNTAX);
	test_expect(fun_package_arch_validate_path("bad*name", 8),
				syntax_expect.expected,
				"arch validate_path forbidden syntax policy");

	TestCapability device_cap =
		test_platform_capability(TEST_CAP_DEVICE_NAMESPACE);
	if (device_cap.applicable) {
		const char *invalid_paths[] = {
			"\\\\?\\C:\\x",	  "\\\\?\\UNC\\localhost\\C$\\x",
			"\\\\.\\pipe\\x", "//./pipe/x",
			"\\/./pipe/x",	  "//?/C:/x"
		};
		for (size_t i = 0; i < 6; i++) {
			test_expect(fun_package_arch_validate_path(
							invalid_paths[i], test_strlen(invalid_paths[i])),
						FUN_PACKAGE_COPY_ERR_INVALID_PATH,
						"arch validate_path prefixed/device rejected");
		}
	}

	/* Existing file/directory/missing kinds. */
	test_check(test_platform_write_file("work/direct/file", "f", 1) ==
				   TEST_STATUS_OK,
			   "direct file write", "failed");
	test_check(test_platform_make_dirs("work/direct/dir") == TEST_STATUS_OK,
			   "direct dir mkdir", "failed");
	FunPackageEntryKind kind = FUN_PACKAGE_ENTRY_MISSING;
	test_expect(test_arch_entry_kind("work/direct/file", &kind),
				FUN_PACKAGE_COPY_OK, "arch entry_kind file");
	test_check(kind == FUN_PACKAGE_ENTRY_REGULAR_FILE,
			   "arch entry_kind file kind", "wrong kind");
	test_expect(test_arch_entry_kind("work/direct/dir", &kind),
				FUN_PACKAGE_COPY_OK, "arch entry_kind directory");
	test_check(kind == FUN_PACKAGE_ENTRY_DIRECTORY,
			   "arch entry_kind directory kind", "wrong kind");
	test_expect(test_arch_entry_kind("work/direct/missing", &kind),
				FUN_PACKAGE_COPY_OK, "arch entry_kind missing");
	test_check(kind == FUN_PACKAGE_ENTRY_MISSING,
			   "arch entry_kind missing kind", "wrong kind");
	test_expect(test_arch_entry_kind("work/direct/file/child", &kind),
				FUN_PACKAGE_COPY_OK, "arch entry_kind file/child");
	test_check(kind == FUN_PACKAGE_ENTRY_MISSING,
			   "arch entry_kind file/child missing", "wrong kind");
	kind = FUN_PACKAGE_ENTRY_MISSING;
	test_expect(test_arch_source_kind("work/direct/dir", &kind),
				FUN_PACKAGE_COPY_OK, "arch source_kind directory");
	test_check(kind == FUN_PACKAGE_ENTRY_DIRECTORY,
			   "arch source_kind directory kind", "wrong kind");
	kind = FUN_PACKAGE_ENTRY_MISSING;
	test_expect(test_arch_source_kind("work/direct/file", &kind),
				FUN_PACKAGE_COPY_OK, "arch source_kind file");
	test_check(kind == FUN_PACKAGE_ENTRY_REGULAR_FILE,
			   "arch source_kind file kind", "wrong kind");
	kind = FUN_PACKAGE_ENTRY_MISSING;
	test_expect(test_arch_source_kind("work/direct/missing", &kind),
				FUN_PACKAGE_COPY_OK, "arch source_kind missing");
	test_check(kind == FUN_PACKAGE_ENTRY_MISSING,
			   "arch source_kind missing kind", "wrong kind");

	/* Root-only and dot source_kind paths resolve to directory. */
	const char *roots[] = { ".", "..", "/" };
	for (size_t i = 0; i < 3; i++) {
		kind = FUN_PACKAGE_ENTRY_MISSING;
		test_expect(test_arch_source_kind(roots[i], &kind), FUN_PACKAGE_COPY_OK,
					"arch source_kind root path");
		test_check(kind == FUN_PACKAGE_ENTRY_DIRECTORY,
				   "arch source_kind root directory", "not directory");
	}
	kind = FUN_PACKAGE_ENTRY_MISSING;
	test_expect(test_arch_source_kind("work/direct/file/child", &kind),
				FUN_PACKAGE_COPY_OK, "arch source_kind file/child");
	test_check(kind == FUN_PACKAGE_ENTRY_MISSING,
			   "arch source_kind file/child missing", "wrong kind");

	/* Directory link/junction kind forms on both platforms. */
	test_check(test_platform_make_dirs("work/direct/target") == TEST_STATUS_OK,
			   "direct target mkdir", "failed");
	test_check(test_platform_write_file("work/direct/target/inside.txt",
										"inside", 6) == TEST_STATUS_OK,
			   "direct target write", "failed");
	char abs_target[2048];
	test_check(test_platform_get_absolute("work/direct/target", abs_target,
										  sizeof(abs_target)) == TEST_STATUS_OK,
			   "direct target absolute", "failed");
	test_check(test_make_default_dir_link("work/direct/link", abs_target,
										  "direct directory link") != 0,
			   "direct link created", "failed");
	const char *link_forms[] = { "work/direct/link", "work/direct/link/",
								 "work/direct/link//", "work/direct/link/.",
								 "work/direct/link/./" };
	for (size_t i = 0; i < 5; i++) {
		kind = FUN_PACKAGE_ENTRY_MISSING;
		test_expect(test_arch_entry_kind(link_forms[i], &kind),
					FUN_PACKAGE_COPY_OK, "arch entry_kind link root form");
		test_check(kind == FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE,
				   "arch entry_kind link reparse", "wrong kind");
		test_expect(test_arch_source_kind(link_forms[i], &kind),
					FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
					"arch source_kind link root form rejected");
	}
	test_expect(test_arch_entry_kind("work/direct/link/sub", &kind),
				FUN_PACKAGE_COPY_OK, "arch entry_kind link/sub");
	test_expect(test_arch_source_kind("work/direct/link/sub", &kind),
				FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
				"arch source_kind link/sub rejected");
	test_expect(test_arch_source_kind("work/direct/link/../target", &kind),
				FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
				"arch source_kind link/../target rejected");

	TestCapability drive_cap = test_platform_capability(TEST_CAP_DRIVE_PATHS);
	if (drive_cap.applicable) {
		const char *backslash_forms[] = { "work/direct/link\\",
										  "work/direct/link\\.",
										  "work/direct/link\\sub" };
		for (size_t i = 0; i < 3; i++) {
			test_expect(test_arch_entry_kind(backslash_forms[i], &kind),
						FUN_PACKAGE_COPY_OK,
						"Windows entry_kind backslash form");
		}
		test_expect(test_arch_entry_kind("work/direct/link\\", &kind),
					FUN_PACKAGE_COPY_OK, "Windows entry_kind backslash root");
		test_check(kind == FUN_PACKAGE_ENTRY_SYMLINK_OR_REPARSE,
				   "Windows backslash root reparse", "wrong kind");
		const char *source_backslash[] = { "work/direct/link\\",
										   "work/direct/link\\.",
										   "work/direct/link\\sub",
										   "work/direct/link/../target" };
		for (size_t i = 0; i < 4; i++) {
			test_expect(test_arch_source_kind(source_backslash[i], &kind),
						FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
						"Windows source_kind backslash link rejected");
		}
		char abs_link[2048];
		test_check(test_platform_get_absolute("work/direct/link", abs_link,
											  sizeof(abs_link)) ==
					   TEST_STATUS_OK,
				   "direct link absolute", "failed");
		char abs_ancestor[2300];
		test_copy(abs_ancestor, abs_link);
		test_append(abs_ancestor, "\\sub");
		test_expect(test_arch_source_kind(abs_ancestor, &kind),
					FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
					"Windows drive source_kind link ancestor");
		TestCapability unc_cap =
			test_platform_capability(TEST_CAP_UNC_LOOPBACK);
		if (unc_cap.applicable) {
			kind = FUN_PACKAGE_ENTRY_MISSING;
			test_expect(test_arch_entry_kind(
							"\\\\localhost\\fun-cli-missing-share-xyz\\dir",
							&kind),
						FUN_PACKAGE_COPY_OK, "Windows entry_kind missing UNC");
			test_check(kind == FUN_PACKAGE_ENTRY_MISSING,
					   "Windows missing UNC kind", "wrong kind");
			if (unc_cap.available) {
				kind = FUN_PACKAGE_ENTRY_MISSING;
				test_expect(test_arch_source_kind("\\\\localhost\\C$", &kind),
							FUN_PACKAGE_COPY_OK,
							"Windows source_kind UNC share root");
				test_check(kind == FUN_PACKAGE_ENTRY_DIRECTORY,
						   "Windows UNC share root directory", "not directory");
				char unc_link[2048];
				if (test_platform_build_unc_loopback_path(
						"work/direct/link", unc_link, sizeof(unc_link)) ==
					TEST_STATUS_OK) {
					char unc_ancestor[2300];
					test_copy(unc_ancestor, unc_link);
					test_append(unc_ancestor, "\\sub");
					test_expect(test_arch_source_kind(unc_ancestor, &kind),
								FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
								"Windows UNC source_kind link ancestor");
				}
			}
			kind = FUN_PACKAGE_ENTRY_MISSING;
			test_expect(test_arch_source_kind("C:\\", &kind),
						FUN_PACKAGE_COPY_OK, "Windows source_kind drive root");
			test_check(kind == FUN_PACKAGE_ENTRY_DIRECTORY,
					   "Windows drive root directory", "not directory");
		}
		test_check(test_platform_set_cwd("work/direct") == TEST_STATUS_OK,
				   "direct relative cwd", "failed");
		kind = FUN_PACKAGE_ENTRY_MISSING;
		test_expect(test_arch_source_kind("link/sub", &kind),
					FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
					"Windows relative source_kind link ancestor");
		test_base_cwd();
	}

	/* Create-directory and rename collisions. */
	test_expect(test_arch_create_directory("work/direct/dir"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
				"arch create_directory existing dir");
	test_expect(test_arch_create_directory("work/direct/file"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
				"arch create_directory existing file");
	test_expect(test_arch_create_directory("work/direct/newdir"),
				FUN_PACKAGE_COPY_OK, "arch create_directory new dir");
	test_check(test_platform_write_file("work/direct/ren-a", "A", 1) ==
				   TEST_STATUS_OK,
			   "rename file a write", "failed");
	test_check(test_platform_write_file("work/direct/ren-b", "B", 1) ==
				   TEST_STATUS_OK,
			   "rename file b write", "failed");
	test_expect(test_arch_rename("work/direct/ren-a", "work/direct/ren-b"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
				"arch rename file collision");
	test_expect_file_text("work/direct/ren-a", "A",
						  "rename collision leaves source file");
	test_expect_file_text("work/direct/ren-b", "B",
						  "rename collision leaves target file");
	test_check(
		test_platform_make_dirs("work/direct/ren-d1") == TEST_STATUS_OK &&
			test_platform_make_dirs("work/direct/ren-d2") == TEST_STATUS_OK,
		"rename dirs mkdir", "failed");
	test_expect(test_arch_rename("work/direct/ren-d1", "work/direct/ren-d2"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
				"arch rename dir collision");
	test_expect_kind("work/direct/ren-d1", TEST_PATH_DIRECTORY,
					 "rename dir collision leaves source dir");
	test_expect_kind("work/direct/ren-d2", TEST_PATH_DIRECTORY,
					 "rename dir collision leaves target dir");
	test_expect(test_arch_rename("work/direct/ren-a", "work/direct/ren-c"),
				FUN_PACKAGE_COPY_OK, "arch rename success");
	test_expect_kind("work/direct/ren-a", TEST_PATH_MISSING,
					 "arch rename moves source");
	test_expect_file_text("work/direct/ren-c", "A", "arch rename content");

	/* same_directory identity check. */
	int same = -1;
	test_expect(test_arch_same_directory("work/direct/dir", "work/direct/dir",
										 &same),
				FUN_PACKAGE_COPY_OK, "arch same_directory same");
	test_check(same == 1, "arch same_directory equal", "not equal");
	test_expect(test_arch_same_directory("work/direct/dir",
										 "work/direct/target", &same),
				FUN_PACKAGE_COPY_OK, "arch same_directory different");
	test_check(same == 0, "arch same_directory distinct", "equal");

	/* Listing callback normal directory. */
	int list_count = 0;
	test_expect(test_arch_list_directory("work/direct/target",
										 test_list_counter, &list_count),
				FUN_PACKAGE_COPY_OK, "arch list_directory normal");
	test_check(list_count == 1, "arch list_directory entry count",
			   "unexpected entry count");

	/* dir_has_prefix semantics for empty, missing, and matching dirs. */
	test_check(test_platform_make_dirs("work/direct/emptydir") ==
				   TEST_STATUS_OK,
			   "prefix emptydir mkdir", "failed");
	int prefix_found = 1;
	test_check(test_platform_dir_has_prefix("work/direct/emptydir", ".fun-",
											&prefix_found) == TEST_STATUS_OK &&
				   prefix_found == 0,
			   "dir_has_prefix empty directory", "unexpected match");
	prefix_found = 1;
	test_check(test_platform_dir_has_prefix("work/direct/missingdir", ".fun-",
											&prefix_found) == TEST_STATUS_OK &&
				   prefix_found == 0,
			   "dir_has_prefix missing directory", "unexpected match");
	test_check(test_platform_make_dirs("work/direct/prefixdir/.fun-hit") ==
				   TEST_STATUS_OK,
			   "prefixdir mkdir", "failed");
	prefix_found = 0;
	test_check(test_platform_dir_has_prefix("work/direct/prefixdir", ".fun-",
											&prefix_found) == TEST_STATUS_OK &&
				   prefix_found == 1,
			   "dir_has_prefix matching entry", "missing match");

	/* FIFO entry kind on Linux. */
	TestExpectation fifo_expect = test_platform_expect(TEST_EXPECT_ENTRY_FIFO);
	if (fifo_expect.applicable) {
		test_check(test_platform_create_fifo("work/direct/fifo") ==
					   TEST_STATUS_OK,
				   "direct fifo create", "failed");
		kind = FUN_PACKAGE_ENTRY_MISSING;
		test_expect(test_arch_entry_kind("work/direct/fifo", &kind),
					FUN_PACKAGE_COPY_OK, "arch entry_kind fifo");
		test_check(kind == FUN_PACKAGE_ENTRY_OTHER,
				   "arch entry_kind fifo other", "wrong kind");
		kind = FUN_PACKAGE_ENTRY_MISSING;
		test_expect(test_arch_source_kind("work/direct/fifo", &kind),
					FUN_PACKAGE_COPY_OK, "arch source_kind fifo");
		test_check(kind == FUN_PACKAGE_ENTRY_OTHER,
				   "arch source_kind fifo other", "wrong kind");
	}

	/* Unpaired surrogate listing returns SOURCE_UNSUPPORTED_ENTRY. */
	TestExpectation surrogate_entry =
		test_platform_expect(TEST_EXPECT_ENTRY_SURROGATE_NAME);
	if (surrogate_entry.applicable) {
		test_check(test_platform_make_dirs("work/direct/surrogate") ==
					   TEST_STATUS_OK,
				   "direct surrogate mkdir", "failed");
		test_check(test_platform_create_surrogate_entry(
					   "work/direct/surrogate") == TEST_STATUS_OK,
				   "direct surrogate create", "failed");
		int count = 0;
		test_expect(test_arch_list_directory("work/direct/surrogate",
											 test_list_counter, &count),
					FUN_PACKAGE_COPY_ERR_SOURCE_UNSUPPORTED_ENTRY,
					"arch list_directory surrogate rejected");
	}

	/* Kind-aware remove_tree removes links without following targets. */
	test_check(test_platform_make_dirs("work/direct/rmtree/sub") ==
				   TEST_STATUS_OK,
			   "rmtree mkdir", "failed");
	test_check(test_platform_write_file("work/direct/rmtree/file.txt", "file",
										4) == TEST_STATUS_OK,
			   "rmtree file write", "failed");
	test_check(test_platform_write_file("work/direct/rmtree/sub/deep.txt",
										"deep", 4) == TEST_STATUS_OK,
			   "rmtree deep write", "failed");
	test_check(test_platform_write_file("work/direct/target/inside.txt",
										"inside", 6) == TEST_STATUS_OK,
			   "rmtree target marker", "failed");
	test_check(test_make_default_dir_link("work/direct/rmtree/dirlink",
										  abs_target,
										  "rmtree directory link") != 0,
			   "rmtree dir link created", "failed");
	TestCapability symlink_cap =
		test_platform_capability(TEST_CAP_SYMLINK_CREATE);
	int file_link_made = 0;
	if (symlink_cap.applicable) {
		char abs_file_target[2048];
		test_check(test_platform_get_absolute(
					   "work/direct/target/inside.txt", abs_file_target,
					   sizeof(abs_file_target)) == TEST_STATUS_OK,
				   "rmtree file target absolute", "failed");
		file_link_made = test_make_link("work/direct/rmtree/filelink",
										abs_file_target, 0,
										"rmtree file symlink");
	}
	test_expect(test_arch_remove_tree("work/direct/rmtree"),
				FUN_PACKAGE_COPY_OK, "arch remove_tree with links");
	test_expect_kind("work/direct/rmtree", TEST_PATH_MISSING,
					 "remove_tree removes tree root");
	test_expect_kind("work/direct/target", TEST_PATH_DIRECTORY,
					 "remove_tree leaves directory link target");
	test_expect_file_text("work/direct/target/inside.txt", "inside",
						  "remove_tree leaves target content");
	if (file_link_made)
		test_expect_kind("work/direct/target/inside.txt",
						 TEST_PATH_REGULAR_FILE,
						 "remove_tree leaves file link target");
	test_expect(test_arch_remove_tree("work/direct/rmtree"),
				FUN_PACKAGE_COPY_OK, "remove_tree missing path ok");
	test_group_end("Direct backend mapping tests");
}

/* ─── Installer and manifest helpers ─────────────────────────────── */

static const char g_manifest_text[] =
	"[dependencies]\nshared = \"file://../shared\"\n";

static int test_enter_case(const char *relative_path)
{
	test_base_cwd();
	test_check(test_platform_remove_tree(relative_path) == TEST_STATUS_OK,
			   "case remove", relative_path);
	test_check(test_platform_make_dirs(relative_path) == TEST_STATUS_OK,
			   "case mkdir", relative_path);
	test_check(test_platform_set_cwd(relative_path) == TEST_STATUS_OK,
			   "case cwd", relative_path);
	test_check(test_platform_write_file("fun.ini", g_manifest_text,
										test_strlen(g_manifest_text)) ==
				   TEST_STATUS_OK,
			   "case manifest write", relative_path);
	return 1;
}

static void test_expect_manifest_unchanged(const char *label)
{
	int equal = 0;
	TestStatus status = test_platform_file_equals_bytes(
		"fun.ini", g_manifest_text, test_strlen(g_manifest_text), &equal);
	test_check(status == TEST_STATUS_OK && equal, label, "manifest changed");
}

static void test_expect_no_manifest(const char *label)
{
	test_expect_kind("fun.ini", TEST_PATH_MISSING, label);
}

static void test_expect_no_fun_entries(const char *directory, const char *label)
{
	int found = 0;
	TestStatus status =
		test_platform_dir_has_prefix(directory, ".fun-", &found);
	test_check(status == TEST_STATUS_OK && !found, label,
			   "unexpected .fun- entry");
}

static void test_expect_install(const char *spec_text, const char *name,
								FunPackageCopyError expected, const char *label)
{
	FunDepSpec spec;
	FunDepSpecError parse_error = fun_dep_spec_parse(spec_text, &spec);
	test_check(parse_error == FUN_DEP_SPEC_OK, label, "spec parse failed");
	if (parse_error != FUN_DEP_SPEC_OK)
		return;
	test_expect(fun_package_install_file(&spec, name), expected, label);
}

static FunPackageCopyError
test_install_manual(const char *source, size_t source_length, const char *name,
					const char *vendor, size_t vendor_length,
					const FunPackageOps *ops)
{
	FunDepSpec spec;
	test_make_spec(&spec, source, source_length);
	if (ops == NULL)
		return fun_package_install_file_at(&spec, name, vendor, vendor_length,
										   NULL);
	return fun_package_install_file_at(&spec, name, vendor, vendor_length, ops);
}

static void test_build_path_length(char *out, size_t cap, const char *base,
								   size_t target_length, char fill)
{
	test_copy(out, base);
	size_t length = test_strlen(out);
	while (length < target_length) {
		size_t remaining = target_length - length;
		if (remaining == 1) {
			break;
		}
		out[length++] = '/';
		size_t component = remaining - 1;
		if (component > 254)
			component = 254;
		for (size_t i = 0; i < component; i++)
			out[length++] = fill;
	}
	out[length] = '\0';
	(void)cap;
}

/* ─── Group 8: installer validation, spec handling, vendor checks ── */

static void test_installer_validation(void)
{
	test_group_begin();
	test_enter_case("work/install/validation");
	test_check(test_platform_make_dirs("shared") == TEST_STATUS_OK,
			   "validation shared mkdir", "failed");
	test_check(test_platform_write_file("shared/a.txt", "shared", 6) ==
				   TEST_STATUS_OK,
			   "validation shared write", "failed");

	/* Basic relative install into absent vendor, manifest preserved. */
	test_expect_install("file://shared", "dep-basic", FUN_PACKAGE_COPY_OK,
						"relative file spec install");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY, "installer creates vendor");
	test_expect_file_text("vendor/dep-basic/a.txt", "shared",
						  "installed file content");
	test_expect_kind("vendor/dep-basic/VERSION", TEST_PATH_MISSING,
					 "file install synthesizes no VERSION");
	test_expect_no_fun_entries("vendor", "basic install no staging leftovers");
	test_expect_manifest_unchanged("install success preserves manifest");

	/* Source VERSION is copied, and whole-tree replacement removes stale
	 * VERSION when the new source has none. */
	test_check(test_platform_make_dirs("withver") == TEST_STATUS_OK,
			   "withver source mkdir", "failed");
	test_check(test_platform_write_file("withver/VERSION", "srcver\n", 7) ==
				   TEST_STATUS_OK,
			   "withver source VERSION write", "failed");
	test_check(test_platform_write_file("withver/a.txt", "withver", 7) ==
				   TEST_STATUS_OK,
			   "withver source file write", "failed");
	test_expect_install("file://withver", "dep-withver", FUN_PACKAGE_COPY_OK,
						"source VERSION install");
	test_expect_file_text("vendor/dep-withver/VERSION", "srcver\n",
						  "source VERSION bytes copied");
	test_expect_install("file://shared", "dep-withver", FUN_PACKAGE_COPY_OK,
						"replace source-VERSION install");
	test_expect_kind("vendor/dep-withver/VERSION", TEST_PATH_MISSING,
					 "file replacement removes stale VERSION");
	test_expect_file_text("vendor/dep-withver/a.txt", "shared",
						  "file replacement copied new source");

	/* Absolute file spec. */
	char abs_shared[2048];
	test_check(test_platform_get_absolute("shared", abs_shared,
										  sizeof(abs_shared)) == TEST_STATUS_OK,
			   "absolute shared build", "failed");
	char abs_spec[2300];
	test_copy(abs_spec, "file://");
	test_append(abs_spec, abs_shared);
	test_expect_install(abs_spec, "dep-abs", FUN_PACKAGE_COPY_OK,
						"absolute file spec install");
	test_expect_file_text("vendor/dep-abs/a.txt", "shared",
						  "absolute install content");
	test_expect_manifest_unchanged("absolute install preserves manifest");

	/* Windows drive-rooted specs. */
	TestCapability drive_cap = test_platform_capability(TEST_CAP_DRIVE_PATHS);
	if (drive_cap.applicable) {
		char back_spec[2300];
		test_copy(back_spec, "file://");
		test_append(back_spec, abs_shared);
		test_expect_install(back_spec, "dep-drive-back", FUN_PACKAGE_COPY_OK,
							"drive backslash file spec install");
		test_expect_file_text("vendor/dep-drive-back/a.txt", "shared",
							  "drive backslash install content");
		char fwd[2300];
		test_copy(fwd, abs_shared);
		for (size_t i = 0; fwd[i] != '\0'; i++) {
			if (fwd[i] == '\\')
				fwd[i] = '/';
		}
		char fwd_spec[2300];
		test_copy(fwd_spec, "file://");
		test_append(fwd_spec, fwd);
		test_expect_install(fwd_spec, "dep-drive-fwd", FUN_PACKAGE_COPY_OK,
							"drive forward file spec install");
		test_expect_file_text("vendor/dep-drive-fwd/a.txt", "shared",
							  "drive forward install content");
	}

	/* UNC loopback spec when accessible. */
	TestCapability unc_cap = test_platform_capability(TEST_CAP_UNC_LOOPBACK);
	if (unc_cap.applicable) {
		if (unc_cap.available) {
			char unc_shared[2048];
			if (test_platform_build_unc_loopback_path("shared", unc_shared,
													  sizeof(unc_shared)) ==
				TEST_STATUS_OK) {
				char unc_spec[2300];
				test_copy(unc_spec, "file://");
				test_append(unc_spec, unc_shared);
				test_expect_install(unc_spec, "dep-unc", FUN_PACKAGE_COPY_OK,
									"UNC file spec install");
				test_expect_file_text("vendor/dep-unc/a.txt", "shared",
									  "UNC install content");
			} else {
				test_fail("UNC spec path build",
						  "build_unc_loopback_path failed");
			}
		} else {
			test_platform_report_skip(unc_cap.skip_reason);
		}
	}

	/* Verbatim %20 and @ with ignored digest. */
	test_check(test_platform_make_dirs("shared%20lib") == TEST_STATUS_OK,
			   "pct shared mkdir", "failed");
	test_check(test_platform_write_file("shared%20lib/p.txt", "pct", 3) ==
				   TEST_STATUS_OK,
			   "pct shared write", "failed");
	test_expect_install("file://shared%20lib", "dep-pct", FUN_PACKAGE_COPY_OK,
						"percent-20 spec installed literally");
	test_expect_file_text("vendor/dep-pct/p.txt", "pct",
						  "percent-20 install content");
	test_check(test_platform_make_dirs("shared@v1") == TEST_STATUS_OK,
			   "at shared mkdir", "failed");
	test_check(test_platform_write_file("shared@v1/at.txt", "at", 2) ==
				   TEST_STATUS_OK,
			   "at shared write", "failed");
	const char *digest_spec =
		"file://shared@v1#sha256=0000000000000000000000000000000000000000000000000000000000000000";
	test_expect_install(digest_spec, "dep-at", FUN_PACKAGE_COPY_OK,
						"at v1 with ignored digest installs");
	test_expect_file_text("vendor/dep-at/at.txt", "at", "at install content");
	test_expect_manifest_unchanged("verbatim specs preserve manifest");
	test_base_cwd();

	/* Non-file transports rejected in a fresh project. */
	test_enter_case("work/install/nonfile");
	test_check(test_platform_make_dirs("shared") == TEST_STATUS_OK,
			   "nonfile shared mkdir", "failed");
	test_check(test_platform_write_file("shared/a.txt", "x", 1) ==
				   TEST_STATUS_OK,
			   "nonfile shared write", "failed");
	const char *nonfile_specs[] = { "https://example.com/shared",
									"github://owner/repo",
									"ssh://git@example.com/shared",
									"git://example.com/shared",
									"git+file:///tmp/shared" };
	for (size_t i = 0; i < sizeof(nonfile_specs) / sizeof(nonfile_specs[0]);
		 i++) {
		test_expect_install(nonfile_specs[i], "dep-nonfile",
							FUN_PACKAGE_COPY_ERR_UNSUPPORTED_TRANSPORT,
							"non-file transport rejected");
	}
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "non-file transport creates no vendor");
	test_expect_manifest_unchanged("non-file transport preserves manifest");
	test_base_cwd();

	/* Malformed spec fields. */
	test_enter_case("work/install/malformed");
	test_expect(test_install_manual(NULL, 7, "dep", "vendor", 6, NULL),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT,
				"null ops rejected before source lookup");
	test_expect(test_install_manual("file://shared", 13, "dep", NULL, 6, NULL),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT,
				"null vendor rejected before source lookup");
	test_expect(test_install_manual("file://shared", 13, "dep", "", 0, NULL),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT,
				"null ops with invalid vendor still NULL_ARGUMENT");
	FunPackageOps default_ops = *fun_package_default_ops();
	test_expect(test_install_manual("file://missing", 14, "dep", "vendor", 6,
									&default_ops),
				FUN_PACKAGE_COPY_ERR_SOURCE_NOT_FOUND,
				"missing source found by manual spec");
	FunDepSpec spec;
	test_make_spec(&spec, NULL, 7);
	test_expect(fun_package_install_file(&spec, "dep"),
				FUN_PACKAGE_COPY_ERR_INVALID_SPEC, "null spec source rejected");
	test_make_spec(&spec, "file", 4);
	test_expect(fun_package_install_file(&spec, "dep"),
				FUN_PACKAGE_COPY_ERR_INVALID_SPEC,
				"short spec source rejected");
	test_make_spec(&spec, "other://x", 9);
	test_expect(fun_package_install_file(&spec, "dep"),
				FUN_PACKAGE_COPY_ERR_INVALID_SPEC,
				"missing file prefix rejected");
	test_expect(fun_package_install_file_at(&spec, "dep", NULL, 0,
											&default_ops),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT,
				"null vendor before invalid spec check");
	test_expect(fun_package_install_file_at(&spec, "dep", "vendor", 6, NULL),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT,
				"null ops before invalid spec check");
	test_make_spec(&spec, "file://", 7);
	test_expect(fun_package_install_file(&spec, "dep"),
				FUN_PACKAGE_COPY_ERR_INVALID_SPEC,
				"empty raw path in spec rejected");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "malformed specs create no vendor");
	test_expect_manifest_unchanged("malformed specs preserve manifest");
	test_base_cwd();

	/* Invalid raw paths in specs. */
	test_enter_case("work/install/badpath");
	const char raw_nul[] = { 'f', 'i', 'l', 'e', ':', '/', '/', 'a', '\0', 'b' };
	test_make_spec(&spec, raw_nul, sizeof(raw_nul));
	test_expect(fun_package_install_file(&spec, "dep"),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"embedded NUL raw spec path rejected");
	const char raw_bad_utf8[] = { 'f', 'i', 'l',		'e',	   ':',
								  '/', '/', (char)0xC0, (char)0xAF };
	test_make_spec(&spec, raw_bad_utf8, sizeof(raw_bad_utf8));
	test_expect(fun_package_install_file(&spec, "dep"),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"invalid UTF-8 raw spec path rejected");
	TestExpectation prefixed_expect =
		test_platform_expect(TEST_EXPECT_PATH_PREFIXED_EXTENDED);
	const char *prefixed_specs[] = {
		"file://\\\\?\\C:\\missing", "file://\\\\?\\UNC\\localhost\\C$\\missing"
	};
	for (size_t i = 0; i < 2; i++) {
		test_expect_install(prefixed_specs[i], "dep", prefixed_expect.expected,
							"prefixed raw spec path rejected");
	}
	TestExpectation device_expect =
		test_platform_expect(TEST_EXPECT_PATH_DEVICE_NAMESPACE);
	const char *device_specs[] = { "file://\\\\.\\pipe\\x", "file:////./pipe/x",
								   "file://\\/./pipe/x" };
	for (size_t i = 0; i < 3; i++) {
		test_expect_install(device_specs[i], "dep", device_expect.expected,
							"device namespace raw spec rejected");
	}
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "invalid raw spec creates no vendor");
	test_expect_manifest_unchanged("invalid raw spec preserves manifest");
	test_base_cwd();

	/* Vendor path validation via vendor-root seam. */
	test_enter_case("work/install/vendorcases");
	test_check(test_platform_make_dirs("shared") == TEST_STATUS_OK,
			   "vendorcases shared mkdir", "failed");
	test_check(test_platform_write_file("shared/a.txt", "shared", 6) ==
				   TEST_STATUS_OK,
			   "vendorcases shared write", "failed");
	const char *valid_spec = "file://shared";
	FunDepSpec valid_spec_struct;
	test_make_spec(&valid_spec_struct, valid_spec, test_strlen(valid_spec));
	test_expect(fun_package_install_file_at(&valid_spec_struct, "dep", "vendor",
											6, NULL),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT,
				"install_at null ops rejected");
	test_expect(fun_package_install_file_at(&valid_spec_struct, "dep", NULL, 0,
											&default_ops),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT,
				"install_at null vendor rejected");
	test_expect(fun_package_install_file_at(&valid_spec_struct, "dep", "", 0,
											&default_ops),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"install_at zero-length vendor rejected");
	const char nul_vendor[] = { 'v', 'e', 'n', 'd', 'o', 'r', '\0', 'x' };
	test_expect(
		fun_package_install_file_at(&valid_spec_struct, "dep", nul_vendor,
									sizeof(nul_vendor), &default_ops),
		FUN_PACKAGE_COPY_ERR_INVALID_PATH, "install_at NUL vendor rejected");
	const char bad_vendor_utf8[] = { (char)0xC0, (char)0xAF };
	test_expect(
		fun_package_install_file_at(&valid_spec_struct, "dep", bad_vendor_utf8,
									sizeof(bad_vendor_utf8), &default_ops),
		FUN_PACKAGE_COPY_ERR_INVALID_PATH,
		"install_at invalid UTF-8 vendor rejected");
	char huge_vendor[4097];
	for (int i = 0; i < 4096; i++)
		huge_vendor[i] = 'v';
	huge_vendor[4096] = '\0';
	test_expect(fun_package_install_file_at(&valid_spec_struct, "dep",
											huge_vendor, 4096, &default_ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"install_at oversize vendor rejected");
	char long_component_vendor[257];
	for (int i = 0; i < 256; i++)
		long_component_vendor[i] = 'v';
	long_component_vendor[256] = '\0';
	test_expect(fun_package_install_file_at(&valid_spec_struct, "dep",
											long_component_vendor, 256,
											&default_ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"install_at vendor component too long rejected");
	TestCapability device_cap =
		test_platform_capability(TEST_CAP_DEVICE_NAMESPACE);
	if (device_cap.applicable) {
		const char *bad_vendors[] = { "\\\\?\\C:\\vendor",
									  "\\\\.\\pipe\\vendor" };
		for (size_t i = 0; i < 2; i++) {
			test_expect(fun_package_install_file_at(
							&valid_spec_struct, "dep", bad_vendors[i],
							test_strlen(bad_vendors[i]), &default_ops),
						FUN_PACKAGE_COPY_ERR_INVALID_PATH,
						"install_at prefixed/device vendor rejected");
		}
	}

	/* Vendor existing non-directory entries rejected unchanged. */
	test_check(test_platform_write_file("vendor", "not-a-dir", 9) ==
				   TEST_STATUS_OK,
			   "vendor file write", "failed");
	test_expect(fun_package_install_file(&valid_spec_struct, "dep"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
				"vendor regular file rejected");
	test_expect_file_text("vendor", "not-a-dir", "vendor file unchanged");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "vendor file cleanup", "failed");
	test_check(test_platform_make_dirs("vendortarget") == TEST_STATUS_OK,
			   "vendor target mkdir", "failed");
	test_check(test_platform_write_file("vendortarget/keep.txt", "keep", 4) ==
				   TEST_STATUS_OK,
			   "vendor target write", "failed");
	char abs_vendor_target[2048];
	test_check(test_platform_get_absolute("vendortarget", abs_vendor_target,
										  sizeof(abs_vendor_target)) ==
				   TEST_STATUS_OK,
			   "vendor target absolute", "failed");
	test_check(test_make_default_dir_link("vendor", abs_vendor_target,
										  "vendor directory link") != 0,
			   "vendor link created", "failed");
	test_expect(fun_package_install_file(&valid_spec_struct, "dep"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
				"vendor symlink/reparse rejected");
	test_expect_kind("vendor", TEST_PATH_SYMLINK_OR_REPARSE,
					 "vendor link preserved");
	test_expect_file_text("vendortarget/keep.txt", "keep",
						  "vendor link target untouched");
	test_expect_no_fun_entries("vendortarget",
							   "vendor link target gets no staging");
	test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
			   "vendor link cleanup", "failed");
	TestExpectation fifo_expect = test_platform_expect(TEST_EXPECT_ENTRY_FIFO);
	if (fifo_expect.applicable) {
		test_check(test_platform_create_fifo("vendor") == TEST_STATUS_OK,
				   "vendor fifo create", "failed");
		test_expect(fun_package_install_file(&valid_spec_struct, "dep"),
					FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
					"vendor FIFO rejected");
		test_expect_kind("vendor", TEST_PATH_OTHER, "vendor FIFO preserved");
		test_check(test_platform_remove_tree("vendor") == TEST_STATUS_OK,
				   "vendor fifo cleanup", "failed");
	}
	test_expect_manifest_unchanged("vendor validation preserves manifest");

	/* Destination existing non-directory entries rejected unchanged. */
	test_enter_case("work/install/destcases");
	test_check(test_platform_make_dirs("shared") == TEST_STATUS_OK,
			   "destcases shared mkdir", "failed");
	test_check(test_platform_write_file("shared/a.txt", "shared", 6) ==
				   TEST_STATUS_OK,
			   "destcases shared write", "failed");
	test_make_spec(&spec, "file://shared", 13);
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "destcases vendor mkdir", "failed");
	test_check(test_platform_write_file("vendor/dep", "oldfile", 7) ==
				   TEST_STATUS_OK,
			   "destination file write", "failed");
	test_expect(fun_package_install_file(&spec, "dep"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
				"destination regular file rejected");
	test_expect_file_text("vendor/dep", "oldfile",
						  "destination file unchanged");
	test_expect_no_fun_entries("vendor", "destination file leaves no staging");
	test_check(test_platform_remove_tree("vendor/dep") == TEST_STATUS_OK,
			   "destination file cleanup", "failed");
	test_check(test_platform_make_dirs("desttarget") == TEST_STATUS_OK,
			   "dest target mkdir", "failed");
	test_check(test_platform_write_file("desttarget/keep.txt", "keep", 4) ==
				   TEST_STATUS_OK,
			   "dest target write", "failed");
	char abs_dest_target[2048];
	test_check(test_platform_get_absolute("desttarget", abs_dest_target,
										  sizeof(abs_dest_target)) ==
				   TEST_STATUS_OK,
			   "dest target absolute", "failed");
	test_check(test_make_default_dir_link("vendor/dep", abs_dest_target,
										  "destination directory link") != 0,
			   "destination link created", "failed");
	test_expect(fun_package_install_file(&spec, "dep"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
				"destination symlink/reparse rejected");
	test_expect_kind("vendor/dep", TEST_PATH_SYMLINK_OR_REPARSE,
					 "destination link preserved");
	test_expect_file_text("desttarget/keep.txt", "keep",
						  "destination link target untouched");
	test_expect_no_fun_entries("vendor", "destination link leaves no staging");
	test_check(test_platform_remove_tree("vendor/dep") == TEST_STATUS_OK,
			   "destination link cleanup", "failed");
	if (fifo_expect.applicable) {
		test_check(test_platform_create_fifo("vendor/dep") == TEST_STATUS_OK,
				   "destination fifo create", "failed");
		test_expect(fun_package_install_file(&spec, "dep"),
					FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
					"destination FIFO rejected");
		test_expect_kind("vendor/dep", TEST_PATH_OTHER,
						 "destination FIFO preserved");
		test_expect_no_fun_entries("vendor",
								   "destination FIFO leaves no staging");
	}
	test_expect_manifest_unchanged("destination validation preserves manifest");
	test_base_cwd();

	/* Invalid/overlong composed paths fail before any filesystem change. */
	test_enter_case("work/install/longpaths");
	test_check(test_platform_make_dirs("shared") == TEST_STATUS_OK,
			   "longpaths shared mkdir", "failed");
	test_check(test_platform_write_file("shared/a.txt", "shared", 6) ==
				   TEST_STATUS_OK,
			   "longpaths shared write", "failed");
	test_make_spec(&spec, "file://shared", 13);
	char name255[256];
	for (int i = 0; i < 255; i++)
		name255[i] = 'a';
	name255[255] = '\0';
	char vendor_dest_long[4096];
	test_build_path_length(vendor_dest_long, sizeof(vendor_dest_long), "lv",
						   3840, 'v');
	test_expect(fun_package_install_file_at(&spec, name255, vendor_dest_long,
											test_strlen(vendor_dest_long),
											&default_ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"overlong composed destination rejected");
	test_expect_kind("lv", TEST_PATH_MISSING,
					 "overlong destination creates nothing");
	char vendor_stage_long[4096];
	test_build_path_length(vendor_stage_long, sizeof(vendor_stage_long), "ls",
						   4065, 'w');
	test_expect(fun_package_install_file_at(&spec, "x", vendor_stage_long,
											test_strlen(vendor_stage_long),
											&default_ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"overlong composed staging rejected");
	test_expect_kind("ls", TEST_PATH_MISSING,
					 "overlong staging creates nothing");
	char vendor_backup_long[4096];
	test_build_path_length(vendor_backup_long, sizeof(vendor_backup_long), "lb",
						   4064, 'u');
	test_expect(fun_package_install_file_at(&spec, "x", vendor_backup_long,
											test_strlen(vendor_backup_long),
											&default_ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"overlong composed backup rejected");
	test_expect_kind("lb", TEST_PATH_MISSING,
					 "overlong backup creates nothing");
	/* Pre-existing vendor directory stays untouched on composed failure. */
	test_check(test_platform_make_dirs(vendor_backup_long) == TEST_STATUS_OK,
			   "pre-existing deep vendor mkdir", "failed");
	test_check(test_platform_write_file("lbmarker", "keep", 4) ==
				   TEST_STATUS_OK,
			   "pre-existing marker write", "failed");
	test_expect(fun_package_install_file_at(&spec, "x", vendor_backup_long,
											test_strlen(vendor_backup_long),
											&default_ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"pre-existing long vendor validation failure");
	test_expect_kind(vendor_backup_long, TEST_PATH_DIRECTORY,
					 "pre-existing long vendor preserved");
	test_expect_no_fun_entries(vendor_backup_long,
							   "pre-existing long vendor gets no staging");
	test_expect_file_text("lbmarker", "keep", "pre-existing marker intact");
	/* Pre-create destination/staging/backup entries under long vendor. */
	char long_dest_entry[4096];
	test_join_path(long_dest_entry, vendor_backup_long, "x");
	char long_stage_entry[4096];
	test_candidate_path(long_stage_entry, sizeof(long_stage_entry),
						vendor_backup_long, "x", ".fun-stage-", 0);
	char long_backup_entry[4096];
	test_candidate_path(long_backup_entry, sizeof(long_backup_entry),
						vendor_backup_long, "x", ".fun-backup-", 0);
	test_check(test_platform_make_dirs(long_dest_entry) == TEST_STATUS_OK,
			   "long destination entry mkdir", "failed");
	char long_dest_marker[4096];
	test_join_path(long_dest_marker, long_dest_entry, "d");
	test_check(test_platform_write_file(long_dest_marker, "destkeep", 8) ==
				   TEST_STATUS_OK,
			   "long destination marker write", "failed");
	test_check(test_platform_make_dirs(long_stage_entry) == TEST_STATUS_OK,
			   "long staging entry mkdir", "failed");
	test_check(test_platform_make_dirs(long_backup_entry) == TEST_STATUS_OK,
			   "long backup entry mkdir", "failed");
	test_expect(fun_package_install_file_at(&spec, "x", vendor_backup_long,
											test_strlen(vendor_backup_long),
											&default_ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"pre-existing long entries validation failure");
	test_expect_kind(vendor_backup_long, TEST_PATH_DIRECTORY,
					 "long vendor preserved with entries");
	test_expect_kind(long_dest_entry, TEST_PATH_DIRECTORY,
					 "pre-existing long destination entry preserved");
	test_expect_kind(long_stage_entry, TEST_PATH_DIRECTORY,
					 "pre-existing long staging entry preserved");
	test_expect_kind(long_backup_entry, TEST_PATH_DIRECTORY,
					 "pre-existing long backup entry preserved");
	test_expect_file_text(long_dest_marker, "destkeep",
						  "pre-existing long destination marker intact");
	test_expect_file_text("lbmarker", "keep",
						  "pre-existing marker intact with entries");
	test_check(
		test_platform_remove_tree(long_stage_entry) == TEST_STATUS_OK &&
			test_platform_remove_tree(long_backup_entry) == TEST_STATUS_OK &&
			test_platform_remove_tree(long_dest_entry) == TEST_STATUS_OK &&
			test_platform_remove_tree(vendor_backup_long) == TEST_STATUS_OK,
		"long entry cleanup", "cleanup failed");
	test_expect_manifest_unchanged("overlong paths preserve manifest");
	test_base_cwd();
	test_group_end("Installer validation and vendor checks");
}

/* ─── Group 9: candidate naming, stale entries, exhaustion ───────── */

static void test_installer_candidates(void)
{
	test_group_begin();
	test_enter_case("work/install/candidates");
	test_check(test_platform_make_dirs("src1") == TEST_STATUS_OK,
			   "cand src1 mkdir", "failed");
	test_check(test_platform_make_dirs("src2") == TEST_STATUS_OK,
			   "cand src2 mkdir", "failed");
	test_check(test_platform_write_file("src1/f.txt", "old", 3) ==
				   TEST_STATUS_OK,
			   "cand src1 f write", "failed");
	test_check(test_platform_write_file("src1/oldonly.txt", "gone", 4) ==
				   TEST_STATUS_OK,
			   "cand src1 oldonly write", "failed");
	test_check(test_platform_write_file("src2/f.txt", "new", 3) ==
				   TEST_STATUS_OK,
			   "cand src2 f write", "failed");
	test_expect_install("file://src1", "canddep", FUN_PACKAGE_COPY_OK,
						"candidate basic install");
	test_expect_file_text("vendor/canddep/f.txt", "old",
						  "candidate first content");
	test_expect_no_fun_entries("vendor", "basic install no leftovers");
	test_expect_install("file://src2", "canddep", FUN_PACKAGE_COPY_OK,
						"candidate replacement install");
	test_expect_file_text("vendor/canddep/f.txt", "new",
						  "candidate replacement content");
	test_expect_kind("vendor/canddep/oldonly.txt", TEST_PATH_MISSING,
					 "replacement removes old-only file");
	test_expect_no_fun_entries("vendor",
							   "replacement no staging/backup leftovers");
	test_expect_manifest_unchanged("candidate basic manifest untouched");

	/* Max-length 255-byte name with stale <h>-0 stage/backup collisions. */
	char max_name[256];
	for (int i = 0; i < 255; i++)
		max_name[i] = 'z';
	max_name[255] = '\0';
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "candidate vendor mkdir", "failed");
	char stale_stage[4096];
	char stale_backup[4096];
	test_candidate_path(stale_stage, sizeof(stale_stage), "vendor", max_name,
						".fun-stage-", 0);
	test_candidate_path(stale_backup, sizeof(stale_backup), "vendor", max_name,
						".fun-backup-", 0);
	test_check(test_platform_make_dirs(stale_stage) == TEST_STATUS_OK,
			   "stale stage mkdir", "failed");
	test_check(test_platform_make_dirs(stale_backup) == TEST_STATUS_OK,
			   "stale backup mkdir", "failed");
	test_check(test_platform_write_file("stale-stage-marker", "s", 1) ==
				   TEST_STATUS_OK,
			   "stale marker write", "failed");
	char stale_stage_marker[4200];
	test_join_path(stale_stage_marker, stale_stage, "marker.txt");
	test_check(test_platform_write_file(stale_stage_marker, "stagekeep", 9) ==
				   TEST_STATUS_OK,
			   "stale stage marker write", "failed");
	char stale_backup_marker[4200];
	test_join_path(stale_backup_marker, stale_backup, "marker.txt");
	test_check(test_platform_write_file(stale_backup_marker, "backupkeep",
										10) == TEST_STATUS_OK,
			   "stale backup marker write", "failed");
	test_expect_install("file://src1", max_name, FUN_PACKAGE_COPY_OK,
						"255-byte name install with stale candidates");
	char max_dest[4096];
	test_join_path(max_dest, "vendor", max_name);
	test_expect_kind(max_dest, TEST_PATH_DIRECTORY,
					 "max-name destination exists");
	char max_dest_file[4200];
	test_join_path(max_dest_file, max_dest, "f.txt");
	test_expect_file_text(max_dest_file, "old", "max-name destination content");
	test_expect_file_text(stale_stage_marker, "stagekeep",
						  "stale stage untouched after install");
	test_expect_file_text(stale_backup_marker, "backupkeep",
						  "stale backup untouched after install");
	test_expect_install("file://src2", max_name, FUN_PACKAGE_COPY_OK,
						"255-byte name replacement with stale candidates");
	test_expect_file_text(stale_stage_marker, "stagekeep",
						  "stale stage untouched after replace");
	test_expect_file_text(stale_backup_marker, "backupkeep",
						  "stale backup untouched after replace");
	for (unsigned int n = 1; n < FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS; n++) {
		char stage_n[4096];
		char backup_n[4096];
		test_candidate_path(stage_n, sizeof(stage_n), "vendor", max_name,
							".fun-stage-", n);
		test_candidate_path(backup_n, sizeof(backup_n), "vendor", max_name,
							".fun-backup-", n);
		test_expect_kind(stage_n, TEST_PATH_MISSING,
						 "no extra stage candidate leftovers");
		test_expect_kind(backup_n, TEST_PATH_MISSING,
						 "no extra backup candidate leftovers");
	}
	test_expect_manifest_unchanged("max-name installs preserve manifest");
	test_base_cwd();

	/* All 64 staging candidates pre-created -> IO, no changes. */
	test_enter_case("work/install/stage-exhaust");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK,
			   "stage exhaust src mkdir", "failed");
	test_check(test_platform_write_file("src/f.txt", "data", 4) ==
				   TEST_STATUS_OK,
			   "stage exhaust src write", "failed");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "stage exhaust vendor mkdir", "failed");
	const char *exhaust_name = "exdep";
	for (unsigned int n = 0; n < FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS; n++) {
		char candidate[512];
		test_candidate_path(candidate, sizeof(candidate), "vendor",
							exhaust_name, ".fun-stage-", n);
		test_check(test_platform_make_dirs(candidate) == TEST_STATUS_OK,
				   "stage exhaust candidate mkdir", "failed");
	}
	char candidate63[512];
	test_candidate_path(candidate63, sizeof(candidate63), "vendor",
						exhaust_name, ".fun-stage-", 63);
	char candidate63_marker[600];
	test_join_path(candidate63_marker, candidate63, "keep.txt");
	test_check(test_platform_write_file(candidate63_marker, "keep", 4) ==
				   TEST_STATUS_OK,
			   "stage exhaust marker write", "failed");
	test_expect_install("file://src", exhaust_name, FUN_PACKAGE_COPY_ERR_IO,
						"staging candidate exhaustion fails IO");
	test_expect_kind("vendor/exdep", TEST_PATH_MISSING,
					 "staging exhaustion leaves destination absent");
	test_expect_file_text(candidate63_marker, "keep",
						  "staging candidates unchanged");
	test_expect_manifest_unchanged("staging exhaustion preserves manifest");
	test_base_cwd();

	/* All 64 backup candidates pre-created with existing destination. */
	test_enter_case("work/install/backup-exhaust");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK,
			   "backup exhaust src mkdir", "failed");
	test_check(test_platform_write_file("src/f.txt", "new", 3) ==
				   TEST_STATUS_OK,
			   "backup exhaust src write", "failed");
	test_check(test_platform_make_dirs("vendor/exdep") == TEST_STATUS_OK,
			   "backup exhaust dest mkdir", "failed");
	test_check(test_platform_write_file("vendor/exdep/old.txt", "old", 3) ==
				   TEST_STATUS_OK,
			   "backup exhaust dest write", "failed");
	for (unsigned int n = 0; n < FUN_PACKAGE_CANDIDATE_MAX_ATTEMPTS; n++) {
		char candidate[512];
		test_candidate_path(candidate, sizeof(candidate), "vendor",
							exhaust_name, ".fun-backup-", n);
		test_check(test_platform_make_dirs(candidate) == TEST_STATUS_OK,
				   "backup exhaust candidate mkdir", "failed");
	}
	char backup63[512];
	test_candidate_path(backup63, sizeof(backup63), "vendor", exhaust_name,
						".fun-backup-", 63);
	char backup63_marker[600];
	test_join_path(backup63_marker, backup63, "keep.txt");
	test_check(test_platform_write_file(backup63_marker, "keep", 4) ==
				   TEST_STATUS_OK,
			   "backup exhaust marker write", "failed");
	test_expect_install("file://src", exhaust_name, FUN_PACKAGE_COPY_ERR_IO,
						"backup candidate exhaustion fails IO");
	test_expect_file_text("vendor/exdep/old.txt", "old",
						  "backup exhaustion keeps destination");
	test_expect_kind("vendor/exdep/f.txt", TEST_PATH_MISSING,
					 "backup exhaustion keeps old destination only");
	test_expect_file_text(backup63_marker, "keep",
						  "backup candidates unchanged");
	int staging_found = 0;
	test_check(test_platform_dir_has_prefix("vendor", ".fun-stage-",
											&staging_found) == TEST_STATUS_OK &&
				   !staging_found,
			   "backup exhaustion removes staging", "staging leftover found");
	test_expect_manifest_unchanged("backup exhaustion preserves manifest");
	test_base_cwd();
	test_group_end("Candidate naming, stale entries, exhaustion");
}

/* ─── Swap helpers and groups ────────────────────────────────────── */

static void test_enter_swap_case(const char *name)
{
	char path[256];
	test_copy(path, "work/swap/");
	test_append(path, name);
	test_enter_case(path);
}

static FunPackageCopyError test_swap_paths(const FunPackageOps *ops,
										   const char *vendor, const char *name,
										   const char *staging)
{
	return fun_package_swap_staged(ops, vendor, test_strlen(vendor), name,
								   staging, test_strlen(staging));
}

static FunPackageCopyError test_install_at_text(const char *spec_text,
												const char *name,
												const char *vendor,
												const FunPackageOps *ops)
{
	FunDepSpec spec;
	FunDepSpecError parse_error = fun_dep_spec_parse(spec_text, &spec);
	if (parse_error != FUN_DEP_SPEC_OK)
		return FUN_PACKAGE_COPY_ERR_INVALID_SPEC;
	return fun_package_install_file_at(&spec, name, vendor, test_strlen(vendor),
									   ops);
}

static void test_swap_validation(void)
{
	test_group_begin();
	const FunPackageOps *default_ops = fun_package_default_ops();
	test_enter_swap_case("validation");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "swap validation vendor mkdir", "failed");
	test_expect(test_swap_paths(NULL, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT, "swap null ops rejected");
	test_expect(
		fun_package_swap_staged(default_ops, NULL, 6, "dep", "stage", 5),
		FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT, "swap null vendor rejected");
	test_expect(fun_package_swap_staged(default_ops, "vendor", 6, NULL, "stage",
										5),
				FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT, "swap null name rejected");
	test_expect(
		fun_package_swap_staged(default_ops, "vendor", 6, "dep", NULL, 5),
		FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT, "swap null staging rejected");
	test_expect(test_swap_paths(default_ops, "", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"swap zero-length vendor rejected");
	test_expect(test_swap_paths(default_ops, "vendor", "dep", ""),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"swap zero-length staging rejected");
	const char nul_slice[] = { 'v', '\0', 'x' };
	test_expect(fun_package_swap_staged(default_ops, nul_slice, 3, "dep",
										"stage", 5),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH, "swap NUL vendor rejected");
	test_expect(fun_package_swap_staged(default_ops, "vendor", 6, "dep",
										nul_slice, 3),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH, "swap NUL staging rejected");
	const char bad_utf8[] = { (char)0xC0, (char)0xAF };
	test_expect(fun_package_swap_staged(default_ops, bad_utf8, 2, "dep",
										"stage", 5),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"swap invalid UTF-8 vendor rejected");
	test_expect(fun_package_swap_staged(default_ops, "vendor", 6, "dep",
										bad_utf8, 2),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"swap invalid UTF-8 staging rejected");
	char huge[4097];
	for (int i = 0; i < 4096; i++)
		huge[i] = 'v';
	huge[4096] = '\0';
	test_expect(
		fun_package_swap_staged(default_ops, huge, 4096, "dep", "stage", 5),
		FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG, "swap oversize vendor rejected");
	test_expect(
		fun_package_swap_staged(default_ops, "vendor", 6, "dep", huge, 4096),
		FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG, "swap oversize staging rejected");
	const char *bad_names[] = { ".", "..", "a/b", "CON", "bad." };
	for (size_t i = 0; i < 5; i++) {
		test_expect(
			test_swap_paths(default_ops, "vendor", bad_names[i], "stage"),
			FUN_PACKAGE_COPY_ERR_INVALID_NAME, "swap invalid name rejected");
	}
	char vendor_long[4096];
	test_build_path_length(vendor_long, sizeof(vendor_long), "sv", 4064, 'q');
	test_expect(test_swap_paths(default_ops, vendor_long, "x", "stage"),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"swap overlong composed backup rejected");
	test_expect_kind("sv", TEST_PATH_MISSING,
					 "swap validation creates no vendor path");
	TestCapability device_cap =
		test_platform_capability(TEST_CAP_DEVICE_NAMESPACE);
	if (device_cap.applicable) {
		test_expect(
			test_swap_paths(default_ops, "\\\\?\\C:\\vendor", "dep", "stage"),
			FUN_PACKAGE_COPY_ERR_INVALID_PATH, "swap prefixed vendor rejected");
		test_expect(test_swap_paths(default_ops, "vendor", "dep",
									"\\\\?\\C:\\stage"),
					FUN_PACKAGE_COPY_ERR_INVALID_PATH,
					"swap prefixed staging rejected");
	}
	test_expect_manifest_unchanged("swap validation preserves manifest");

	/* Invalid destination kind cases. */
	test_check(test_platform_make_dirs("stage") == TEST_STATUS_OK,
			   "swap validation stage mkdir", "failed");
	test_check(test_platform_write_file("stage/new.txt", "new", 3) ==
				   TEST_STATUS_OK,
			   "swap validation stage write", "failed");
	test_check(test_platform_write_file("vendor/dep", "oldfile", 7) ==
				   TEST_STATUS_OK,
			   "swap invalid dest file write", "failed");
	test_expect(test_swap_paths(default_ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
				"swap destination file invalid");
	test_expect_file_text("vendor/dep", "oldfile",
						  "swap invalid dest file untouched");
	test_expect_kind("stage", TEST_PATH_DIRECTORY,
					 "swap invalid dest leaves staging");
	test_check(test_platform_remove_tree("vendor/dep") == TEST_STATUS_OK,
			   "swap invalid dest file cleanup", "failed");
	test_check(test_platform_make_dirs("swaptarget") == TEST_STATUS_OK,
			   "swap target mkdir", "failed");
	test_check(test_platform_write_file("swaptarget/keep.txt", "keep", 4) ==
				   TEST_STATUS_OK,
			   "swap target write", "failed");
	char abs_swaptarget[2048];
	test_check(test_platform_get_absolute("swaptarget", abs_swaptarget,
										  sizeof(abs_swaptarget)) ==
				   TEST_STATUS_OK,
			   "swap target absolute", "failed");
	test_check(test_make_default_dir_link("vendor/dep", abs_swaptarget,
										  "swap destination link") != 0,
			   "swap destination link created", "failed");
	test_expect(test_swap_paths(default_ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
				"swap destination link invalid");
	test_expect_kind("vendor/dep", TEST_PATH_SYMLINK_OR_REPARSE,
					 "swap destination link preserved");
	test_expect_file_text("swaptarget/keep.txt", "keep",
						  "swap destination link target untouched");
	test_check(test_platform_remove_tree("vendor/dep") == TEST_STATUS_OK,
			   "swap destination link cleanup", "failed");
	TestExpectation fifo_expect = test_platform_expect(TEST_EXPECT_ENTRY_FIFO);
	if (fifo_expect.applicable) {
		test_check(test_platform_create_fifo("vendor/dep") == TEST_STATUS_OK,
				   "swap destination fifo create", "failed");
		test_expect(test_swap_paths(default_ops, "vendor", "dep", "stage"),
					FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
					"swap destination FIFO invalid");
		test_expect_kind("vendor/dep", TEST_PATH_OTHER,
						 "swap destination FIFO preserved");
	}
	test_expect_manifest_unchanged("swap invalid destination manifest");
	test_base_cwd();

	/* Absent destination with missing staging path. */
	test_enter_swap_case("absent-missing-stage");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "swap missing stage vendor mkdir", "failed");
	test_expect(test_swap_paths(default_ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_IO,
				"swap absent destination missing staging IO");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "swap missing staging leaves destination absent");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "swap missing staging keeps vendor");
	test_expect_no_fun_entries("vendor",
							   "swap missing staging leaves no leftovers");
	test_expect_manifest_unchanged("swap missing staging manifest");
	test_base_cwd();

	/* Swap never creates or removes a missing vendor directory. */
	test_enter_swap_case("no-vendor");
	test_check(test_platform_make_dirs("stage") == TEST_STATUS_OK,
			   "swap no vendor stage mkdir", "failed");
	test_check(test_platform_write_file("stage/new.txt", "new", 3) ==
				   TEST_STATUS_OK,
			   "swap no vendor stage write", "failed");
	test_expect(test_swap_paths(default_ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_IO, "swap missing vendor fails IO");
	test_expect_kind("vendor", TEST_PATH_MISSING, "swap never creates vendor");
	test_expect_kind("stage", TEST_PATH_MISSING,
					 "swap cleans staging on missing vendor");
	test_expect_manifest_unchanged("swap missing vendor manifest");
	test_base_cwd();
	test_group_end("Swap validation");
}

static void test_swap_success_and_links(void)
{
	test_group_begin();
	const FunPackageOps *default_ops = fun_package_default_ops();

	test_enter_swap_case("success-absent");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "swap success vendor mkdir", "failed");
	test_check(test_platform_make_dirs("stage") == TEST_STATUS_OK,
			   "swap success stage mkdir", "failed");
	test_check(test_platform_write_file("stage/new.txt", "new", 3) ==
				   TEST_STATUS_OK,
			   "swap success stage write", "failed");
	test_expect(test_swap_paths(default_ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_OK, "swap into absent destination");
	test_expect_file_text("vendor/dep/new.txt", "new",
						  "swap absent destination content");
	test_expect_kind("stage", TEST_PATH_MISSING,
					 "swap absent destination removes staging");
	test_expect_no_fun_entries("vendor",
							   "swap absent destination no leftovers");
	test_expect_manifest_unchanged("swap success absent manifest");
	test_base_cwd();

	test_enter_swap_case("replace-success");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK,
			   "swap replace dest mkdir", "failed");
	test_check(test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
				   TEST_STATUS_OK,
			   "swap replace old write", "failed");
	test_check(test_platform_make_dirs("stage") == TEST_STATUS_OK,
			   "swap replace stage mkdir", "failed");
	test_check(test_platform_write_file("stage/new.txt", "new", 3) ==
				   TEST_STATUS_OK,
			   "swap replace new write", "failed");
	test_expect(test_swap_paths(default_ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_OK, "swap replaces existing directory");
	test_expect_file_text("vendor/dep/new.txt", "new",
						  "swap replacement new content");
	test_expect_kind("vendor/dep/old.txt", TEST_PATH_MISSING,
					 "swap replacement removes old files");
	test_expect_kind("stage", TEST_PATH_MISSING,
					 "swap replacement removes staging");
	test_expect_no_fun_entries("vendor", "swap replacement leaves no backup");
	test_expect_manifest_unchanged("swap replacement manifest");
	test_base_cwd();

	/* Backup containing a file symlink is fully removed on success. */
	test_enter_swap_case("backup-file-symlink");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK,
			   "backup file link dest mkdir", "failed");
	test_check(test_platform_write_file("target.txt", "targetfile", 10) ==
				   TEST_STATUS_OK,
			   "backup file link target write", "failed");
	char abs_target_file[2048];
	test_check(test_platform_get_absolute("target.txt", abs_target_file,
										  sizeof(abs_target_file)) ==
				   TEST_STATUS_OK,
			   "backup file link target absolute", "failed");
	int file_link_ok = test_make_link("vendor/dep/flink", abs_target_file, 0,
									  "backup file symlink");
	if (file_link_ok) {
		test_check(test_platform_make_dirs("stage") == TEST_STATUS_OK,
				   "backup file link stage mkdir", "failed");
		test_check(test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
				   "backup file link stage write", "failed");
		test_expect(test_swap_paths(default_ops, "vendor", "dep", "stage"),
					FUN_PACKAGE_COPY_OK,
					"swap removes backup containing file symlink");
		int backup_found = 0;
		test_check(
			test_platform_dir_has_prefix("vendor", ".fun-backup-",
										 &backup_found) == TEST_STATUS_OK &&
				!backup_found,
			"file symlink backup fully removed", "backup leftover found");
		test_expect_file_text("target.txt", "targetfile",
							  "file symlink target untouched");
		test_expect_file_text("vendor/dep/new.txt", "new",
							  "file symlink replacement content");
		test_expect_manifest_unchanged("file symlink backup manifest");
	}
	test_base_cwd();

	/* Backup containing a directory link/junction is removed without
	 * following the link target. */
	test_enter_swap_case("backup-dir-link");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK,
			   "backup dir link dest mkdir", "failed");
	test_check(test_platform_make_dirs("targetdir") == TEST_STATUS_OK,
			   "backup dir link target mkdir", "failed");
	test_check(test_platform_write_file("targetdir/keep.txt", "keep", 4) ==
				   TEST_STATUS_OK,
			   "backup dir link target write", "failed");
	char abs_target_dir[2048];
	test_check(test_platform_get_absolute("targetdir", abs_target_dir,
										  sizeof(abs_target_dir)) ==
				   TEST_STATUS_OK,
			   "backup dir link target absolute", "failed");
	test_check(test_make_default_dir_link("vendor/dep/dirlink", abs_target_dir,
										  "backup directory link") != 0,
			   "backup dir link created", "failed");
	test_check(test_platform_make_dirs("stage") == TEST_STATUS_OK,
			   "backup dir link stage mkdir", "failed");
	test_check(test_platform_write_file("stage/new.txt", "new", 3) ==
				   TEST_STATUS_OK,
			   "backup dir link stage write", "failed");
	test_expect(test_swap_paths(default_ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_OK,
				"swap removes backup containing directory link");
	int backup_found = 0;
	test_check(test_platform_dir_has_prefix("vendor", ".fun-backup-",
											&backup_found) == TEST_STATUS_OK &&
				   !backup_found,
			   "directory link backup fully removed", "backup leftover found");
	test_expect_file_text("targetdir/keep.txt", "keep",
						  "directory link target untouched");
	test_expect_kind("vendor/dep/new.txt", TEST_PATH_REGULAR_FILE,
					 "directory link replacement content");
	test_expect_manifest_unchanged("directory link backup manifest");
	test_base_cwd();
	test_group_end("Swap success and link backup removal");
}

static void test_swap_injected_failures(void)
{
	test_group_begin();
	const FunPackageOps *default_ops = fun_package_default_ops();

	/* Controlled swap failure rolls back old destination. */
	test_enter_swap_case("rollback");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "rollback setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_OK;
	g_rename_results[1] = FUN_PACKAGE_COPY_ERR_IO;
	g_rename_results[2] = FUN_PACKAGE_COPY_OK;
	FunPackageOps ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_IO, "swap failure rolls back");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "rollback restores old destination");
	test_expect_kind("vendor/dep/new.txt", TEST_PATH_MISSING,
					 "rollback removes new content");
	test_expect_kind("stage", TEST_PATH_MISSING, "rollback removes staging");
	test_expect_no_fun_entries("vendor", "rollback leaves no backup");
	test_expect_manifest_unchanged("rollback manifest");
	test_base_cwd();

	/* Rollback rename failure returns ROLLBACK_FAILED and leaves backup. */
	test_enter_swap_case("rollback-fail");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "rollback-fail setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_OK;
	g_rename_results[1] = FUN_PACKAGE_COPY_ERR_IO;
	g_rename_results[2] = FUN_PACKAGE_COPY_ERR_IO;
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED,
				"rollback rename failure returns ROLLBACK_FAILED");
	char backup0[512];
	test_candidate_path(backup0, sizeof(backup0), "vendor", "dep",
						".fun-backup-", 0);
	char backup0_file[600];
	test_join_path(backup0_file, backup0, "old.txt");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "failed rollback leaves destination absent");
	test_expect_file_text(backup0_file, "old",
						  "failed rollback keeps old tree at backup");
	test_expect_kind("stage", TEST_PATH_MISSING,
					 "failed rollback cleans staging");
	int stage_found = 0;
	test_check(test_platform_dir_has_prefix("vendor", ".fun-stage-",
											&stage_found) == TEST_STATUS_OK &&
				   !stage_found,
			   "failed rollback no staging leftover", "staging leftover found");
	test_expect_manifest_unchanged("rollback failure manifest");
	test_base_cwd();

	/* Rollback failure with staging cleanup failure still returns rollback. */
	test_enter_swap_case("rollback-fail-cleanup-fail");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "rollback-fail-cleanup setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_OK;
	g_rename_results[1] = FUN_PACKAGE_COPY_ERR_IO;
	g_rename_results[2] = FUN_PACKAGE_COPY_ERR_IO;
	g_remove_tree_fail_contains = "stage";
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED,
				"rollback failure preserved despite cleanup failure");
	test_expect_file_text(backup0_file, "old",
						  "rollback cleanup failure keeps backup");
	test_check(g_remove_tree_call_count > 0,
			   "rollback staging cleanup attempted", "remove_tree not called");
	test_expect_kind("stage", TEST_PATH_DIRECTORY,
					 "failed staging cleanup leaves staging");
	test_expect_manifest_unchanged("rollback cleanup failure manifest");
	test_base_cwd();

	/* Absent destination rename collision returns DESTINATION_EXISTS. */
	test_enter_swap_case("absent-rename-collision");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "absent collision setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
				"absent rename collision returns DESTINATION_EXISTS");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "absent collision keeps destination absent");
	test_expect_kind("stage", TEST_PATH_MISSING,
					 "absent collision removes staging");
	test_expect_no_fun_entries("vendor", "absent collision no leftovers");
	test_expect_manifest_unchanged("absent collision manifest");
	test_base_cwd();

	/* Staging removal failure overrides absent collision error with IO. */
	test_enter_swap_case("absent-collision-remove-fail");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "absent collision remove fail setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	g_remove_tree_fail_contains = "stage";
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_IO,
				"staging removal failure overrides collision with IO");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "collision remove fail destination absent");
	test_expect_kind("stage", TEST_PATH_DIRECTORY,
					 "collision remove fail staging remains");
	test_expect_manifest_unchanged("collision remove fail manifest");
	test_base_cwd();

	/* Absent rename failure with staging removal failure returns IO. */
	test_enter_swap_case("absent-io-remove-fail");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "absent io remove fail setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_ERR_IO;
	g_remove_tree_fail_contains = "stage";
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_IO,
				"absent IO with staging removal failure returns IO");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "absent IO failure leaves destination absent");
	test_expect_kind("stage", TEST_PATH_DIRECTORY,
					 "absent IO remove fail staging remains");
	test_expect_manifest_unchanged("absent IO remove fail manifest");
	test_base_cwd();

	/* Backup selection entry_kind failure propagates and cleans staging. */
	test_enter_swap_case("backup-selection-fail");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "backup selection fail setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = ".fun-backup-";
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"backup selection entry_kind error propagates");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "backup selection error keeps destination");
	test_expect_kind("stage", TEST_PATH_MISSING,
					 "backup selection error cleans staging");
	test_expect_no_fun_entries("vendor", "backup selection error no backup");
	test_expect_manifest_unchanged("backup selection fail manifest");
	test_base_cwd();

	test_enter_swap_case("backup-selection-remove-fail");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "backup selection remove fail setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = ".fun-backup-";
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	g_remove_tree_fail_contains = "stage";
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_IO,
				"staging removal failure overrides backup selection error");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "backup selection remove fail keeps destination");
	test_expect_kind("stage", TEST_PATH_DIRECTORY,
					 "backup selection remove fail staging remains");
	test_expect_manifest_unchanged("backup selection remove fail manifest");
	test_base_cwd();

	/* Backup rename failure (other error) cleans staging and keeps dest. */
	test_enter_swap_case("backup-rename-fail");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "backup rename fail setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_ERR_IO;
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_IO, "backup rename failure returns IO");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "backup rename failure keeps destination");
	test_expect_kind("stage", TEST_PATH_MISSING,
					 "backup rename failure cleans staging");
	test_expect_manifest_unchanged("backup rename fail manifest");
	test_base_cwd();

	/* Rolled-back second rename with staging cleanup failure returns IO. */
	test_enter_swap_case("rolled-back-remove-fail");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "rolled-back remove fail setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_OK;
	g_rename_results[1] = FUN_PACKAGE_COPY_ERR_IO;
	g_rename_results[2] = FUN_PACKAGE_COPY_OK;
	g_remove_tree_fail_contains = "stage";
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_IO,
				"rolled-back staging removal failure returns IO");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "rolled-back destination restored");
	test_expect_manifest_unchanged("rolled-back remove fail manifest");
	test_base_cwd();

	/* Backup removal failure after success is best-effort. */
	test_enter_swap_case("backup-remove-fail");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "backup remove fail setup", "failed");
	test_reset_injections();
	g_remove_tree_fail_contains = ".fun-backup-";
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_OK, "backup removal failure still succeeds");
	test_expect_file_text("vendor/dep/new.txt", "new",
						  "backup removal failure keeps new destination");
	test_expect_file_text(backup0_file, "old",
						  "backup removal failure leaves recognizable backup");
	test_expect_kind("stage", TEST_PATH_MISSING,
					 "backup removal failure staging gone");
	test_expect_manifest_unchanged("backup remove fail manifest");
	test_base_cwd();

	/* Backup rename DESTINATION_EXISTS collision retries next candidate. */
	test_enter_swap_case("backup-rename-collision");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "backup collision setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_OK,
				"backup rename collision retries next candidate");
	test_expect_file_text("vendor/dep/new.txt", "new",
						  "backup collision retry replacement content");
	test_expect_kind("vendor/dep/old.txt", TEST_PATH_MISSING,
					 "backup collision retry removes old content");
	int backup_found = 0;
	test_check(test_platform_dir_has_prefix("vendor", ".fun-backup-",
											&backup_found) == TEST_STATUS_OK &&
				   !backup_found,
			   "backup collision retry leaves no backup", "backup leftover");
	test_expect_manifest_unchanged("backup collision manifest");
	test_base_cwd();

	/* Stale backup-0 directory is skipped, not overwritten. */
	test_enter_swap_case("backup-stale-skip");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "backup stale setup", "failed");
	char stale_backup0[512];
	test_candidate_path(stale_backup0, sizeof(stale_backup0), "vendor", "dep",
						".fun-backup-", 0);
	test_check(test_platform_make_dirs(stale_backup0) == TEST_STATUS_OK,
			   "stale backup0 mkdir", "failed");
	char stale_marker[600];
	test_join_path(stale_marker, stale_backup0, "marker.txt");
	test_check(test_platform_write_file(stale_marker, "stale", 5) ==
				   TEST_STATUS_OK,
			   "stale backup0 marker write", "failed");
	test_reset_injections();
	test_expect(test_swap_paths(default_ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_OK, "stale backup candidate skipped");
	test_expect_file_text(stale_marker, "stale",
						  "stale backup candidate untouched");
	test_expect_file_text("vendor/dep/new.txt", "new",
						  "stale backup replacement succeeded");
	test_expect_manifest_unchanged("stale backup manifest");
	test_base_cwd();
	test_group_end("Swap injected failure handling");
}

static void test_installer_swap_error_vendor_cleanup(void)
{
	test_group_begin();

	/* Fresh project: newly created vendor removed after swap error. */
	test_enter_case("work/install/swap-fresh");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "swap fresh setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_ERR_IO;
	FunPackageOps ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_IO,
				"installer absent swap error returns IO");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "installer removes newly created vendor after swap error");
	test_expect_manifest_unchanged("installer swap fresh manifest");
	test_base_cwd();

	test_enter_case("work/install/swap-fresh-collision");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "swap fresh collision setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
				"installer absent swap collision error returned");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "installer removes newly created vendor after collision");
	test_expect_manifest_unchanged("installer swap collision manifest");
	test_base_cwd();

	test_enter_case("work/install/swap-fresh-remove-fail");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "swap fresh remove fail setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	g_remove_empty_fail = 1;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_IO,
				"installer vendor cleanup OS failure returns IO");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "injected vendor cleanup failure leaves vendor");
	test_expect_manifest_unchanged("installer vendor cleanup fail manifest");
	test_base_cwd();

	/* Pre-existing vendor retained after swap error. */
	test_enter_case("work/install/swap-preexisting");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "swap preexisting setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_ERR_IO;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_IO,
				"installer swap error with pre-existing vendor");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "pre-existing vendor retained after swap error");
	test_expect_no_fun_entries("vendor",
							   "pre-existing vendor no staging after error");
	test_expect_manifest_unchanged("installer preexisting vendor manifest");
	test_base_cwd();

	/* Staging failure with newly created vendor removes empty vendor. */
	test_enter_case("work/install/stagefail-fresh");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/keep.txt", "keep", 4) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("target") == TEST_STATUS_OK &&
				   test_platform_write_file("target/t.txt", "target", 6) ==
					   TEST_STATUS_OK,
			   "stagefail fresh setup dirs", "failed");
	char abs_target[2048];
	test_check(test_platform_get_absolute("target", abs_target,
										  sizeof(abs_target)) == TEST_STATUS_OK,
			   "stagefail target absolute", "failed");
	test_check(test_make_default_dir_link("src/link", abs_target,
										  "stagefail nested link") != 0,
			   "stagefail fresh link created", "failed");
	test_expect_install("file://src", "dep",
						FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
						"staging failure returns symlink error");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "staging failure removes newly created vendor");
	test_expect_manifest_unchanged("stagefail fresh manifest");
	test_base_cwd();

	test_enter_case("work/install/stagefail-pre");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/keep.txt", "keep", 4) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("target") == TEST_STATUS_OK &&
				   test_platform_write_file("target/t.txt", "target", 6) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "stagefail pre setup", "failed");
	test_check(test_make_default_dir_link("src/link", abs_target,
										  "stagefail pre link") != 0,
			   "stagefail pre link created", "failed");
	test_expect_install("file://src", "dep",
						FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
						"staging failure with pre-existing vendor");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "staging failure keeps pre-existing vendor");
	test_expect_no_fun_entries("vendor", "staging failure cleans staging");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "staging failure keeps destination absent");
	test_expect_manifest_unchanged("stagefail pre manifest");
	test_base_cwd();

	/* Newly created vendor cleanup OS failure maps staging error to IO. */
	test_enter_case("work/install/stagefail-remove-fail");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/keep.txt", "keep", 4) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("target") == TEST_STATUS_OK &&
				   test_platform_write_file("target/t.txt", "target", 6) ==
					   TEST_STATUS_OK,
			   "stagefail remove fail setup", "failed");
	test_check(test_make_default_dir_link("src/link", abs_target,
										  "stagefail remove fail link") != 0,
			   "stagefail remove fail link created", "failed");
	test_reset_injections();
	g_remove_empty_fail = 1;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_IO,
				"vendor cleanup OS failure overrides staging error");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "vendor cleanup failure leaves vendor");
	test_expect_manifest_unchanged("stagefail remove fail manifest");
	test_base_cwd();

	/* DESTINATION_INVALID from vendor cleanup preserves original error. */
	test_enter_case("work/install/cleanup-destinvalid");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/keep.txt", "keep", 4) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("target") == TEST_STATUS_OK &&
				   test_platform_write_file("target/t.txt", "target", 6) ==
					   TEST_STATUS_OK,
			   "cleanup destinvalid setup", "failed");
	test_check(test_platform_get_absolute("target", abs_target,
										  sizeof(abs_target)) == TEST_STATUS_OK,
			   "cleanup destinvalid target absolute", "failed");
	test_check(test_make_default_dir_link("src/link", abs_target,
										  "cleanup destinvalid link") != 0,
			   "cleanup destinvalid link created", "failed");
	test_reset_injections();
	g_remove_empty_result = FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
				"vendor cleanup DESTINATION_INVALID preserves error");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "vendor cleanup DESTINATION_INVALID leaves vendor");
	test_expect_manifest_unchanged("cleanup destinvalid manifest");
	test_base_cwd();

	/* Newly created non-empty vendor is left untouched on cleanup error. */
	test_enter_case("work/install/cleanup-nonempty");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/keep.txt", "keep", 4) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("target") == TEST_STATUS_OK &&
				   test_platform_write_file("target/t.txt", "target", 6) ==
					   TEST_STATUS_OK,
			   "cleanup nonempty setup", "failed");
	test_check(test_platform_get_absolute("target", abs_target,
										  sizeof(abs_target)) == TEST_STATUS_OK,
			   "cleanup nonempty target absolute", "failed");
	test_check(test_make_default_dir_link("src/link", abs_target,
										  "cleanup nonempty link") != 0,
			   "cleanup nonempty link created", "failed");
	test_reset_injections();
	g_remove_tree_fail_contains = ".fun-stage-";
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_IO,
				"non-empty newly created vendor cleanup returns IO");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "non-empty newly created vendor not removed");
	int nonempty_stage_found = 0;
	test_check(
		test_platform_dir_has_prefix("vendor", ".fun-stage-",
									 &nonempty_stage_found) == TEST_STATUS_OK &&
			nonempty_stage_found,
		"non-empty vendor keeps staging content", "staging content missing");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "non-empty vendor destination absent");
	test_expect_manifest_unchanged("cleanup nonempty manifest");
	test_base_cwd();

	/* DESTINATION_INVALID cleanup preserves swap error code. */
	test_enter_case("work/install/swap-cleanup-destinvalid");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "swap cleanup destinvalid setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS;
	g_remove_empty_result = FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_DESTINATION_EXISTS,
				"swap vendor cleanup DESTINATION_INVALID preserves error");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "swap cleanup DESTINATION_INVALID leaves vendor");
	test_expect_manifest_unchanged("swap cleanup destinvalid manifest");
	test_base_cwd();

	/* Revalidate destination before swap catches invalid dest. */
	test_enter_case("work/install/revalidate-dest");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "revalidate setup", "failed");
	test_reset_injections();
	g_after_copy_file_create_dest = "vendor/dep";
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
				"installer revalidation rejects invalid destination");
	test_expect_file_text("vendor/dep", "intruder",
						  "revalidation intruder file stays");
	test_expect_no_fun_entries("vendor", "revalidation failure cleans staging");
	test_expect_manifest_unchanged("revalidate manifest");
	test_base_cwd();
	test_group_end("Installer swap error cleanup and revalidation");
}

/* ─── Installer failure propagation and overlap ──────────────────── */

static void test_installer_failures_and_overlap(void)
{
	test_group_begin();

	/* Existing destination preserved on staging failure. */
	test_enter_case("work/install/fail-existing");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/keep.txt", "keep", 4) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("target") == TEST_STATUS_OK &&
				   test_platform_write_file("target/t.txt", "target", 6) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK,
			   "fail-existing setup", "failed");
	char abs_target[2048];
	test_check(test_platform_get_absolute("target", abs_target,
										  sizeof(abs_target)) == TEST_STATUS_OK,
			   "fail-existing target absolute", "failed");
	test_check(test_make_default_dir_link("src/link", abs_target,
										  "fail-existing nested link") != 0,
			   "fail-existing link created", "failed");
	test_expect_install("file://src", "dep",
						FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
						"staging failure with existing destination");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "existing destination intact after failure");
	test_expect_kind("vendor/dep/keep.txt", TEST_PATH_MISSING,
					 "existing destination not partially updated");
	test_expect_no_fun_entries("vendor",
							   "existing destination failure cleans staging");
	test_expect_file_text("target/t.txt", "target",
						  "nested link target untouched");
	test_expect_manifest_unchanged("fail-existing manifest");
	test_base_cwd();

	/* Absent destination with pre-existing vendor on staging failure. */
	test_enter_case("work/install/fail-absent-pre");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/keep.txt", "keep", 4) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("target") == TEST_STATUS_OK &&
				   test_platform_write_file("target/t.txt", "target", 6) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "fail-absent-pre setup", "failed");
	test_check(test_platform_get_absolute("target", abs_target,
										  sizeof(abs_target)) == TEST_STATUS_OK,
			   "fail-absent-pre target absolute", "failed");
	test_check(test_make_default_dir_link("src/link", abs_target,
										  "fail-absent-pre nested link") != 0,
			   "fail-absent-pre link created", "failed");
	test_expect_install("file://src", "dep",
						FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
						"staging failure with absent destination");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "pre-existing vendor retained on staging failure");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "absent destination remains absent after failure");
	test_expect_no_fun_entries("vendor", "staging failure leaves no staging");
	test_expect_manifest_unchanged("fail-absent-pre manifest");
	test_base_cwd();

	/* Source "." overlaps destination vendor location. */
	test_enter_case("work/install/overlap-dot");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_write_file("project.txt", "project", 7) ==
					   TEST_STATUS_OK,
			   "overlap-dot setup", "failed");
	test_expect_install("file://.", "dep", FUN_PACKAGE_COPY_ERR_SOURCE_OVERLAP,
						"source dot overlaps vendor destination");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "overlap-dot preserves existing destination");
	test_expect_kind("vendor/dep/project.txt", TEST_PATH_MISSING,
					 "overlap-dot leaves no partial destination");
	test_expect_no_fun_entries("vendor", "overlap-dot cleans staging");
	test_expect_file_text("project.txt", "project",
						  "overlap-dot source unchanged");
	test_expect_manifest_unchanged("overlap-dot manifest");
	test_base_cwd();

	/* Source "vendor" overlaps staging location. */
	test_enter_case("work/install/overlap-vendor");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_write_file("vendor/extra.txt", "extra", 5) ==
					   TEST_STATUS_OK,
			   "overlap-vendor setup", "failed");
	test_expect_install("file://vendor", "dep",
						FUN_PACKAGE_COPY_ERR_SOURCE_OVERLAP,
						"source vendor overlaps staging");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "overlap-vendor preserves destination");
	test_expect_file_text("vendor/extra.txt", "extra",
						  "overlap-vendor preserves vendor contents");
	test_expect_no_fun_entries("vendor", "overlap-vendor cleans staging");
	test_expect_manifest_unchanged("overlap-vendor manifest");
	test_base_cwd();

	/* Fresh project source "." overlap removes newly created vendor. */
	test_enter_case("work/install/overlap-fresh");
	test_check(test_platform_write_file("root.txt", "root", 4) ==
				   TEST_STATUS_OK,
			   "overlap-fresh root write", "failed");
	test_expect_install("file://.", "dep", FUN_PACKAGE_COPY_ERR_SOURCE_OVERLAP,
						"source dot overlap in fresh project");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "overlap-fresh removes newly created vendor");
	test_expect_file_text("root.txt", "root", "overlap-fresh source unchanged");
	test_expect_manifest_unchanged("overlap-fresh manifest");
	test_base_cwd();

	/* Self-install from vendor/<name> over itself succeeds (not overlap). */
	test_enter_case("work/install/self-install");
	test_check(test_platform_make_dirs("vendor/dep/sub") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/sub/deep.txt", "deep",
											4) == TEST_STATUS_OK,
			   "self-install setup", "failed");
	test_expect_install("file://vendor/dep", "dep", FUN_PACKAGE_COPY_OK,
						"self-install from vendor/dep succeeds");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "self-install preserves copied content");
	test_expect_file_text("vendor/dep/sub/deep.txt", "deep",
						  "self-install preserves nested content");
	test_expect_no_fun_entries("vendor", "self-install no leftovers");
	test_expect_manifest_unchanged("self-install preserves manifest");
	test_base_cwd();
	test_group_end("Installer failure propagation and overlap");
}

static void test_manifest_isolation(void)
{
	test_group_begin();

	/* Sentinel manifest present: success and failure leave it unchanged. */
	test_enter_case("work/install/manifest");
	test_check(
		test_platform_make_dirs("src") == TEST_STATUS_OK &&
			test_platform_write_file("src/a.txt", "a", 1) == TEST_STATUS_OK &&
			test_platform_make_dirs("target") == TEST_STATUS_OK &&
			test_platform_write_file("target/t.txt", "t", 1) == TEST_STATUS_OK,
		"manifest present setup", "failed");
	test_expect_install("file://src", "dep", FUN_PACKAGE_COPY_OK,
						"manifest present install success");
	test_expect_manifest_unchanged("manifest present success unchanged");
	test_check(test_platform_make_dirs("srcbad") == TEST_STATUS_OK &&
				   test_platform_write_file("srcbad/a.txt", "a", 1) ==
					   TEST_STATUS_OK,
			   "manifest bad source setup", "failed");
	char abs_manifest_target[2048];
	test_check(test_platform_get_absolute("target", abs_manifest_target,
										  sizeof(abs_manifest_target)) ==
				   TEST_STATUS_OK,
			   "manifest target absolute", "failed");
	test_check(test_make_default_dir_link("srcbad/link", abs_manifest_target,
										  "manifest nested link") != 0,
			   "manifest nested link created", "failed");
	test_expect_install("file://srcbad", "dep2",
						FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
						"manifest present install failure");
	test_expect_manifest_unchanged("manifest present failure unchanged");
	test_check(test_platform_make_dirs("copysrc") == TEST_STATUS_OK &&
				   test_platform_write_file("copysrc/c.txt", "c", 1) ==
					   TEST_STATUS_OK,
			   "manifest copy source setup", "failed");
	test_expect(test_copy_paths("copysrc", "copydest"), FUN_PACKAGE_COPY_OK,
				"manifest present copy success");
	test_expect_manifest_unchanged("manifest present copy success unchanged");
	test_check(test_platform_make_dirs("copysrcbad") == TEST_STATUS_OK &&
				   test_platform_write_file("copysrcbad/c.txt", "c", 1) ==
					   TEST_STATUS_OK,
			   "manifest copy bad setup", "failed");
	test_check(test_make_default_dir_link("copysrcbad/link",
										  abs_manifest_target,
										  "manifest copy nested link") != 0,
			   "manifest copy link created", "failed");
	test_expect(test_copy_paths("copysrcbad", "copydestbad"),
				FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
				"manifest present copy failure");
	test_expect_manifest_unchanged("manifest present copy failure unchanged");
	test_base_cwd();

	/* No manifest: success and failure never create fun.ini. */
	test_enter_case("work/install/nomanifest");
	test_check(test_platform_remove_tree("fun.ini") == TEST_STATUS_OK,
			   "nomanifest remove sentinel", "failed");
	test_expect_no_manifest("nomanifest starts without manifest");
	test_check(
		test_platform_make_dirs("src") == TEST_STATUS_OK &&
			test_platform_write_file("src/a.txt", "a", 1) == TEST_STATUS_OK &&
			test_platform_make_dirs("target") == TEST_STATUS_OK &&
			test_platform_write_file("target/t.txt", "t", 1) == TEST_STATUS_OK,
		"nomanifest setup", "failed");
	test_expect_install("file://src", "dep", FUN_PACKAGE_COPY_OK,
						"install success without manifest");
	test_expect_no_manifest("success without manifest creates nothing");
	test_check(test_platform_make_dirs("srcbad") == TEST_STATUS_OK &&
				   test_platform_write_file("srcbad/a.txt", "a", 1) ==
					   TEST_STATUS_OK,
			   "nomanifest bad setup", "failed");
	char abs_nomanifest_target[2048];
	test_check(test_platform_get_absolute("target", abs_nomanifest_target,
										  sizeof(abs_nomanifest_target)) ==
				   TEST_STATUS_OK,
			   "nomanifest target absolute", "failed");
	test_check(test_make_default_dir_link("srcbad/link", abs_nomanifest_target,
										  "nomanifest nested link") != 0,
			   "nomanifest link created", "failed");
	test_expect_install("file://srcbad", "dep2",
						FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
						"install failure without manifest");
	test_expect_no_manifest("install failure without manifest creates nothing");
	test_check(test_platform_make_dirs("copysrc") == TEST_STATUS_OK &&
				   test_platform_write_file("copysrc/c.txt", "c", 1) ==
					   TEST_STATUS_OK,
			   "nomanifest copy setup", "failed");
	test_expect(test_copy_paths("copysrc", "copydest"), FUN_PACKAGE_COPY_OK,
				"copy success without manifest");
	test_expect_no_manifest("copy success without manifest creates nothing");
	test_check(test_platform_make_dirs("copysrcbad") == TEST_STATUS_OK &&
				   test_platform_write_file("copysrcbad/c.txt", "c", 1) ==
					   TEST_STATUS_OK,
			   "nomanifest copy bad setup", "failed");
	test_check(test_make_default_dir_link("copysrcbad/link",
										  abs_nomanifest_target,
										  "nomanifest copy link") != 0,
			   "nomanifest copy link created", "failed");
	test_expect(test_copy_paths("copysrcbad", "copydestbad"),
				FUN_PACKAGE_COPY_ERR_SOURCE_SYMLINK,
				"copy failure without manifest");
	test_expect_no_manifest("copy failure without manifest creates nothing");
	test_base_cwd();
	test_group_end("Manifest isolation");
}

static void test_entry_kind_propagation(void)
{
	test_group_begin();

	/* Vendor entry_kind error propagates before kind mapping. */
	test_enter_case("work/install/ek-vendor");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/a.txt", "a", 1) ==
					   TEST_STATUS_OK,
			   "ek vendor setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = "vendor";
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	FunPackageOps ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"vendor entry_kind error propagates");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "vendor entry_kind error creates nothing");
	test_expect_manifest_unchanged("ek vendor manifest");
	test_base_cwd();

	/* Destination entry_kind error propagates unchanged. */
	test_enter_case("work/install/ek-dest");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/a.txt", "a", 1) ==
					   TEST_STATUS_OK,
			   "ek dest setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = "vendor/dep";
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_INVALID_PATH;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_INVALID_PATH,
				"destination entry_kind error propagates");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "destination entry_kind error creates nothing");
	test_expect_manifest_unchanged("ek dest manifest");
	test_base_cwd();

	/* Staging candidate entry_kind error propagates and cleans vendor. */
	test_enter_case("work/install/ek-stage");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/a.txt", "a", 1) ==
					   TEST_STATUS_OK,
			   "ek stage setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = ".fun-stage-";
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY,
				"staging candidate entry_kind error propagates");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "staging candidate error cleans newly created vendor");
	test_expect_manifest_unchanged("ek stage manifest");
	test_base_cwd();

	/* Pre-swap destination revalidation entry_kind error propagates. */
	test_enter_case("work/install/ek-revalidate");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/a.txt", "a", 1) ==
					   TEST_STATUS_OK,
			   "ek revalidate setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = "vendor/dep";
	g_entry_kind_fail_match_index = 2;
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"revalidation entry_kind error propagates");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "revalidation error removes vendor");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "revalidation error leaves destination absent");
	test_expect_manifest_unchanged("ek revalidate manifest");
	test_base_cwd();

	/* Swap destination entry_kind error propagates before any rename. */
	test_enter_case("work/swap/ek-swap-dest");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK &&
				   test_platform_make_dirs("stage") == TEST_STATUS_OK &&
				   test_platform_write_file("stage/new.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "ek swap dest setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = "vendor/dep";
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	ops = test_ops_with_injections();
	test_expect(test_swap_paths(&ops, "vendor", "dep", "stage"),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"swap destination entry_kind error propagates");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "swap destination entry_kind error renames nothing");
	test_expect_kind("stage", TEST_PATH_DIRECTORY,
					 "swap destination entry_kind error leaves staging");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "swap destination entry_kind error keeps vendor");
	test_expect_manifest_unchanged("ek swap dest manifest");
	test_base_cwd();
	test_group_end("Entry kind error propagation");
}

static void test_installer_early_swap_and_race_recovery(void)
{
	test_group_begin();

	/* Early swap validation failure in fresh project cleans staging/vendor. */
	test_enter_case("work/install/swap-early-fresh");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/a.txt", "a", 1) ==
					   TEST_STATUS_OK,
			   "swap early fresh setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = "vendor/dep";
	g_entry_kind_fail_match_index = 3;
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	FunPackageOps ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"early swap error propagates in fresh project");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "early swap error removes newly created vendor");
	test_expect_manifest_unchanged("swap early fresh manifest");
	test_base_cwd();

	/* Early swap validation failure with existing destination/vendor. */
	test_enter_case("work/install/swap-early-existing");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/a.txt", "new", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK,
			   "swap early existing setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = "vendor/dep";
	g_entry_kind_fail_match_index = 3;
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG,
				"early swap error propagates with existing vendor");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "early swap error keeps pre-existing vendor");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "early swap error preserves destination");
	test_expect_no_fun_entries("vendor",
							   "early swap error cleans staging in vendor");
	test_expect_manifest_unchanged("swap early existing manifest");
	test_base_cwd();

	/* Staging removal failure overrides early swap error with IO. */
	test_enter_case("work/install/swap-early-remove-fail");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/a.txt", "a", 1) ==
					   TEST_STATUS_OK,
			   "swap early remove fail setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = "vendor/dep";
	g_entry_kind_fail_match_index = 3;
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	g_remove_tree_fail_contains = ".fun-stage-";
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_IO,
				"staging removal failure overrides early swap error");
	test_expect_kind("vendor", TEST_PATH_DIRECTORY,
					 "early swap removal failure leaves vendor");
	int early_stage_found = 0;
	test_check(test_platform_dir_has_prefix("vendor", ".fun-stage-",
											&early_stage_found) ==
					   TEST_STATUS_OK &&
				   early_stage_found,
			   "early swap removal failure keeps staging", "staging missing");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "early swap removal failure destination absent");
	test_expect_manifest_unchanged("swap early remove fail manifest");
	test_base_cwd();

	/* Destination invalid-kind race in swap early error cleans vendor. */
	test_enter_case("work/install/swap-early-invalid-kind");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/a.txt", "a", 1) ==
					   TEST_STATUS_OK,
			   "swap early invalid kind setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = "vendor/dep";
	g_entry_kind_fail_match_index = 0;
	g_entry_kind_override_match_index = 3;
	g_entry_kind_override_kind = FUN_PACKAGE_ENTRY_REGULAR_FILE;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
				"swap destination invalid kind propagates");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "swap invalid kind race removes newly created vendor");
	test_expect_manifest_unchanged("swap early invalid kind manifest");
	test_base_cwd();

	/* Destination invalid-kind race with existing destination preserved. */
	test_enter_case("work/install/swap-early-invalid-kind-existing");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/a.txt", "new", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK,
			   "swap early invalid kind existing setup", "failed");
	test_reset_injections();
	g_entry_kind_fail_contains = "vendor/dep";
	g_entry_kind_fail_match_index = 0;
	g_entry_kind_override_match_index = 3;
	g_entry_kind_override_kind = FUN_PACKAGE_ENTRY_REGULAR_FILE;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID,
				"swap invalid kind race with existing destination");
	test_expect_file_text("vendor/dep/old.txt", "old",
						  "invalid kind race preserves destination");
	test_expect_no_fun_entries("vendor", "invalid kind race cleans staging");
	test_expect_manifest_unchanged("swap early invalid kind existing manifest");
	test_base_cwd();

	/* Installer preserves ROLLBACK_FAILED despite staging cleanup failure. */
	test_enter_case("work/install/swap-rollback-cleanup-fail");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/a.txt", "new", 3) ==
					   TEST_STATUS_OK &&
				   test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK &&
				   test_platform_write_file("vendor/dep/old.txt", "old", 3) ==
					   TEST_STATUS_OK,
			   "swap rollback cleanup setup", "failed");
	test_reset_injections();
	g_rename_results[0] = FUN_PACKAGE_COPY_OK;
	g_rename_results[1] = FUN_PACKAGE_COPY_ERR_IO;
	g_rename_results[2] = FUN_PACKAGE_COPY_ERR_IO;
	g_remove_tree_fail_contains = ".fun-stage-";
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED,
				"installer preserves ROLLBACK_FAILED on cleanup failure");
	char rollback_backup[512];
	test_candidate_path(rollback_backup, sizeof(rollback_backup), "vendor",
						"dep", ".fun-backup-", 0);
	char rollback_backup_file[600];
	test_join_path(rollback_backup_file, rollback_backup, "old.txt");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "rollback cleanup failure destination absent");
	test_expect_file_text(rollback_backup_file, "old",
						  "rollback cleanup failure keeps backup tree");
	int rollback_stage_found = 0;
	test_check(test_platform_dir_has_prefix("vendor", ".fun-stage-",
											&rollback_stage_found) ==
					   TEST_STATUS_OK &&
				   rollback_stage_found,
			   "rollback cleanup failure leaves staging when cleanup failed",
			   "staging missing");
	test_expect_manifest_unchanged("swap rollback cleanup manifest");
	test_base_cwd();

	/* Vendor create_directory collision recheck directory continues. */
	test_enter_case("work/install/vendor-race-dir");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "vendor race dir setup", "failed");
	test_reset_injections();
	g_create_dir_exists_path = "vendor";
	g_create_dir_exists_action = 1;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_OK, "vendor race directory recheck continues");
	test_expect_file_text("vendor/dep/f.txt", "new",
						  "vendor race directory install content");
	test_expect_no_fun_entries("vendor", "vendor race directory no leftovers");
	test_expect_manifest_unchanged("vendor race dir manifest");
	test_base_cwd();

	/* Vendor create_directory collision recheck entry_kind error -> IO. */
	test_enter_case("work/install/vendor-race-ek-error");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "vendor race ek setup", "failed");
	test_reset_injections();
	g_create_dir_exists_path = "vendor";
	g_create_dir_exists_action = 3;
	g_entry_kind_fail_contains = "vendor";
	g_entry_kind_fail_match_index = 3;
	g_entry_kind_fail_error = FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_IO,
				"vendor race recheck entry_kind error returns IO");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "vendor race recheck error leaves no vendor");
	test_expect_manifest_unchanged("vendor race ek manifest");
	test_base_cwd();

	/* Vendor create_directory collision recheck non-directory -> IO. */
	test_enter_case("work/install/vendor-race-nondir");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "vendor race nondir setup", "failed");
	test_reset_injections();
	g_create_dir_exists_path = "vendor";
	g_create_dir_exists_action = 2;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_IO,
				"vendor race recheck non-directory returns IO");
	test_expect_kind("vendor", TEST_PATH_REGULAR_FILE,
					 "vendor race non-directory left as file");
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "vendor race non-directory creates no destination");
	test_expect_manifest_unchanged("vendor race nondir manifest");
	test_base_cwd();

	/* Staging root collision DESTINATION_EXISTS retries next candidate. */
	test_enter_case("work/install/stage-race-retry");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "stage race retry setup", "failed");
	char race_candidate0[512];
	test_candidate_path(race_candidate0, sizeof(race_candidate0), "vendor",
						"racedep", ".fun-stage-", 0);
	test_reset_injections();
	g_create_dir_exists_path = race_candidate0;
	g_create_dir_exists_action = 3;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "racedep", "vendor", &ops),
				FUN_PACKAGE_COPY_OK,
				"staging root collision retries next candidate");
	test_expect_file_text("vendor/racedep/f.txt", "new",
						  "staging root collision retry content");
	test_expect_no_fun_entries("vendor",
							   "staging root collision retry no leftovers");
	test_expect_manifest_unchanged("stage race retry manifest");
	test_base_cwd();

	/* Staging root collision exhaustion through installer returns IO. */
	test_enter_case("work/install/stage-race-exhaust");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK &&
				   test_platform_write_file("src/f.txt", "new", 3) ==
					   TEST_STATUS_OK,
			   "stage race exhaust setup", "failed");
	test_reset_injections();
	g_create_dir_exists_contains = ".fun-stage-";
	g_create_dir_exists_action = 3;
	ops = test_ops_with_injections();
	test_expect(test_install_at_text("file://src", "dep", "vendor", &ops),
				FUN_PACKAGE_COPY_ERR_IO,
				"staging root collision exhaustion returns IO");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "staging root exhaustion removes newly created vendor");
	test_expect_manifest_unchanged("stage race exhaust manifest");
	test_base_cwd();
	test_reset_injections();
	test_group_end("Installer early swap cleanup and race recovery");
}

int test_main(void)
{
	fun_console_write_line("Running file-dependency-copy tests:");
	test_check(test_platform_get_cwd(g_base_cwd, sizeof(g_base_cwd)) ==
				   TEST_STATUS_OK,
			   "get initial cwd", "get_cwd failed");
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare work dir", "prepare_work failed");
	test_error_messages();
	test_name_validation();
	test_path_limits();
	test_raw_paths();
	test_copy_tree_group();
	test_symlink_rejection();
	test_direct_backend();
	test_installer_validation();
	test_installer_candidates();
	test_swap_validation();
	test_swap_success_and_links();
	test_swap_injected_failures();
	test_installer_swap_error_vendor_cleanup();
	test_installer_failures_and_overlap();
	test_manifest_isolation();
	test_entry_kind_propagation();
	test_installer_early_swap_and_race_recovery();
	test_base_cwd();
	test_check(test_platform_cleanup_work() == TEST_STATUS_OK,
			   "cleanup work dir", "cleanup_work failed");

	fun_console_write("Passed groups: ");
	test_write_uint((unsigned int)g_passes);
	fun_console_write_line("");
	fun_console_write("Total checks: ");
	test_write_uint((unsigned int)g_checks);
	fun_console_write_line("");
	fun_console_write("Failed checks: ");
	test_write_uint((unsigned int)g_failures);
	fun_console_write_line("");
	fun_console_write("Skipped cases: ");
	test_write_uint((unsigned int)test_platform_skip_count());
	fun_console_write_line("");
	if (g_failures == 0) {
		fun_console_write_line("All file-dependency-copy tests passed!");
		return 0;
	}
	fun_console_write_line("File-dependency-copy tests FAILED");
	return 1;
}
