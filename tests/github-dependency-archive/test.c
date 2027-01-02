/* github-dependency-archive integration tests (no platform headers, no stdlib) */
#include "platform.h"

#include <stdint.h>

#include "build/build.h"
#include "build/generator.h"
#include "build/generator_internal.h"
#include "fundamental/console/console.h"
#include "fundamental/crypto/crypto.h"
#include "package/copy_internal.h"
#include "package/github_internal.h"
#include "package/spec_internal.h"

extern uint32_t fun_compression_crc32(const uint8_t *data, size_t length);

static int g_checks = 0;
static int g_failures = 0;
static int g_passes = 0;
static int g_group_failures = 0;
static char g_base_cwd[2048];

/* ─── Local string helpers ───────────────────────────────────────── */

static size_t test_strlen(const char *text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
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

static int test_slice_equals(const char *data, size_t length,
							 const char *literal)
{
	size_t literal_length = test_strlen(literal);
	return length == literal_length &&
		   test_bytes_equal(data, literal, literal_length);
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

static int test_contains(const char *haystack, const char *needle)
{
	size_t needle_length = test_strlen(needle);
	if (needle_length == 0)
		return 1;
	size_t haystack_length = test_strlen(haystack);
	if (needle_length > haystack_length)
		return 0;
	for (size_t i = 0; i + needle_length <= haystack_length; i++) {
		if (test_bytes_equal(haystack + i, needle, needle_length))
			return 1;
	}
	return 0;
}

/* Generated scripts always read vendor/fundamental/VERSION at run time.
 * Return 1 if the script references any other vendor/ path (include flag or
 * vendor source entry). */
static int test_has_unexpected_vendor_path(const char *script)
{
	const char *needle = "vendor/";
	const char *allowed = "vendor/fundamental/VERSION";
	size_t needle_length = test_strlen(needle);
	size_t allowed_length = test_strlen(allowed);
	size_t script_length = test_strlen(script);
	for (size_t i = 0; i + needle_length <= script_length; i++) {
		if (!test_bytes_equal(script + i, needle, needle_length))
			continue;
		if (i + allowed_length <= script_length &&
			test_bytes_equal(script + i, allowed, allowed_length))
			continue;
		return 1;
	}
	return 0;
}

static size_t test_count_occurrences(const char *haystack, const char *needle)
{
	size_t needle_length = test_strlen(needle);
	if (needle_length == 0)
		return 0;
	size_t haystack_length = test_strlen(haystack);
	size_t count = 0;
	for (size_t i = 0; i + needle_length <= haystack_length;) {
		if (test_bytes_equal(haystack + i, needle, needle_length)) {
			count++;
			i += needle_length;
		} else {
			i++;
		}
	}
	return count;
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

static void test_pad_number(char *out, const char *prefix, unsigned int value,
							unsigned int width)
{
	test_copy(out, prefix);
	char digits[16];
	test_uint_to_text(value, digits);
	size_t have = test_strlen(digits);
	for (size_t i = have; i < width; i++)
		test_append(out, "0");
	test_append(out, digits);
}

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
	test_check(test_platform_write_file(path, text, test_strlen(text)) ==
				   TEST_STATUS_OK,
			   "write file", path);
}

static void test_write_nested(const char *path, const char *text);

static void test_expect_file_equals(const char *path, const char *expected,
									const char *label)
{
	int equal = 0;
	TestStatus status = test_platform_file_equals_bytes(
		path, expected, test_strlen(expected), &equal);
	test_check(status == TEST_STATUS_OK && equal, label,
			   "file content differs");
}

static void test_expect_version_file(const char *path, const char *version,
									 size_t version_length, const char *label)
{
	char expected[256];
	for (size_t i = 0; i < version_length; i++)
		expected[i] = version[i];
	expected[version_length] = '\n';
	int equal = 0;
	TestStatus status = test_platform_file_equals_bytes(
		path, expected, version_length + 1, &equal);
	test_check(status == TEST_STATUS_OK && equal, label,
			   "VERSION content differs");
}

static void test_expect_kind(const char *path, TestPathKind expected,
							 const char *label)
{
	TestPathKind kind = TEST_PATH_MISSING;
	TestStatus status = test_platform_path_kind(path, &kind);
	test_check(status == TEST_STATUS_OK && kind == expected, label,
			   "unexpected path kind");
}

static void test_expect_no_dot_fun_entries(const char *label)
{
	int found = 0;
	TestStatus status = test_platform_dir_has_prefix("vendor", ".fun-", &found);
	test_check(status == TEST_STATUS_OK && !found, label,
			   "staging/backup entry remains");
}

/* ─── Fixture builders (tar + gzip) ──────────────────────────────── */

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
							  unsigned char *out, size_t cap, int use_override,
							  uint32_t isize_override, int corrupt_crc,
							  int truncate_bytes)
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
	if (corrupt_crc)
		crc ^= 0xFFFFFFFFu;
	uint32_t isize = use_override ? isize_override : (uint32_t)length;
	out[pos++] = (unsigned char)(crc & 0xFF);
	out[pos++] = (unsigned char)((crc >> 8) & 0xFF);
	out[pos++] = (unsigned char)((crc >> 16) & 0xFF);
	out[pos++] = (unsigned char)((crc >> 24) & 0xFF);
	out[pos++] = (unsigned char)(isize & 0xFF);
	out[pos++] = (unsigned char)((isize >> 8) & 0xFF);
	out[pos++] = (unsigned char)((isize >> 16) & 0xFF);
	out[pos++] = (unsigned char)((isize >> 24) & 0xFF);
	if (truncate_bytes > 0 && (size_t)truncate_bytes < pos)
		pos -= (size_t)truncate_bytes;
	return pos;
}

static unsigned char g_tar_buffer[65536];
static unsigned char g_gzip_buffer[131072];
static unsigned char g_second_gzip_buffer[131072];
static size_t g_tar_length = 0;
static size_t g_gzip_length = 0;

static const FixtureEntry g_basic_entries[] = {
	{ "repo-1.0/", NULL, 0, '5' },
	{ "repo-1.0/arch/x.c", "arch", 4, '0' },
	{ "repo-1.0/include/h.h", "head", 4, '0' },
	{ "repo-1.0/src/s.c", "src", 3, '0' },
	{ "repo-1.0/src/link", NULL, 0, '2' },
	{ "repo-1.0/src/weird", NULL, 0, '3' },
	{ "repo-1.0/docs/readme.txt", "docs", 4, '0' },
	{ "repo-1.0/README.md", "root", 4, '0' },
};

static void test_build_basic_gzip(int use_override, uint32_t override,
								  int corrupt_crc, int truncate_bytes,
								  const FixtureEntry *entries, size_t count)
{
	g_tar_length =
		test_tar_build(g_tar_buffer, sizeof(g_tar_buffer), entries, count);
	test_check(g_tar_length > 0, "tar fixture built", "tar build failed");
	g_gzip_length = test_gzip_store(g_tar_buffer, g_tar_length, g_gzip_buffer,
									sizeof(g_gzip_buffer), use_override,
									override, corrupt_crc, truncate_bytes);
	test_check(g_gzip_length > 0, "gzip fixture built", "gzip build failed");
}

/* ─── Fake transport ─────────────────────────────────────────────── */

typedef struct {
	int attempts;
	int metadata_calls;
	int archive_calls;
	char metadata_host[64];
	char metadata_path[1024];
	char archive_host[64];
	char archive_path[1024];
	int network_failures;
	FunPackageGithubError immediate_error;
	const char *metadata_body;
	size_t metadata_length;
	int metadata_status;
	int metadata_truncated;
	const unsigned char *archive_body;
	size_t archive_length;
	int archive_status;
	int archive_truncated;
} FakeTransport;

static FakeTransport g_fake;

static void test_fake_reset(void)
{
	char *bytes = (char *)&g_fake;
	for (size_t i = 0; i < sizeof(g_fake); i++)
		bytes[i] = 0;
	g_fake.metadata_status = 200;
	g_fake.archive_status = 200;
}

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

static FunPackageGithubError fake_http_get(const char *host, const char *path,
										   unsigned char *body, size_t capacity,
										   size_t *body_length,
										   int *status_code, int *truncated)
{
	g_fake.attempts++;
	int is_metadata = test_streq(host, "api.github.com");
	if (is_metadata) {
		g_fake.metadata_calls++;
		test_copy_slice(g_fake.metadata_host, sizeof(g_fake.metadata_host),
						host, test_strlen(host));
		test_copy_slice(g_fake.metadata_path, sizeof(g_fake.metadata_path),
						path, test_strlen(path));
	} else {
		g_fake.archive_calls++;
		test_copy_slice(g_fake.archive_host, sizeof(g_fake.archive_host), host,
						test_strlen(host));
		test_copy_slice(g_fake.archive_path, sizeof(g_fake.archive_path), path,
						test_strlen(path));
	}
	if (g_fake.immediate_error != FUN_PACKAGE_GITHUB_OK)
		return g_fake.immediate_error;
	if (g_fake.network_failures > 0) {
		g_fake.network_failures--;
		return FUN_PACKAGE_GITHUB_ERR_NETWORK;
	}
	const char *source = NULL;
	size_t source_length = 0;
	int status = 200;
	int explicit_truncated = 0;
	if (is_metadata) {
		source = g_fake.metadata_body;
		source_length = g_fake.metadata_length;
		status = g_fake.metadata_status;
		explicit_truncated = g_fake.metadata_truncated;
	} else {
		source = (const char *)g_fake.archive_body;
		source_length = g_fake.archive_length;
		status = g_fake.archive_status;
		explicit_truncated = g_fake.archive_truncated;
	}
	size_t copied = source_length;
	int was_truncated = explicit_truncated;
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

/* ─── Spec/result helpers ────────────────────────────────────────── */

static void test_parse_github_spec(const char *text, FunDepSpec *spec,
								   const char *label)
{
	FunDepSpec parsed;
	FunDepSpecError error = fun_dep_spec_parse((String)text, &parsed);
	test_check(error == FUN_DEP_SPEC_OK, label, "parse failed");
	if (error == FUN_DEP_SPEC_OK)
		*spec = parsed;
}

static void test_direct_github_spec(FunDepSpec *spec, const char *source,
									int has_ref, const char *ref,
									size_t ref_length, int has_digest,
									const char *digest)
{
	char *bytes = (char *)spec;
	for (size_t i = 0; i < sizeof(*spec); i++)
		bytes[i] = 0;
	spec->scheme = FUN_DEP_SPEC_SCHEME_GITHUB;
	spec->transport = FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE;
	spec->source = (String)source;
	spec->source_length = test_strlen(source);
	spec->has_ref = has_ref;
	spec->ref = has_ref ? (String)ref : (String)NULL;
	spec->ref_length = has_ref ? ref_length : 0;
	spec->has_digest = has_digest;
	if (has_digest && digest != NULL) {
		for (size_t i = 0; i < 64; i++)
			spec->digest[i] = digest[i];
	}
}

static FunPackageGithubError
test_install_at(const FunDepSpec *spec, const char *name,
				FunPackageGithubResult *result, const FunPackageOps *fs_ops,
				const FunPackageGithubLimits *limits)
{
	FunPackageGithubOps ops;
	ops.http_get = fake_http_get;
	return fun_package_install_github_at(spec, name, result, "vendor", 6, &ops,
										 fs_ops, limits);
}

static void test_set_basic_fake(void)
{
	test_fake_reset();
	g_fake.archive_body = g_gzip_buffer;
	g_fake.archive_length = g_gzip_length;
}

static void test_expect_github(FunPackageGithubError actual,
							   FunPackageGithubError expected,
							   const char *label)
{
	g_checks++;
	if (actual == expected)
		return;
	g_failures++;
	g_group_failures++;
	fun_console_write("FAIL: ");
	fun_console_write_line(label);
	fun_console_write("  expected ");
	fun_console_write(fun_package_github_error_message(expected));
	fun_console_write(" got ");
	fun_console_write_line(fun_package_github_error_message(actual));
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

static void test_sha256_known_answer_vectors(void)
{
	test_group_begin();
	char hex[65];
	test_compute_digest_hex((const unsigned char *)"", 0, hex);
	test_check(test_streq(hex, "e3b0c44298fc1c149afbf4c8996fb924"
							   "27ae41e4649b934ca495991b7852b855"),
			   "SHA-256 empty message vector", hex);
	const char *abc = "abc";
	test_compute_digest_hex((const unsigned char *)abc, 3, hex);
	test_check(test_streq(hex, "ba7816bf8f01cfea414140de5dae2223"
							   "b00361a396177a9cb410ff61f20015ad"),
			   "SHA-256 abc message vector", hex);
	const char *two_block =
		"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
	test_compute_digest_hex((const unsigned char *)two_block, 56, hex);
	test_check(test_streq(hex, "248d6a61d20638b8e5c026930c3e6039"
							   "a33ce45964ff2167f6ecedd419db06c1"),
			   "SHA-256 56-byte multi-block vector", hex);
	test_group_end("SHA-256 known-answer vectors");
}

static void test_set_stale_result(FunPackageGithubResult *result)
{
	test_copy(result->resolved_tag, "stale");
	test_copy(result->archive_sha256, "stale");
}

static void test_expect_result_cleared(const FunPackageGithubResult *result,
									   const char *label)
{
	test_check(result->resolved_tag[0] == '\0' &&
				   result->archive_sha256[0] == '\0',
			   label, "result fields not cleared");
}

static void test_expect_archive_digest(const FunPackageGithubResult *result,
									   const char *expected, const char *label)
{
	test_check(test_streq(result->archive_sha256, expected), label,
			   result->archive_sha256);
}

#define TEST_STALE_FAILURE(call_expression, expected_error, label)        \
	do {                                                                  \
		test_set_stale_result(&result);                                   \
		test_expect_github((call_expression), (expected_error), (label)); \
		test_expect_result_cleared(&result, (label));                     \
	} while (0)

/* ─── Group: error messages and diagnostics ──────────────────────── */

static void test_github_messages_and_format_error(void)
{
	test_group_begin();
	const char *messages[18];
	for (int i = 0; i < 18; i++) {
		messages[i] =
			fun_package_github_error_message((FunPackageGithubError)i);
		test_check(messages[i] != NULL && messages[i][0] != '\0',
				   "message non-empty", "empty error message");
	}
	for (int i = 0; i < 18; i++) {
		for (int j = i + 1; j < 18; j++) {
			test_check(!test_streq(messages[i], messages[j]),
					   "messages pairwise distinct", "duplicate message");
		}
	}
	const char *unknown =
		fun_package_github_error_message((FunPackageGithubError)999);
	test_check(unknown != NULL && unknown[0] != '\0',
			   "unknown error message non-empty", "empty fallback");

	char buffer[512];
	char sentinel[16];
	for (size_t i = 0; i < sizeof(sentinel); i++)
		sentinel[i] = (char)0xAA;
	test_expect_github(
		fun_package_github_format_error(FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH,
										NULL, buffer, sizeof(buffer)),
		FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT, "null name rejected");
	test_expect_github(
		fun_package_github_format_error(FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH,
										"mylib", NULL, sizeof(buffer)),
		FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT, "null output rejected");
	for (size_t i = 0; i < sizeof(buffer); i++)
		buffer[i] = (char)0xAA;
	test_expect_github(
		fun_package_github_format_error(FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH,
										"mylib", buffer, 0),
		FUN_PACKAGE_GITHUB_ERR_BUFFER_TOO_SMALL, "zero-size buffer rejected");
	test_check((unsigned char)buffer[0] == 0xAA, "zero-size buffer untouched",
			   "buffer was modified");
	for (size_t i = 0; i < sizeof(buffer); i++)
		buffer[i] = (char)0xAA;
	test_expect_github(
		fun_package_github_format_error(FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH,
										"mylib", buffer, 8),
		FUN_PACKAGE_GITHUB_ERR_BUFFER_TOO_SMALL, "small buffer rejected");
	test_check((unsigned char)buffer[0] == 0xAA, "small buffer untouched",
			   "buffer was partially written");

	test_expect_github(
		fun_package_github_format_error(FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH,
										"mylib", buffer, sizeof(buffer)),
		FUN_PACKAGE_GITHUB_OK, "diagnostic formats");
	test_check(test_contains(buffer, "mylib") &&
				   test_contains(buffer, "digest mismatch"),
			   "digest diagnostic names dependency and mismatch", buffer);
	size_t full_length = test_strlen(buffer);
	for (size_t i = 0; i < sizeof(buffer); i++)
		buffer[i] = (char)0xAA;
	test_expect_github(
		fun_package_github_format_error(FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH,
										"mylib", buffer, full_length),
		FUN_PACKAGE_GITHUB_ERR_BUFFER_TOO_SMALL,
		"buffer without terminator rejected");
	test_check((unsigned char)buffer[0] == 0xAA,
			   "terminator-short buffer untouched", "buffer was modified");
	test_expect_github(
		fun_package_github_format_error(FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH,
										"mylib", buffer, full_length + 1),
		FUN_PACKAGE_GITHUB_OK, "exact-fit buffer accepted");

	char control_name[10];
	control_name[0] = 'a';
	control_name[1] = 0x01;
	control_name[2] = 'b';
	control_name[3] = '\r';
	control_name[4] = '\n';
	control_name[5] = 0x7F;
	control_name[6] = 'c';
	control_name[7] = '\0';
	test_expect_github(
		fun_package_github_format_error(FUN_PACKAGE_GITHUB_ERR_IO, control_name,
										buffer, sizeof(buffer)),
		FUN_PACKAGE_GITHUB_OK, "control-byte diagnostic formats");
	test_check(test_contains(buffer, "a\\x01b\\x0D\\x0A\\x7Fc"),
			   "control bytes escaped uppercase", buffer);
	int raw_control = 0;
	for (size_t i = 0; buffer[i] != '\0'; i++) {
		unsigned char byte = (unsigned char)buffer[i];
		if (byte < 0x20 || byte == 0x7F)
			raw_control = 1;
	}
	test_check(!raw_control, "no raw control bytes in diagnostic", buffer);
	const char *utf8_name = "caf\xC3\xA9";
	test_expect_github(
		fun_package_github_format_error(FUN_PACKAGE_GITHUB_ERR_IO, utf8_name,
										buffer, sizeof(buffer)),
		FUN_PACKAGE_GITHUB_OK, "UTF-8 diagnostic formats");
	test_check(test_contains(buffer, "caf\xC3\xA9"),
			   "UTF-8 bytes emitted verbatim", buffer);
	test_group_end("GitHub error messages and diagnostics");
}

/* ─── Group: pure validation and paths ───────────────────────────── */

static void test_github_validation(void)
{
	test_group_begin();
	test_build_basic_gzip(0, 0, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	test_enter_case("work/gh_validation");

	FunDepSpec valid;
	test_parse_github_spec("github://owner/repo@v1.2.3", &valid,
						   "parse valid tag spec");
	FunPackageGithubResult result;
	FunPackageGithubOps ops;
	ops.http_get = fake_http_get;

	for (size_t i = 0; i < sizeof(result.resolved_tag); i++)
		result.resolved_tag[i] = 'x';
	for (size_t i = 0; i < sizeof(result.archive_sha256); i++)
		result.archive_sha256[i] = 'x';
	test_expect_github(
		fun_package_install_github_at(NULL, "dep", &result, "vendor", 6, &ops,
									  fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT, "NULL spec rejected");
	test_expect_result_cleared(&result, "failure clears result fields");
	TEST_STALE_FAILURE(
		fun_package_install_github_at(&valid, NULL, &result, "vendor", 6, &ops,
									  fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT, "NULL name rejected");
	test_expect_github(
		fun_package_install_github_at(&valid, "dep", NULL, "vendor", 6, &ops,
									  fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT, "NULL result rejected");
	TEST_STALE_FAILURE(
		fun_package_install_github_at(&valid, "dep", &result, NULL, 6, &ops,
									  fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT, "NULL vendor rejected");
	TEST_STALE_FAILURE(
		fun_package_install_github_at(&valid, "dep", &result, "vendor", 6, NULL,
									  fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT, "NULL transport ops rejected");
	TEST_STALE_FAILURE(
		fun_package_install_github_at(&valid, "dep", &result, "vendor", 6, &ops,
									  NULL, NULL),
		FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT, "NULL fs ops rejected");
	TEST_STALE_FAILURE(fun_package_install_github(NULL, "dep", &result),
					   FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT,
					   "public NULL spec rejected");

	test_fake_reset();
	const char *non_github[] = {
		"file://source",   "https://host/repo", "ssh://host/repo",
		"git://host/repo", "git+file://source", "http://host/repo",
	};
	for (size_t i = 0; i < sizeof(non_github) / sizeof(non_github[0]); i++) {
		FunDepSpec spec;
		test_parse_github_spec(non_github[i], &spec, "parse non-GitHub spec");
		TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
										   fun_package_default_ops(), NULL),
						   FUN_PACKAGE_GITHUB_ERR_UNSUPPORTED_TRANSPORT,
						   "non-GitHub transport rejected");
	}
	test_check(g_fake.attempts == 0, "validation made no network calls",
			   "fake transport was called");

	/* Malformed sources and direct-structure fields. */
	char owner256[257];
	test_fill_repeat(owner256, "o", 1, 256);
	FunDepSpec spec;
	test_direct_github_spec(&spec, "github://owner/repo", 1, "v1.0.0", 6, 0,
							NULL);
	test_set_basic_fake();
	test_expect_github(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_OK, "minimal valid direct spec installs");
	test_expect_kind("vendor/dep/src/s.c", TEST_PATH_REGULAR_FILE,
					 "direct valid spec extracted tree");

	test_direct_github_spec(&spec, "github://", 0, NULL, 0, 0, NULL);
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC, "empty payload source rejected");
	test_direct_github_spec(&spec, "github:/", 0, NULL, 0, 0, NULL);
	TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC,
					   "source shorter than github:// rejected");
	/* Direct spec with NULL source. */
	test_direct_github_spec(&spec, "github://owner/repo", 0, NULL, 0, 0, NULL);
	spec.source = NULL;
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC, "NULL source rejected");
	const char *bad_sources[] = {
		"https://owner/repo",	 "github:/owner/repo",
		"github://owner",		 "github:///repo",
		"github://owner/",		 "github://owner/repo/extra",
		"github://./repo",		 "github://owner/..",
		"github://own er/repo",	 "github://owner/re@po",
		"github://owner/repo@x", "github://own!er/repo",
	};
	for (size_t i = 0; i < sizeof(bad_sources) / sizeof(bad_sources[0]); i++) {
		test_direct_github_spec(&spec, bad_sources[i], 0, NULL, 0, 0, NULL);
		TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
										   fun_package_default_ops(), NULL),
						   FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC,
						   "malformed source rejected");
	}
	/* 256-byte owner and repo rejected. */
	char owner_source[600];
	test_copy(owner_source, "github://");
	test_append(owner_source, owner256);
	test_append(owner_source, "/repo");
	test_direct_github_spec(&spec, owner_source, 0, NULL, 0, 0, NULL);
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC, "overlong owner rejected");
	char repo256[257];
	test_fill_repeat(repo256, "r", 1, 256);
	test_copy(owner_source, "github://owner/");
	test_append(owner_source, repo256);
	test_direct_github_spec(&spec, owner_source, 0, NULL, 0, 0, NULL);
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC, "overlong repo rejected");

	/* has_ref inconsistency both directions. */
	test_direct_github_spec(&spec, "github://owner/repo", 1, NULL, 0, 0, NULL);
	spec.has_ref = 1;
	spec.ref = NULL;
	spec.ref_length = 0;
	TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC,
					   "has_ref=1 with NULL ref rejected");
	test_direct_github_spec(&spec, "github://owner/repo", 0, NULL, 0, 0, NULL);
	spec.has_ref = 1;
	spec.ref = (String) "v1";
	spec.ref_length = 0;
	TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC,
					   "has_ref=1 with zero ref_length rejected");
	test_direct_github_spec(&spec, "github://owner/repo", 0, NULL, 0, 0, NULL);
	spec.has_ref = 0;
	spec.ref = (String) "v1.2.3";
	spec.ref_length = 6;
	TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC,
					   "has_ref=0 with non-NULL non-zero ref rejected");

	/* Reference length and shared reference validation. */
	char ref256[257];
	test_fill_repeat(ref256, "a", 1, 256);
	test_direct_github_spec(&spec, "github://owner/repo", 1, ref256, 256, 0,
							NULL);
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC, "overlong reference rejected");
	const char *bad_refs[] = { "bad..ref",	 ".hidden",	   "trail.",
							   "trail.lock", "with space", "back\\slash",
							   "a//b",		 "colon:tag",  "tilde~" };
	for (size_t i = 0; i < sizeof(bad_refs) / sizeof(bad_refs[0]); i++) {
		test_direct_github_spec(&spec, "github://owner/repo", 1, bad_refs[i],
								test_strlen(bad_refs[i]), 0, NULL);
		TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
										   fun_package_default_ops(), NULL),
						   FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC,
						   "invalid reference rejected");
	}
	test_check(fun_dep_spec_reference_format_valid("v1.2.3", 6) == 1 &&
				   fun_dep_spec_reference_format_valid("bad..ref", 8) == 0,
			   "shared reference validator callable", "validator mismatch");

	/* Direct-struct digest validation. */
	char upper_digest[65];
	for (size_t i = 0; i < 64; i++)
		upper_digest[i] = 'A';
	test_direct_github_spec(&spec, "github://owner/repo", 0, NULL, 0, 1,
							upper_digest);
	TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC,
					   "uppercase direct digest rejected");
	char bad_digest[65];
	for (size_t i = 0; i < 64; i++)
		bad_digest[i] = 'a';
	bad_digest[10] = 'g';
	test_direct_github_spec(&spec, "github://owner/repo", 0, NULL, 0, 1,
							bad_digest);
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC, "non-hex direct digest rejected");

	/* Invalid dependency names before network/filesystem. */
	const char *invalid_names[] = {
		"",			".",	"..",  "a/b",	   "a\\b",		   "a:b",
		"bad.",		"bad ", "CON", ".fun-lib", ".fun-stage-x", ".Fun-test",
		".FUN-test"
	};
	test_set_basic_fake();
	for (size_t i = 0; i < sizeof(invalid_names) / sizeof(invalid_names[0]);
		 i++) {
		test_set_stale_result(&result);
		test_expect_github(test_install_at(&valid, invalid_names[i], &result,
										   fun_package_default_ops(), NULL),
						   FUN_PACKAGE_GITHUB_ERR_INVALID_NAME,
						   "invalid name rejected");
		test_expect_result_cleared(&result, "name failure clears result");
	}
	char name256[257];
	test_fill_repeat(name256, "a", 1, 256);
	TEST_STALE_FAILURE(test_install_at(&valid, name256, &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_INVALID_NAME,
					   "overlong name rejected");
	char bad_utf8_name[3];
	bad_utf8_name[0] = (char)0xC0;
	bad_utf8_name[1] = (char)0xAF;
	bad_utf8_name[2] = '\0';
	TEST_STALE_FAILURE(test_install_at(&valid, bad_utf8_name, &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_INVALID_NAME,
					   "invalid UTF-8 name rejected");
	test_check(g_fake.attempts == 0, "name validation made no network calls",
			   "fake transport was called");
	/* .hidden remains valid and installs. */
	test_set_basic_fake();
	test_expect_github(test_install_at(&valid, ".hidden", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, ".hidden name accepted");
	test_expect_kind("vendor/.hidden/src/s.c", TEST_PATH_REGULAR_FILE,
					 ".hidden dependency installed");

	/* Vendor slice path validation. */
	test_direct_github_spec(&spec, "github://owner/repo", 0, NULL, 0, 0, NULL);
	TEST_STALE_FAILURE(
		fun_package_install_github_at(&spec, "dep", &result, "", 0, &ops,
									  fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_INVALID_PATH, "empty vendor rejected");
	char embedded_nul[7] = { 'v', 'e', 'n', '\0', 'd', 'o', 'r' };
	TEST_STALE_FAILURE(
		fun_package_install_github_at(&spec, "dep", &result, embedded_nul, 6,
									  &ops, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_INVALID_PATH,
		"vendor with embedded NUL rejected");
	char long_vendor[4100];
	test_fill_repeat(long_vendor, "v", 1, 4096);
	TEST_STALE_FAILURE(
		fun_package_install_github_at(&spec, "dep", &result, long_vendor, 4096,
									  &ops, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_PATH_TOO_LONG, "overlong vendor rejected");
	test_group_end("GitHub validation and paths");
}

/* ─── Group: references, endpoints, metadata, transport ──────────── */

static void test_github_transport_and_references(void)
{
	test_group_begin();
	test_build_basic_gzip(0, 0, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	test_enter_case("work/gh_transport");
	char digest_hex[65];
	test_compute_digest_hex(g_gzip_buffer, g_gzip_length, digest_hex);
	FunPackageGithubResult result;
	FunPackageGithubLimits limits = fun_package_github_default_limits();

	/* Valid explicit tag: no metadata request, unencoded tag reported. */
	FunDepSpec spec;
	test_parse_github_spec("github://nebojsa-simic/fundamental@v0.2.0", &spec,
						   "parse explicit tag spec");
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "fundamental", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "explicit tag installs");
	test_check(
		g_fake.metadata_calls == 0 &&
			test_streq(g_fake.archive_host, "codeload.github.com") &&
			test_streq(g_fake.archive_path,
					   "/nebojsa-simic/fundamental/tar.gz/refs/tags/v0.2.0"),
		"explicit tag archive endpoint", g_fake.archive_path);
	test_check(test_streq(result.resolved_tag, "v0.2.0"),
			   "explicit tag reported", result.resolved_tag);
	test_expect_version_file("vendor/fundamental/VERSION", "v0.2.0", 6,
							 "explicit tag writes VERSION");
	test_expect_archive_digest(
		&result, digest_hex, "success without supplied digest reports digest");

	/* Absent reference resolves latest via API and reports tag. */
	test_parse_github_spec("github://owner/repo", &spec, "parse absent ref");
	test_set_basic_fake();
	const char *latest_json = "{\"tag_name\":\"v0.2.0\"}";
	g_fake.metadata_body = latest_json;
	g_fake.metadata_length = test_strlen(latest_json);
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "absent ref installs latest");
	test_check(g_fake.metadata_calls == 1 &&
				   test_streq(g_fake.metadata_host, "api.github.com") &&
				   test_streq(g_fake.metadata_path,
							  "/repos/owner/repo/releases/latest"),
			   "latest metadata endpoint", g_fake.metadata_path);
	test_check(test_streq(g_fake.archive_path,
						  "/owner/repo/tar.gz/refs/tags/v0.2.0"),
			   "latest archive uses resolved tag", g_fake.archive_path);
	test_check(test_streq(result.resolved_tag, "v0.2.0"),
			   "latest resolved tag reported", result.resolved_tag);
	test_expect_version_file("vendor/dep/VERSION", "v0.2.0", 6,
							 "absent ref writes resolved tag VERSION");
	test_expect_archive_digest(&result, digest_hex,
							   "latest resolution reports archive digest");

	/* Literal latest behaves like absent ref. */
	test_parse_github_spec("github://owner/repo@latest", &spec,
						   "parse latest ref");
	test_set_basic_fake();
	g_fake.metadata_body = latest_json;
	g_fake.metadata_length = test_strlen(latest_json);
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "@latest installs latest");
	test_check(g_fake.metadata_calls == 1 &&
				   test_streq(g_fake.metadata_path,
							  "/repos/owner/repo/releases/latest"),
			   "@latest metadata endpoint", g_fake.metadata_path);
	test_check(test_streq(result.resolved_tag, "v0.2.0"),
			   "@latest resolved tag reported", result.resolved_tag);
	test_expect_version_file("vendor/dep/VERSION", "v0.2.0", 6,
							 "latest ref writes resolved tag VERSION");

	/* Tag with slash preserved. */
	test_parse_github_spec("github://owner/repo@release/1.2", &spec,
						   "parse slash tag");
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "slash tag installs");
	test_check(test_streq(g_fake.archive_path,
						  "/owner/repo/tar.gz/refs/tags/release/1.2"),
			   "slash tag path preserved", g_fake.archive_path);
	test_check(test_streq(result.resolved_tag, "release/1.2"),
			   "slash tag reported", result.resolved_tag);
	test_expect_version_file("vendor/dep/VERSION", "release/1.2", 11,
							 "slash tag writes VERSION");

	/* Commit hash: uppercase normalized in path, no metadata, empty tag. */
	const char *upper_commit = "CF640C350E5692DDD0B244B204B7D1D5FF850ED1";
	const char *lower_commit = "cf640c350e5692ddd0b244b204b7d1d5ff850ed1";
	char commit_spec_text[128];
	test_copy(commit_spec_text, "github://nebojsa-simic/fundamental-cli@");
	test_append(commit_spec_text, upper_commit);
	test_parse_github_spec(commit_spec_text, &spec, "parse commit spec");
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "uppercase commit installs");
	char expected_commit_path[256];
	test_copy(expected_commit_path, "/nebojsa-simic/fundamental-cli/tar.gz/");
	test_append(expected_commit_path, lower_commit);
	test_check(g_fake.metadata_calls == 0 &&
				   test_streq(g_fake.archive_path, expected_commit_path),
			   "commit path normalized lowercase", g_fake.archive_path);
	test_check(result.resolved_tag[0] == '\0', "commit resolved tag empty",
			   result.resolved_tag);
	test_expect_version_file("vendor/dep/VERSION", lower_commit, 40,
							 "commit writes lowercase commit VERSION");
	test_expect_archive_digest(&result, digest_hex,
							   "commit archive reports empty tag and digest");
	test_copy(commit_spec_text, "github://owner/repo@");
	test_append(commit_spec_text, lower_commit);
	test_parse_github_spec(commit_spec_text, &spec, "parse lowercase commit");
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "lowercase commit installs");
	test_check(
		test_streq(
			g_fake.archive_path,
			"/owner/repo/tar.gz/cf640c350e5692ddd0b244b204b7d1d5ff850ed1"),
		"lowercase commit path", g_fake.archive_path);

	/* 40-character non-hex reference is a tag, not a commit. */
	char nonhex_ref[41];
	test_fill_repeat(nonhex_ref, "z", 1, 40);
	test_direct_github_spec(&spec, "github://owner/repo", 1, nonhex_ref, 40, 0,
							NULL);
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "nonhex", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "non-hex 40-char ref installs");
	char expected_nonhex_path[256];
	test_copy(expected_nonhex_path, "/owner/repo/tar.gz/refs/tags/");
	test_append(expected_nonhex_path, nonhex_ref);
	test_check(g_fake.metadata_calls == 0 &&
				   test_streq(g_fake.archive_path, expected_nonhex_path),
			   "non-hex 40-char ref treated as tag", g_fake.archive_path);
	test_check(test_streq(result.resolved_tag, nonhex_ref),
			   "non-hex 40-char tag reported", result.resolved_tag);

	/* 255-byte reference boundary accepted. */
	char ref255[256];
	test_fill_repeat(ref255, "a", 1, 255);
	test_direct_github_spec(&spec, "github://owner/repo", 1, ref255, 255, 0,
							NULL);
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "refbound", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "255-byte ref accepted");
	char expected_ref_path[512];
	test_copy(expected_ref_path, "/owner/repo/tar.gz/refs/tags/");
	test_append(expected_ref_path, ref255);
	test_check(test_streq(g_fake.archive_path, expected_ref_path),
			   "255-byte ref archive path", g_fake.archive_path);
	test_check(test_streq(result.resolved_tag, ref255), "255-byte ref reported",
			   result.resolved_tag);
	test_expect_version_file("vendor/refbound/VERSION", ref255, 255,
							 "255-byte tag writes exact 256-byte VERSION");

	/* 255-byte owner and repo boundary accepted. */
	char owner255[256];
	char repo255[256];
	test_fill_repeat(owner255, "o", 1, 255);
	test_fill_repeat(repo255, "r", 1, 255);
	char slug_source[550];
	test_copy(slug_source, "github://");
	test_append(slug_source, owner255);
	test_append(slug_source, "/");
	test_append(slug_source, repo255);
	test_direct_github_spec(&spec, slug_source, 1, "v1", 2, 0, NULL);
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "slugbound", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK,
					   "255-byte owner and repo accepted");
	char expected_slug_path[700];
	test_copy(expected_slug_path, "/");
	test_append(expected_slug_path, owner255);
	test_append(expected_slug_path, "/");
	test_append(expected_slug_path, repo255);
	test_append(expected_slug_path, "/tar.gz/refs/tags/v1");
	test_check(test_streq(g_fake.archive_path, expected_slug_path),
			   "255-byte owner/repo archive path", g_fake.archive_path);

	/* Tag percent-encoding with resolved tag unencoded. */
	const char *reserved_tag = "v1%2#x\"y";
	test_direct_github_spec(&spec, "github://owner/repo", 1, reserved_tag,
							test_strlen(reserved_tag), 0, NULL);
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "reserved tag installs");
	test_check(test_streq(g_fake.archive_path,
						  "/owner/repo/tar.gz/refs/tags/v1%252%23x%22y"),
			   "reserved tag bytes encoded", g_fake.archive_path);
	test_check(test_streq(result.resolved_tag, reserved_tag),
			   "reserved tag reported unencoded", result.resolved_tag);
	test_expect_version_file("vendor/dep/VERSION", reserved_tag,
							 test_strlen(reserved_tag),
							 "reserved tag bytes written verbatim to VERSION");
	const char *utf8_tag = "caf\xC3\xA9/v1";
	test_direct_github_spec(&spec, "github://owner/repo", 1, utf8_tag,
							test_strlen(utf8_tag), 0, NULL);
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "UTF-8 tag installs");
	test_check(test_streq(g_fake.archive_path,
						  "/owner/repo/tar.gz/refs/tags/caf%C3%A9/v1"),
			   "UTF-8 tag bytes percent-encoded", g_fake.archive_path);
	test_check(test_streq(result.resolved_tag, utf8_tag),
			   "UTF-8 tag reported unencoded", result.resolved_tag);
	test_expect_version_file("vendor/dep/VERSION", utf8_tag,
							 test_strlen(utf8_tag),
							 "UTF-8 tag bytes written verbatim to VERSION");

	/* Metadata failures: status, query, missing, wrong type, empty, long,
	 * raw escape, invalid reference. */
	static const char *metadata_failures[] = {
		"{\"tag_name\":\"v1",
		"{\"name\":\"x\"}",
		"{\"tag_name\":123}",
		"{\"tag_name\":}",
		"{\"tag_name\":\"\"}",
		"{\"tag_name\":\"v1.0\\\"rc\\\"\\u002d1\"}",
		"{\"tag_name\":\"bad..tag\"}",
		"{\"tag_name\":\"bad tag\"}",
	};
	test_parse_github_spec("github://owner/repo", &spec, "parse absent ref");
	for (size_t i = 0;
		 i < sizeof(metadata_failures) / sizeof(metadata_failures[0]); i++) {
		test_set_basic_fake();
		g_fake.metadata_body = metadata_failures[i];
		g_fake.metadata_length = test_strlen(metadata_failures[i]);
		TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
										   fun_package_default_ops(), NULL),
						   FUN_PACKAGE_GITHUB_ERR_RELEASE_METADATA,
						   "metadata failure rejected");
		test_check(g_fake.metadata_calls == 1 && g_fake.archive_calls == 0,
				   "metadata failure requests no archive", "archive requested");
	}
	char long_tag_json[320];
	test_copy(long_tag_json, "{\"tag_name\":\"");
	char tag256[257];
	test_fill_repeat(tag256, "v", 1, 256);
	test_append(long_tag_json, tag256);
	test_append(long_tag_json, "\"}");
	test_set_basic_fake();
	g_fake.metadata_body = long_tag_json;
	g_fake.metadata_length = test_strlen(long_tag_json);
	TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_RELEASE_METADATA,
					   "overlong metadata tag rejected");
	test_check(g_fake.archive_calls == 0, "overlong tag requests no archive",
			   "archive requested");

	/* Metadata 404. */
	test_set_basic_fake();
	g_fake.metadata_status = 404;
	test_set_stale_result(&result);
	test_expect_github(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_RELEASE_METADATA, "metadata 404 rejected");
	test_check(g_fake.metadata_calls == 1 && g_fake.archive_calls == 0,
			   "metadata 404 requests no archive", "archive requested");
	test_expect_result_cleared(&result, "resolution failure clears result");

	/* Retries: transient failures retried, exact bound, no retry on 404. */
	test_parse_github_spec(commit_spec_text, &spec, "parse commit spec");
	test_set_basic_fake();
	g_fake.network_failures = 2;
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "transient failure retried");
	test_check(g_fake.attempts == 3, "retry success after three attempts",
			   "unexpected attempt count");
	test_set_basic_fake();
	g_fake.network_failures = 100;
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_NETWORK, "retry exhaustion fails network");
	test_check(g_fake.attempts == FUN_PACKAGE_GITHUB_MAX_ATTEMPTS,
			   "retry exhaustion stops at six attempts", "wrong attempt count");
	test_set_basic_fake();
	g_fake.archive_status = 404;
	g_fake.archive_length = 0;
	g_fake.archive_body = NULL;
	TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_DOWNLOAD, "archive 404 fails");
	test_check(g_fake.attempts == 1, "non-200 archive response not retried",
			   "unexpected attempt count");

	/* Metadata fetch cap boundary via injected limits. */
	test_parse_github_spec("github://owner/repo", &spec, "parse absent ref");
	size_t metadata_len = test_strlen(latest_json);
	test_set_basic_fake();
	g_fake.metadata_body = latest_json;
	g_fake.metadata_length = metadata_len;
	FunPackageGithubLimits meta_limits = limits;
	meta_limits.metadata_max_bytes = metadata_len;
	test_expect_github(test_install_at(&spec, "metacap", &result,
									   fun_package_default_ops(), &meta_limits),
					   FUN_PACKAGE_GITHUB_OK, "metadata exact cap accepted");
	test_expect_file_equals("vendor/metacap/src/s.c", "src",
							"metadata cap install extracted tree");
	test_set_basic_fake();
	g_fake.metadata_body = latest_json;
	g_fake.metadata_length = metadata_len;
	meta_limits.metadata_max_bytes = metadata_len - 1;
	TEST_STALE_FAILURE(test_install_at(&spec, "metacap", &result,
									   fun_package_default_ops(), &meta_limits),
					   FUN_PACKAGE_GITHUB_ERR_RELEASE_METADATA,
					   "metadata over cap rejected");
	test_check(g_fake.metadata_calls == 1 && g_fake.archive_calls == 0,
			   "metadata over cap requests no archive", "archive requested");
	test_expect_file_equals("vendor/metacap/src/s.c", "src",
							"metadata over cap leaves vendor untouched");
	test_expect_no_dot_fun_entries(
		"metadata over cap leaves no staging or backup");

	/* Out-of-memory transport error propagates immediately. */
	test_set_basic_fake();
	g_fake.immediate_error = FUN_PACKAGE_GITHUB_ERR_OUT_OF_MEMORY;
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_OUT_OF_MEMORY, "transport OOM propagated");
	test_check(g_fake.attempts == 1, "OOM not retried", "attempt count");
	test_group_end("GitHub references, endpoints, metadata, transport");
}

/* ─── Group: digest, caps, bounded decompression ─────────────────── */

static void test_github_digest_and_decompression(void)
{
	test_group_begin();
	test_build_basic_gzip(0, 0, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	test_enter_case("work/gh_digest");
	FunPackageGithubResult result;
	FunPackageGithubLimits limits = fun_package_github_default_limits();
	char digest_hex[65];
	test_compute_digest_hex(g_gzip_buffer, g_gzip_length, digest_hex);

	FunDepSpec spec;
	test_direct_github_spec(&spec, "github://owner/repo", 1, "v1.0.0", 6, 1,
							digest_hex);
	test_set_basic_fake();
	FunPackageGithubLimits small = limits;
	small.compressed_max_bytes = g_gzip_length;
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), &small),
					   FUN_PACKAGE_GITHUB_OK,
					   "matching digest installs at exact compressed cap");
	test_expect_kind("vendor/dep/src/s.c", TEST_PATH_REGULAR_FILE,
					 "digest install extracted source");
	test_expect_kind("vendor/dep/src/link", TEST_PATH_MISSING,
					 "symlink entry skipped");
	test_expect_kind("vendor/dep/src/weird", TEST_PATH_MISSING,
					 "special entry skipped");
	test_expect_kind("vendor/dep/docs", TEST_PATH_MISSING,
					 "unselected directory ignored");
	test_expect_kind("vendor/dep/README.md", TEST_PATH_MISSING,
					 "unselected root file ignored");
	test_expect_file_equals("vendor/dep/include/h.h", "head",
							"include file content");
	test_expect_file_equals("vendor/dep/arch/x.c", "arch", "arch file content");
	test_expect_no_dot_fun_entries("no staging or backup entries remain");

	/* Parsed uppercase digest is normalized by the parser and installs. */
	char upper_digest_hex[65];
	for (size_t i = 0; i < 64; i++) {
		char c = digest_hex[i];
		upper_digest_hex[i] = (c >= 'a' && c <= 'f') ? (char)(c - 'a' + 'A') :
													   c;
	}
	upper_digest_hex[64] = '\0';
	char parsed_digest_spec[256];
	test_copy(parsed_digest_spec, "github://owner/repo@v1.0.0#sha256=");
	test_append(parsed_digest_spec, upper_digest_hex);
	FunDepSpec parsed_spec;
	test_parse_github_spec(parsed_digest_spec, &parsed_spec,
						   "parse uppercase digest spec");
	test_check(parsed_spec.has_digest == 1 &&
				   test_bytes_equal(parsed_spec.digest, digest_hex, 64),
			   "parser normalizes uppercase digest to lowercase", "");
	test_set_basic_fake();
	test_expect_github(test_install_at(&parsed_spec, "parsed_digest", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK,
					   "parsed uppercase digest installs");
	test_expect_archive_digest(&result, digest_hex,
							   "uppercase supplied digest reports lowercase");
	test_expect_file_equals("vendor/parsed_digest/src/s.c", "src",
							"parsed digest install extracted tree");

	/* Compressed cap before digest: exact-1 truncated, wrong digest. */
	char wrong_digest[65];
	for (size_t i = 0; i < 64; i++)
		wrong_digest[i] = digest_hex[i] == '0' ? '1' : '0';
	test_direct_github_spec(&spec, "github://owner/repo", 1, "v1.0.0", 6, 1,
							wrong_digest);
	test_set_basic_fake();
	small.compressed_max_bytes = g_gzip_length - 1;
	TEST_STALE_FAILURE(test_install_at(&spec, "capcheck", &result,
									   fun_package_default_ops(), &small),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_TOO_LARGE,
					   "compressed cap checked before digest");
	test_expect_kind("vendor/capcheck", TEST_PATH_MISSING,
					 "compressed cap failure creates no destination");

	/* Digest mismatch before invalid archive and before staging. */
	test_write_nested("vendor/mismatch/old.txt", "oldtree");
	test_set_basic_fake();
	const unsigned char not_gzip[] = { 1, 2, 3, 4, 5, 6, 7, 8 };
	g_fake.archive_body = not_gzip;
	g_fake.archive_length = sizeof(not_gzip);
	test_set_stale_result(&result);
	test_expect_github(test_install_at(&spec, "mismatch", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH,
					   "digest mismatch before archive parsing");
	test_check(g_fake.archive_calls == 1, "archive requested once",
			   "bad call count");
	test_expect_result_cleared(&result, "verification failure clears result");
	test_expect_file_equals("vendor/mismatch/old.txt", "oldtree",
							"existing destination preserved on mismatch");
	test_expect_kind("vendor/mismatch/src/s.c", TEST_PATH_MISSING,
					 "digest mismatch extracts nothing");
	test_expect_no_dot_fun_entries("digest mismatch creates no staging");
	FunPackageGithubLimits digest_before_cap = small;
	digest_before_cap.compressed_max_bytes = g_gzip_length;
	digest_before_cap.decompressed_max_bytes = 16;
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "mismatch", &result,
									   fun_package_default_ops(),
									   &digest_before_cap),
					   FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH,
					   "digest mismatch checked before decompressed cap");
	test_expect_file_equals("vendor/mismatch/old.txt", "oldtree",
							"digest-before-cap preserves destination");
	test_expect_kind("vendor/mismatch/src/s.c", TEST_PATH_MISSING,
					 "digest-before-cap extracts nothing");

	/* Absent digest skips verification. */
	test_direct_github_spec(&spec, "github://owner/repo", 1, "v1.0.0", 6, 0,
							NULL);
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "dep2", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "absent digest installs");

	/* Gzip errors: raw invalid, bad magic, corrupt CRC, truncated. */
	test_set_basic_fake();
	g_fake.archive_body = not_gzip;
	g_fake.archive_length = sizeof(not_gzip);
	TEST_STALE_FAILURE(test_install_at(&spec, "bad1", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID,
					   "non-gzip archive rejected");
	unsigned char bad_magic[64];
	for (size_t i = 0; i < sizeof(bad_magic); i++)
		bad_magic[i] = 0x11;
	test_set_basic_fake();
	g_fake.archive_body = bad_magic;
	g_fake.archive_length = sizeof(bad_magic);
	TEST_STALE_FAILURE(test_install_at(&spec, "bad2", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID,
					   "bad gzip magic rejected");
	test_build_basic_gzip(0, 0, 1, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	test_set_basic_fake();
	TEST_STALE_FAILURE(test_install_at(&spec, "bad3", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID,
					   "gzip CRC mismatch rejected");
	test_build_basic_gzip(0, 0, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	unsigned char truncated_gzip[131072];
	size_t truncated_length = g_gzip_length - 8;
	for (size_t i = 0; i < truncated_length; i++)
		truncated_gzip[i] = g_gzip_buffer[i];
	for (size_t i = 0; i < 4; i++)
		truncated_gzip[truncated_length++] = 0;
	test_set_basic_fake();
	g_fake.archive_body = truncated_gzip;
	g_fake.archive_length = truncated_length;
	TEST_STALE_FAILURE(test_install_at(&spec, "bad4", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID,
					   "truncated gzip rejected");

	/* Forged and genuine decompressed caps. */
	test_build_basic_gzip(0, 0, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	FunPackageGithubLimits dlimits = limits;
	/* Genuine over-cap (true ISIZE above cap). */
	dlimits.decompressed_max_bytes = g_tar_length - 1;
	test_set_basic_fake();
	test_set_stale_result(&result);
	test_expect_github(test_install_at(&spec, "over1", &result,
									   fun_package_default_ops(), &dlimits),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_TOO_LARGE,
					   "genuine decompressed over-cap rejected");
	test_expect_result_cleared(&result, "decompression failure clears result");
	test_expect_kind("vendor/over1", TEST_PATH_MISSING,
					 "over-cap creates no destination");
	/* Hinted ISIZE above cap with actual output under cap. */
	test_build_basic_gzip(1, 100000u, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	dlimits.decompressed_max_bytes = g_tar_length + 128;
	test_set_basic_fake();
	TEST_STALE_FAILURE(test_install_at(&spec, "over2", &result,
									   fun_package_default_ops(), &dlimits),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_TOO_LARGE,
					   "hinted ISIZE above cap rejected");
	/* Forged small ISIZE with actual output over cap. */
	test_build_basic_gzip(1, 16u, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	dlimits.decompressed_max_bytes = g_tar_length - 1;
	test_set_basic_fake();
	TEST_STALE_FAILURE(test_install_at(&spec, "over3", &result,
									   fun_package_default_ops(), &dlimits),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_TOO_LARGE,
					   "forged small ISIZE actual over-cap rejected");
	/* Forged ISIZE within cap, actual under cap -> ARCHIVE_INVALID. */
	test_build_basic_gzip(1, 100u, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	dlimits.decompressed_max_bytes = g_tar_length + 256;
	test_set_basic_fake();
	TEST_STALE_FAILURE(test_install_at(&spec, "bad5", &result,
									   fun_package_default_ops(), &dlimits),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID,
					   "forged small ISIZE under cap fails invalid");
	test_expect_kind("vendor/bad5", TEST_PATH_MISSING,
					 "forged ISIZE creates no destination");
	test_build_basic_gzip(1, (uint32_t)g_tar_length + 128u, 0, 0,
						  g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	test_set_basic_fake();
	TEST_STALE_FAILURE(test_install_at(&spec, "bad6", &result,
									   fun_package_default_ops(), &dlimits),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID,
					   "forged large ISIZE under cap fails invalid");

	/* Valid gzip but malformed tar. */
	const unsigned char not_tar[] = "not a tar archive payload";
	test_build_basic_gzip(0, 0, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	unsigned char tar_bad_gzip[8192];
	size_t tar_bad_len = test_gzip_store(not_tar, sizeof(not_tar) - 1,
										 tar_bad_gzip, sizeof(tar_bad_gzip), 0,
										 0, 0, 0);
	test_write_nested("vendor/bad7/old.txt", "oldtree");
	test_set_basic_fake();
	g_fake.archive_body = tar_bad_gzip;
	g_fake.archive_length = tar_bad_len;
	TEST_STALE_FAILURE(test_install_at(&spec, "bad7", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID,
					   "malformed tar rejected");
	test_expect_file_equals("vendor/bad7/old.txt", "oldtree",
							"malformed tar preserves existing destination");
	test_expect_kind("vendor/bad7/src/s.c", TEST_PATH_MISSING,
					 "malformed tar extracts nothing");
	test_expect_no_dot_fun_entries("malformed tar creates no staging");
	test_group_end("GitHub digest, caps, bounded decompression");
}

/* ─── Group: extraction, staging, rollback, manifest ─────────────── */

static int g_fail_stage_to_dest = 0;
static int g_fail_backup_to_dest = 0;

static int test_path_contains(const char *path, size_t length,
							  const char *needle)
{
	size_t needle_length = test_strlen(needle);
	if (needle_length > length)
		return 0;
	for (size_t i = 0; i + needle_length <= length; i++) {
		if (test_bytes_equal(path + i, needle, needle_length))
			return 1;
	}
	return 0;
}

static FunPackageCopyError test_rename_path(const char *from,
											size_t from_length, const char *to,
											size_t to_length)
{
	if (g_fail_stage_to_dest &&
		test_path_contains(from, from_length, ".fun-stage-") &&
		test_slice_equals(to, to_length, "vendor/dep"))
		return FUN_PACKAGE_COPY_ERR_IO;
	if (g_fail_backup_to_dest &&
		test_path_contains(from, from_length, ".fun-backup-") &&
		test_slice_equals(to, to_length, "vendor/dep"))
		return FUN_PACKAGE_COPY_ERR_IO;
	return fun_package_default_ops()->rename_path(from, from_length, to,
												  to_length);
}

static FunPackageCopyError test_fail_write_marker(const char *path,
												  size_t path_length,
												  const char *bytes,
												  size_t bytes_length)
{
	(void)path;
	(void)path_length;
	(void)bytes;
	(void)bytes_length;
	return FUN_PACKAGE_COPY_ERR_IO;
}

static void test_github_extraction_and_staging(void)
{
	test_group_begin();
	test_build_basic_gzip(0, 0, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	test_enter_case("work/gh_extract");
	FunDepSpec spec;
	test_parse_github_spec("github://owner/repo@v1.0.0", &spec,
						   "parse tag spec");
	FunPackageGithubResult result;

	/* New destination success and resolved tag. */
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "new destination install");
	test_check(test_streq(result.resolved_tag, "v1.0.0"),
			   "success reports resolved tag", result.resolved_tag);
	test_expect_file_equals("vendor/dep/src/s.c", "src", "source extracted");
	test_expect_version_file("vendor/dep/VERSION", "v1.0.0", 6,
							 "new destination writes tag VERSION");
	test_expect_kind("vendor/dep/src/link", TEST_PATH_MISSING,
					 "symlink skipped in new install");
	test_expect_kind("vendor/dep/docs", TEST_PATH_MISSING,
					 "unselected docs skipped");
	test_expect_no_dot_fun_entries("new install leaves no staging/backup");

	/* Replace existing destination. */
	test_write_text("vendor/dep/old.txt", "old");
	test_write_text("vendor/dep/VERSION", "v0.0.9\n");
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "replace existing destination");
	test_expect_kind("vendor/dep/old.txt", TEST_PATH_MISSING,
					 "old unique file removed");
	test_expect_file_equals("vendor/dep/src/s.c", "src",
							"replacement source present");
	test_expect_version_file("vendor/dep/VERSION", "v1.0.0", 6,
							 "replacement updates VERSION with tree");
	test_expect_no_dot_fun_entries("replace leaves no staging/backup");

	/* Failure preserves existing destination and manifest. */
	const char *manifest = "[dependencies]\ndep = local\n";
	test_write_text("fun.ini", manifest);
	test_write_text("vendor/dep/old.txt", "keep");
	test_write_text("vendor/dep/VERSION", "oldver\n");
	test_set_basic_fake();
	g_fake.archive_status = 500;
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_DOWNLOAD,
					   "download failure preserves destination");
	test_expect_file_equals("vendor/dep/old.txt", "keep",
							"old file intact after download failure");
	test_expect_file_equals("vendor/dep/VERSION", "oldver\n",
							"old VERSION intact after download failure");
	test_expect_file_equals("fun.ini", manifest,
							"manifest preserved on failure");
	test_expect_no_dot_fun_entries("download failure leaves no staging");

	/* Selected-prefix traversal fails invalid and removes staging. */
	const FixtureEntry traversal_selected[] = {
		{ "top/src/good.c", "good", 4, '0' },
		{ "top/src/../../evil", "evil", 4, '0' },
	};
	test_build_basic_gzip(0, 0, 0, 0, traversal_selected, 2);
	test_set_basic_fake();
	test_set_stale_result(&result);
	test_expect_github(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID, "selected traversal rejected");
	test_expect_result_cleared(&result, "extraction failure clears result");
	test_expect_file_equals("vendor/dep/old.txt", "keep",
							"old destination intact after traversal failure");
	test_expect_kind("vendor/evil", TEST_PATH_MISSING,
					 "traversal writes nothing outside staging");
	test_expect_no_dot_fun_entries("traversal failure cleans staging");

	/* Traversal outside selected prefixes is ignored. */
	const FixtureEntry traversal_outside[] = {
		{ "top/../evil", "evil", 4, '0' },
		{ "top/src/good.c", "good", 4, '0' },
	};
	test_build_basic_gzip(0, 0, 0, 0, traversal_outside, 2);
	test_set_basic_fake();
	test_expect_github(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_OK, "outside-prefix traversal ignored");
	test_expect_kind("vendor/dep/old.txt", TEST_PATH_MISSING,
					 "successful replace removes old file");
	test_expect_file_equals("vendor/dep/src/good.c", "good",
							"selected entry extracted with traversal fixture");
	test_expect_kind("vendor/evil", TEST_PATH_MISSING,
					 "outside traversal wrote nothing");
	test_expect_file_equals("fun.ini", manifest,
							"manifest untouched on success");

	/* Destination invalid kind creates no staging. */
	test_enter_case("work/gh_invalid_dest");
	test_build_basic_gzip(0, 0, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	test_write_text("vendor", "not a directory");
	test_set_basic_fake();
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, fun_package_default_ops(), NULL),
		FUN_PACKAGE_GITHUB_ERR_INVALID_DESTINATION, "vendor as file rejected");
	test_expect_file_equals("vendor", "not a directory",
							"vendor file untouched");
	test_enter_case("work/gh_invalid_dest2");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "make vendor", "mkdir failed");
	test_write_text("vendor/dep", "file destination");
	test_set_basic_fake();
	TEST_STALE_FAILURE(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_INVALID_DESTINATION,
					   "destination as file rejected");
	test_expect_file_equals("vendor/dep", "file destination",
							"destination file untouched");

	/* Controlled swap failure with rollback success. */
	test_enter_case("work/gh_swap_fail");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK,
			   "make existing destination", "mkdir failed");
	test_write_text("vendor/dep/old.txt", "oldtree");
	FunPackageOps custom_ops = *fun_package_default_ops();
	custom_ops.rename_path = test_rename_path;
	g_fail_stage_to_dest = 1;
	g_fail_backup_to_dest = 0;
	test_set_basic_fake();
	test_set_stale_result(&result);
	test_expect_github(test_install_at(&spec, "dep", &result, &custom_ops,
									   NULL),
					   FUN_PACKAGE_GITHUB_ERR_IO, "swap failure returns IO");
	test_expect_result_cleared(&result, "swap failure clears result");
	g_fail_stage_to_dest = 0;
	test_expect_file_equals("vendor/dep/old.txt", "oldtree",
							"rollback restores old destination");
	test_expect_no_dot_fun_entries("swap rollback cleans staging/backup");

	/* Rollback failure preserves recognizable backup and staging cleanup. */
	test_enter_case("work/gh_rollback_fail");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK,
			   "make existing destination", "mkdir failed");
	test_write_text("vendor/dep/old.txt", "oldtree");
	g_fail_stage_to_dest = 1;
	g_fail_backup_to_dest = 1;
	test_set_basic_fake();
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, &custom_ops, NULL),
		FUN_PACKAGE_GITHUB_ERR_ROLLBACK_FAILED, "rollback failure reported");
	g_fail_stage_to_dest = 0;
	g_fail_backup_to_dest = 0;
	test_expect_kind("vendor/dep", TEST_PATH_MISSING,
					 "failed rollback leaves destination absent");
	char hash_hex[17];
	fun_package_name_hash_hex("dep", 3, hash_hex);
	hash_hex[16] = '\0';
	char backup_path[160];
	test_copy(backup_path, "vendor/.fun-backup-");
	test_append(backup_path, hash_hex);
	test_append(backup_path, "-0/old.txt");
	test_expect_file_equals(backup_path, "oldtree",
							"backup preserves old tree");
	int stage_found = 0;
	test_platform_dir_has_prefix("vendor", ".fun-stage-", &stage_found);
	test_check(!stage_found, "rollback failure attempts staging cleanup",
			   "staging remains");

	/* Vendor created cleanup on extract failure, manifest creation check. */
	test_enter_case("work/gh_vendor_created");
	test_build_basic_gzip(0, 0, 0, 0, traversal_selected, 2);
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "newdep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID,
					   "extraction failure for new vendor");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "created empty vendor cleaned up on failure");
	test_expect_kind("fun.ini", TEST_PATH_MISSING,
					 "failure does not create manifest");
	test_build_basic_gzip(0, 0, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	test_set_basic_fake();
	test_expect_github(test_install_at(&spec, "newdep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_OK, "success without manifest");
	test_expect_kind("fun.ini", TEST_PATH_MISSING,
					 "success does not create manifest");
	test_expect_version_file("vendor/newdep/VERSION", "v1.0.0", 6,
							 "new install writes VERSION");

	/* VERSION write failure preserves old tree and cleans staging. */
	test_enter_case("work/gh_version_write_fail");
	test_check(test_platform_make_dirs("vendor/dep") == TEST_STATUS_OK,
			   "make existing destination for VERSION failure", "mkdir failed");
	test_write_text("vendor/dep/old.txt", "oldtree");
	test_write_text("vendor/dep/VERSION", "oldver\n");
	FunPackageOps version_fail_ops = *fun_package_default_ops();
	version_fail_ops.write_marker_file = test_fail_write_marker;
	test_set_basic_fake();
	TEST_STALE_FAILURE(
		test_install_at(&spec, "dep", &result, &version_fail_ops, NULL),
		FUN_PACKAGE_GITHUB_ERR_IO, "VERSION write failure returns IO");
	test_expect_file_equals("vendor/dep/old.txt", "oldtree",
							"VERSION failure preserves old tree");
	test_expect_file_equals("vendor/dep/VERSION", "oldver\n",
							"VERSION failure preserves old VERSION");
	test_expect_no_dot_fun_entries("VERSION failure cleans staging");
	test_enter_case("work/gh_version_write_fail_new");
	test_set_basic_fake();
	test_expect_github(
		test_install_at(&spec, "newdep", &result, &version_fail_ops, NULL),
		FUN_PACKAGE_GITHUB_ERR_IO, "VERSION write failure for new destination");
	test_expect_kind("vendor", TEST_PATH_MISSING,
					 "VERSION failure creates no new vendor tree");

	/* Result tag cleared on failures at different stages. */
	test_enter_case("work/gh_clear_result");
	test_build_basic_gzip(0, 0, 0, 0, g_basic_entries,
						  sizeof(g_basic_entries) / sizeof(g_basic_entries[0]));
	test_set_basic_fake();
	g_fake.archive_status = 404;
	test_set_stale_result(&result);
	test_expect_github(test_install_at(&spec, "dep", &result,
									   fun_package_default_ops(), NULL),
					   FUN_PACKAGE_GITHUB_ERR_DOWNLOAD, "download fail");
	test_expect_result_cleared(&result, "download failure clears result");
	test_group_end("GitHub extraction, staging, rollback, manifest");
}

/* ─── Generator helpers and tests ────────────────────────────────── */

static void test_generator_write_config(const char *name, const char *cpu)
{
	test_check(test_platform_set_config_env(name, cpu) == TEST_STATUS_OK,
			   "set generator config environment", "config env failed");
}

static void test_generator_remove_config(void)
{
	test_platform_clear_config_env();
}

static void test_make_parent_dirs(const char *path)
{
	char dir[2048];
	size_t length = test_strlen(path);
	size_t last = 0;
	int found = 0;
	for (size_t i = 0; i < length; i++) {
		if (path[i] == '/') {
			last = i;
			found = 1;
		}
	}
	if (!found || last == 0)
		return;
	for (size_t i = 0; i < last; i++)
		dir[i] = path[i];
	dir[last] = '\0';
	test_check(test_platform_make_dirs(dir) == TEST_STATUS_OK,
			   "make parent dirs", dir);
}

static void test_write_nested(const char *path, const char *text)
{
	test_make_parent_dirs(path);
	test_write_text(path, text);
}

static int test_read_generated_script(char *buffer, size_t capacity)
{
	const char *script = build_platform_get_script();
	size_t length = 0;
	TestStatus status =
		test_platform_read_file(script, buffer, capacity, &length);
	return status == TEST_STATUS_OK;
}

static int test_generated_script_exists(void)
{
	TestPathKind kind = TEST_PATH_MISSING;
	TestStatus status =
		test_platform_path_kind(build_platform_get_script(), &kind);
	return status == TEST_STATUS_OK && kind == TEST_PATH_REGULAR_FILE;
}

static TestCreateResult test_create_vendor_link(const char *link_path,
												const char *target)
{
	TestCapability junction =
		test_platform_capability(TEST_CAP_JUNCTION_CREATE);
	if (junction.applicable && junction.available)
		return test_platform_create_junction(link_path, target);
	TestCapability symlink = test_platform_capability(TEST_CAP_SYMLINK_CREATE);
	if (symlink.applicable && symlink.available)
		return test_platform_create_dir_symlink(link_path, target);
	TestCreateResult result;
	result.status = TEST_STATUS_SKIP;
	return result;
}

static const FunPackageOps *g_custom_ops_base;
static FunPackageOps g_custom_ops;
static int g_fail_entry_vendor;
static int g_fail_list_vendor;

static FunPackageCopyError test_fail_entry_kind(const char *path, size_t length,
												FunPackageEntryKind *out)
{
	if (g_fail_entry_vendor && test_slice_equals(path, length, "vendor"))
		return FUN_PACKAGE_COPY_ERR_IO;
	return g_custom_ops_base->entry_kind(path, length, out);
}

static FunPackageCopyError
test_fail_list_directory(const char *path, size_t length,
						 FunPackageListCallback callback, void *context)
{
	if (g_fail_list_vendor && test_slice_equals(path, length, "vendor"))
		return FUN_PACKAGE_COPY_ERR_IO;
	return g_custom_ops_base->list_directory(path, length, callback, context);
}

static int g_emit_long_vendor_name;
static FunPackageCopyError
test_long_vendor_list_directory(const char *path, size_t length,
								FunPackageListCallback callback, void *context)
{
	if (g_emit_long_vendor_name && test_slice_equals(path, length, "vendor")) {
		char long_name[2048];
		for (size_t i = 0; i < 2047; i++)
			long_name[i] = 'l';
		callback(long_name, 2047, FUN_PACKAGE_ENTRY_DIRECTORY, context);
		return FUN_PACKAGE_COPY_OK;
	}
	return g_custom_ops_base->list_directory(path, length, callback, context);
}

static void test_generator_multi_vendor(void)
{
	test_group_begin();
	test_generator_write_config("demo", "avx2");
	test_enter_case("work/gen_multi");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	test_write_nested("arch/math/avx2/vector.c", "int pv;\n");
	const char *vendors[] = { "alpha", "beta", "fundamental", ".hidden",
							  "my-lib" };
	for (size_t i = 0; i < sizeof(vendors) / sizeof(vendors[0]); i++) {
		char path[256];
		test_copy(path, "vendor/");
		test_append(path, vendors[i]);
		test_check(test_platform_make_dirs(path) == TEST_STATUS_OK,
				   "make vendor dir", path);
		test_append(path, "/include");
		test_check(test_platform_make_dirs(path) == TEST_STATUS_OK,
				   "make vendor include dir", path);
		test_copy(path, "vendor/");
		test_append(path, vendors[i]);
		test_append(path, "/src/source.c");
		if (!test_streq(vendors[i], "my-lib"))
			test_write_nested(path, "int source;\n");
		else
			test_write_nested(path, "int mylib;\n");
		if (!test_streq(vendors[i], "my-lib")) {
			test_copy(path, "vendor/");
			test_append(path, vendors[i]);
			test_append(path, "/arch/math/avx2/vector.c");
			test_write_nested(path, "int vv;\n");
		}
	}
	test_write_nested("vendor/.fun-stage-0000000000000000-0/src/stage.c",
					  "int stage;\n");
	test_write_nested("vendor/.fun-backup-0000000000000000-0/src/back.c",
					  "int back;\n");
	test_write_nested("vendor/.Fun-lib/src/case.c", "int c;\n");
	test_write_nested("vendor/.FUN-skip/src/upper.c", "int u;\n");
	test_write_nested("vendor/plainfile", "file\n");

	BuildGenerationResult generated = build_generate_current();
	test_check(generated.status == BUILD_GENERATED_SUCCESS,
			   "multi-vendor generation succeeds", generated.error_message);
	static char script[32768];
	test_check(test_read_generated_script(script, sizeof(script)),
			   "read generated script", "script read failed");
	for (size_t i = 0; i < sizeof(vendors) / sizeof(vendors[0]); i++) {
		char flag[128];
		test_copy(flag, "-I vendor/");
		test_append(flag, vendors[i]);
		test_append(flag, "/include");
		size_t occurrences = test_count_occurrences(script, flag);
		test_check(occurrences == 6,
				   "vendor include on every compile and link step", flag);
	}
	test_check(test_contains(script, "src/main.c"), "project source included",
			   "missing project source");
	test_check(test_contains(script, "vendor/alpha/src/source.c") &&
				   test_contains(script, "vendor/beta/src/source.c") &&
				   test_contains(script, "vendor/fundamental/src/source.c") &&
				   test_contains(script, "vendor/.hidden/src/source.c") &&
				   test_contains(script, "vendor/my-lib/src/source.c"),
			   "all vendor sources scanned", "missing vendor source");
	test_check(!test_contains(script, "stage.c") &&
				   !test_contains(script, "back.c") &&
				   !test_contains(script, "case.c") &&
				   !test_contains(script, "upper.c") &&
				   !test_contains(script, "vendor/plainfile"),
			   "reserved and non-directory vendor entries excluded",
			   "excluded entry appeared in script");
	test_check(!test_contains(script, "-I vendor/.fun-") &&
				   !test_contains(script, "-I vendor/.Fun-lib/include") &&
				   !test_contains(script, "-I vendor/.FUN-skip/include"),
			   "reserved mixed-case include flags absent",
			   "reserved include flag appeared in script");
	const char *objects[] = {
		"build/math_avx2_vector.o",
		"build/math_vendor_alpha_avx2_vector.o",
		"build/math_vendor_beta_avx2_vector.o",
		"build/math_vendor_fundamental_avx2_vector.o",
		"build/math_vendor_.hidden_avx2_vector.o",
	};
	for (size_t i = 0; i < sizeof(objects) / sizeof(objects[0]); i++) {
		char compile_flag[128];
		test_copy(compile_flag, "-o ");
		test_append(compile_flag, objects[i]);
		test_check(test_contains(script, compile_flag),
				   "distinct ISA object compile entry", objects[i]);
		size_t occurrences = test_count_occurrences(script, objects[i]);
		test_check(occurrences == 2, "ISA object appears in compile and link",
				   objects[i]);
	}
	Platform platform = build_platform_get();
	if (platform.os == PLATFORM_OS_WINDOWS) {
		test_check(
			test_contains(script, "setlocal DisableDelayedExpansion") &&
				test_contains(script, "set \"FUN_VERSION=%%B\"") &&
				test_contains(script, "set /p \"FUN_FUNDAMENTAL_VERSION=\" < "
									  "\"vendor\\fundamental\\VERSION\"") &&
				!test_contains(script, "for /f \"tokens=1\" %%V") &&
				test_contains(script, "call :sanitize_version FUN_VERSION 1") &&
				test_contains(script, "call :sanitize_version "
									  "FUN_FUNDAMENTAL_VERSION 0") &&
				test_contains(script, "if \"%~2\"==\"1\"") &&
				test_contains(script, ":sanitize_version") &&
				test_contains(script, ":sv_trim_leading") &&
				test_contains(script,
							  "FUN_VERSION_ALLOWED=ABCDEFGHIJKLMNOPQRSTUVWXYZ"
							  "abcdefghijklmnopqrstuvwxyz0123456789._+/-"),
			"generated windows script validates version allowlist",
			"missing windows version raw reader or sanitizer");
	} else {
		test_check(
			test_contains(script,
						  "case \"$FUN_VERSION\" in "
						  "''|*[!A-Za-z0-9._+/-]*) FUN_VERSION=\"unknown\" ;; "
						  "esac") &&
				test_contains(script,
							  "case \"$FUN_FUNDAMENTAL_VERSION\" in "
							  "''|*[!A-Za-z0-9._+/-]*) "
							  "FUN_FUNDAMENTAL_VERSION=\"unknown\" ;; esac") &&
				test_contains(script,
							  "if [ \"${#FUN_VERSION}\" -gt 255 ]; then") &&
				test_contains(script,
							  "if [ \"${#FUN_FUNDAMENTAL_VERSION}\" -gt 255 ]; "
							  "then"),
			"generated posix script validates version allowlist",
			"missing posix version sanitizer");
	}
	test_generator_remove_config();
	test_group_end("Generator multi-vendor includes and sources");
}

static void test_generator_vendor_roots(void)
{
	test_group_begin();
	test_generator_write_config("demo", "avx2");
	static char script[32768];

	/* Missing vendor root. */
	test_enter_case("work/gen_root_missing");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	BuildGenerationResult generated = build_generate_current();
	test_check(generated.status == BUILD_GENERATED_SUCCESS,
			   "missing vendor root succeeds", "generation failed");
	test_check(test_read_generated_script(script, sizeof(script)) &&
				   !test_has_unexpected_vendor_path(script),
			   "missing vendor root has no vendor flags", script);

	/* Empty vendor root. */
	test_enter_case("work/gen_root_empty");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "make empty vendor", "mkdir failed");
	generated = build_generate_current();
	test_check(generated.status == BUILD_GENERATED_SUCCESS &&
				   test_read_generated_script(script, sizeof(script)) &&
				   !test_has_unexpected_vendor_path(script),
			   "empty vendor root succeeds without flags", "unexpected");

	/* Vendor root as regular file. */
	test_enter_case("work/gen_root_file");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	test_write_text("vendor", "not a directory\n");
	generated = build_generate_current();
	test_check(generated.status == BUILD_GENERATED_SUCCESS &&
				   test_read_generated_script(script, sizeof(script)) &&
				   !test_has_unexpected_vendor_path(script),
			   "file vendor root skipped", "unexpected");

	/* Vendor root as symlink/junction. */
	test_enter_case("work/gen_root_link");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	test_write_nested("linked_vendor/src/x.c", "int x;\n");
	char absolute_target[2048];
	test_check(test_platform_get_absolute("linked_vendor", absolute_target,
										  sizeof(absolute_target)) ==
				   TEST_STATUS_OK,
			   "absolute link target", "get_absolute failed");
	TestCreateResult link_result =
		test_create_vendor_link("vendor", absolute_target);
	if (link_result.status == TEST_STATUS_OK) {
		generated = build_generate_current();
		test_check(generated.status == BUILD_GENERATED_SUCCESS &&
					   test_read_generated_script(script, sizeof(script)) &&
					   !test_has_unexpected_vendor_path(script) &&
					   !test_contains(script, "x.c"),
				   "linked vendor root skipped", "unexpected");
	} else if (link_result.status != TEST_STATUS_SKIP) {
		test_check(0, "create vendor root link", "link creation failed");
	}

	/* Vendor entry symlink/junction skipped. */
	test_enter_case("work/gen_entry_link");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	test_write_nested("vendor/real/src/real.c", "int real;\n");
	test_write_nested("linked_target/src/linked.c", "int linked;\n");
	test_check(test_platform_get_absolute("linked_target", absolute_target,
										  sizeof(absolute_target)) ==
				   TEST_STATUS_OK,
			   "absolute entry target", "get_absolute failed");
	link_result = test_create_vendor_link("vendor/linked", absolute_target);
	if (link_result.status == TEST_STATUS_OK) {
		generated = build_generate_current();
		test_check(generated.status == BUILD_GENERATED_SUCCESS &&
					   test_read_generated_script(script, sizeof(script)) &&
					   test_contains(script, "vendor/real/src/real.c") &&
					   test_contains(script, "-I vendor/real/include") &&
					   !test_contains(script, "linked.c") &&
					   !test_contains(script, "-I vendor/linked/include"),
				   "linked vendor entry skipped", "unexpected");
	} else if (link_result.status == TEST_STATUS_SKIP) {
		fun_console_write_line("SKIP: vendor entry link unsupported");
	}

	/* Injected ops listing and entry-kind failures. */
	test_enter_case("work/gen_ops_fail");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	test_write_nested("vendor/alpha/src/a.c", "int a;\n");
	g_custom_ops_base = fun_package_default_ops();
	g_custom_ops = *g_custom_ops_base;
	g_custom_ops.entry_kind = test_fail_entry_kind;
	g_fail_entry_vendor = 1;
	g_fail_list_vendor = 0;
	SourceScanResult scan = build_scan_sources_with_ops(&g_custom_ops);
	test_check(test_contains(scan.error_message,
							 "Failed to inspect vendor root"),
			   "entry-kind failure sets scan error", scan.error_message);
	BuildGenerationResult failed =
		build_generate_current_with_ops(&g_custom_ops);
	test_check(failed.status == BUILD_GENERATED_ERROR &&
				   test_contains(failed.error_message,
								 "Failed to inspect vendor root") &&
				   !test_generated_script_exists(),
			   "entry-kind failure produces no script", failed.error_message);
	g_fail_entry_vendor = 0;
	g_custom_ops = *g_custom_ops_base;
	g_custom_ops.list_directory = test_fail_list_directory;
	g_fail_list_vendor = 1;
	scan = build_scan_sources_with_ops(&g_custom_ops);
	test_check(test_contains(scan.error_message,
							 "Failed to list vendor directory"),
			   "listing failure sets scan error", scan.error_message);
	failed = build_generate_current_with_ops(&g_custom_ops);
	test_check(failed.status == BUILD_GENERATED_ERROR &&
				   test_contains(failed.error_message,
								 "Failed to list vendor directory") &&
				   !test_generated_script_exists(),
			   "listing failure produces no script", failed.error_message);
	g_fail_list_vendor = 0;

	/* Injected 2047-byte vendor callback name must fail sanitized without
	 * overflowing the composed include path. */
	test_enter_case("work/gen_long_vendor_name");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	test_check(test_platform_make_dirs("vendor") == TEST_STATUS_OK,
			   "make long-vendor test root", "mkdir failed");
	g_custom_ops_base = fun_package_default_ops();
	g_custom_ops = *g_custom_ops_base;
	g_custom_ops.list_directory = test_long_vendor_list_directory;
	g_emit_long_vendor_name = 1;
	scan = build_scan_sources_with_ops(&g_custom_ops);
	test_check(test_contains(scan.error_message,
							 "Vendor dependency name exceeds buffer"),
			   "long vendor name rejected safely", scan.error_message);
	failed = build_generate_current_with_ops(&g_custom_ops);
	test_check(failed.status == BUILD_GENERATED_ERROR &&
				   test_contains(failed.error_message,
								 "Vendor dependency name exceeds buffer") &&
				   !test_generated_script_exists(),
			   "long vendor name produces no script", failed.error_message);
	g_emit_long_vendor_name = 0;
	test_generator_remove_config();
	test_group_end("Generator vendor root enumeration");
}

static void test_expect_generation_error(const char *expected,
										 const char *label)
{
	BuildGenerationResult result = build_generate_current();
	test_check(result.status == BUILD_GENERATED_ERROR &&
				   test_contains(result.error_message, expected) &&
				   !test_generated_script_exists(),
			   label, result.error_message);
}

static void test_generator_overflows(void)
{
	test_group_begin();
	test_generator_write_config("demo", "avx2");

	/* 33 vendor directories. */
	test_enter_case("work/gen_over_vendors");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	for (unsigned int i = 0; i < 33; i++) {
		char path[64];
		test_pad_number(path, "vendor/v", i, 2);
		test_check(test_platform_make_dirs(path) == TEST_STATUS_OK,
				   "make overflow vendor", path);
	}
	test_expect_generation_error("Too many vendor dependencies",
								 "vendor count overflow reported");

	/* Directory listing buffer overflow in a scanned vendor directory. */
	test_enter_case("work/gen_over_listing");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	test_check(test_platform_make_dirs("vendor/dep/src") == TEST_STATUS_OK,
			   "make listing overflow dir", "mkdir failed");
	for (unsigned int i = 0; i < 300; i++) {
		char path[96];
		char file_name[32];
		test_pad_number(file_name, "f", i, 23);
		test_append(file_name, ".c");
		test_copy(path, "vendor/dep/src/");
		test_append(path, file_name);
		test_write_text(path, "int l;\n");
	}
	BuildGenerationResult listing_result = build_generate_current();
	test_check(listing_result.status == BUILD_GENERATED_ERROR &&
				   test_contains(listing_result.error_message,
								 "Failed to list scanned directory") &&
				   test_contains(listing_result.error_message,
								 "vendor/dep/src") &&
				   !test_generated_script_exists(),
			   "listing buffer overflow reports sanitized error",
			   listing_result.error_message);

	/* Source directory nesting beyond depth 8 fails explicitly. */
	test_enter_case("work/gen_over_depth");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	test_write_nested("vendor/dep/src/a/b/c/d/e/f/g/h/i/deep.c", "int deep;\n");
	BuildGenerationResult depth_result = build_generate_current();
	test_check(depth_result.status == BUILD_GENERATED_ERROR &&
				   test_contains(depth_result.error_message,
								 "Scanned directory depth limit exceeded") &&
				   test_contains(depth_result.error_message,
								 "vendor/dep/src/a/b/c/d/e/f/g/h/i") &&
				   !test_generated_script_exists(),
			   "directory depth overflow reports sanitized error",
			   depth_result.error_message);

	/* 257 short sources. */
	test_enter_case("work/gen_over_sources");
	test_check(test_platform_make_dirs("src") == TEST_STATUS_OK, "make src",
			   "mkdir failed");
	for (unsigned int i = 0; i < 257; i++) {
		char path[64];
		test_pad_number(path, "src/s", i, 3);
		test_append(path, ".c");
		test_write_text(path, "int s;\n");
	}
	test_expect_generation_error("Too many scanned source files",
								 "source count overflow reported");

	/* 9 ISA sources. */
	test_enter_case("work/gen_over_isa");
	for (unsigned int i = 0; i < 9; i++) {
		char path[64];
		test_pad_number(path, "arch/math/avx2/f", i, 1);
		test_append(path, ".c");
		test_write_nested(path, "int f;\n");
	}
	test_expect_generation_error("Too many ISA-specific source files",
								 "ISA source count overflow reported");

	/* Project long-stem ISA object name overflow. */
	test_enter_case("work/gen_over_project_obj");
	char stem238[239];
	test_fill_repeat(stem238, "a", 1, 238);
	char long_name[256];
	test_copy(long_name, "arch/math/avx2/");
	test_append(long_name, stem238);
	test_append(long_name, ".c");
	test_write_nested(long_name, "int longp;\n");
	test_expect_generation_error("ISA object name exceeds 256-byte buffer",
								 "project ISA object-name overflow reported");

	/* Vendor long-stem ISA object name overflow. */
	test_enter_case("work/gen_over_vendor_obj");
	char vendor_name[101];
	test_fill_repeat(vendor_name, "v", 1, 100);
	char vendor_stem[131];
	test_fill_repeat(vendor_stem, "s", 1, 130);
	char vendor_long_path[600];
	test_copy(vendor_long_path, "vendor/");
	test_append(vendor_long_path, vendor_name);
	test_append(vendor_long_path, "/arch/math/avx2/");
	test_append(vendor_long_path, vendor_stem);
	test_append(vendor_long_path, ".c");
	test_write_nested(vendor_long_path, "int longv;\n");
	test_expect_generation_error("ISA object name exceeds 256-byte buffer",
								 "vendor ISA object-name overflow reported");

	/* Linux-only >=512-byte source path fixture: parent directory stays
	 * listable (<512 bytes), while the nested file path reaches >=512. */
	TestCapability long_path_cap =
		test_platform_capability(TEST_CAP_LONG_SOURCE_PATH);
	if (long_path_cap.applicable && long_path_cap.available) {
		test_enter_case("work/gen_over_long_path");
		char component[106];
		test_fill_repeat(component, "d", 1, 105);
		char nested_path[900];
		test_copy(nested_path, "src/");
		for (int i = 0; i < 4; i++) {
			test_append(nested_path, component);
			test_append(nested_path, "/");
		}
		char long_file_name[103];
		test_fill_repeat(long_file_name, "x", 1, 100);
		test_append(long_file_name, ".c");
		test_append(nested_path, long_file_name);
		test_write_nested(nested_path, "int deep;\n");
		test_expect_generation_error("Scanned source path exceeds 512 bytes",
									 "source path buffer overflow reported");
	}

	/* Path storage overflow across short-component paths (70-byte paths,
	 * 240 files => 17040 stored bytes; cwd-independent on Windows). */
	test_enter_case("work/ps");
	char fixed_dir[21];
	test_fill_repeat(fixed_dir, "a", 1, 20);
	char leaf_a[21];
	test_fill_repeat(leaf_a, "b", 1, 20);
	char leaf_b[21];
	test_fill_repeat(leaf_b, "c", 1, 20);
	for (unsigned int i = 0; i < 240; i++) {
		char leaf_path[128];
		test_copy(leaf_path, "src/");
		test_append(leaf_path, fixed_dir);
		test_append(leaf_path, "/");
		test_append(leaf_path, i < 120 ? leaf_a : leaf_b);
		if (i == 0 || i == 120)
			test_check(test_platform_make_dirs(leaf_path) == TEST_STATUS_OK,
					   "make path-storage leaf", leaf_path);
		char file_name[28];
		test_pad_number(file_name, "f", i, 21);
		test_append(file_name, ".c");
		char file_path[200];
		test_copy(file_path, leaf_path);
		test_append(file_path, "/");
		test_append(file_path, file_name);
		test_write_text(file_path, "int p;\n");
	}
	test_expect_generation_error("Scanned path storage limit exceeded",
								 "path storage overflow reported");

	/* Delimiter collision in vendor-qualified ISA object names. */
	test_generator_write_config("demo", "avx512");
	test_enter_case("work/gen_over_collision");
	test_write_nested("vendor/a/arch/math/avx2/avx512_x.c", "int x;\n");
	test_write_nested("vendor/a_avx2/arch/math/avx512/x.c", "int y;\n");
	test_expect_generation_error("Duplicate ISA object path",
								 "delimiter collision reported");
	char collision_error[512];
	BuildGenerationResult collision_result = build_generate_current();
	if (collision_result.status == BUILD_GENERATED_ERROR)
		test_copy(collision_error, collision_result.error_message);
	else
		collision_error[0] = '\0';
	test_check(test_contains(collision_error,
							 "build/math_vendor_a_avx2_avx512_x.o"),
			   "duplicate object path named readably", collision_error);

	/* Unicode vendor name rejected even without sources. */
	test_generator_write_config("demo", "avx2");
	test_enter_case("work/gen_unicode_vendor");
	test_write_nested("src/main.c", "int main(void){return 0;}\n");
	test_check(test_platform_make_dirs("vendor/caf\xC3\xA9") == TEST_STATUS_OK,
			   "make unicode vendor dir", "mkdir failed");
	test_expect_generation_error("Invalid vendor include path",
								 "Unicode vendor rejected");
	BuildGenerationResult unicode_result = build_generate_current();
	test_check(unicode_result.status == BUILD_GENERATED_ERROR &&
				   test_contains(unicode_result.error_message,
								 "vendor/caf\\xC3\\xA9/include"),
			   "Unicode vendor path escaped in error",
			   unicode_result.error_message);
	test_generator_remove_config();
	test_group_end("Generator capacity overflows and validation");
}

static void test_generator_helpers_and_sanitized_formatter(void)
{
	test_group_begin();
	char buffer[256];
	char synthetic[10];
	synthetic[0] = 'a';
	synthetic[1] = 0x01;
	synthetic[2] = 0x1B;
	synthetic[3] = '\r';
	synthetic[4] = '\n';
	synthetic[5] = 0x7F;
	synthetic[6] = 'z';
	synthetic[7] = '\0';
	String formatted =
		build_format_error_sanitized(buffer, sizeof(buffer), "P: ", synthetic);
	test_check(test_streq(buffer, "P: a\\x01\\x1B\\x0D\\x0A\\x7Fz"),
			   "sanitized formatter escapes control bytes", formatted);
	int raw_control = 0;
	for (size_t i = 0; buffer[i] != '\0'; i++) {
		unsigned char byte = (unsigned char)buffer[i];
		if (byte < 0x20 || byte == 0x7F)
			raw_control = 1;
	}
	test_check(!raw_control, "sanitized formatter emits no raw control",
			   buffer);
	build_format_error_sanitized(buffer, sizeof(buffer), "printable => ",
								 "path/name-1.c");
	test_check(test_streq(buffer, "printable => path/name-1.c"),
			   "sanitized formatter keeps printable ASCII", buffer);

	SourceScanResult scan_result;
	char *zero = (char *)&scan_result;
	for (size_t i = 0; i < sizeof(scan_result); i++)
		zero[i] = 0;
	scan_result.vendor_count = 1;
	scan_result.vendor_includes[0] = (String) "vendor/alpha/include";
	char append_buffer[128];
	char *ptr = append_buffer;
	int appended = build_append_vendor_includes(
		&ptr, append_buffer + sizeof(append_buffer), scan_result);
	test_check(appended == 1 &&
				   test_streq(append_buffer, " -I vendor/alpha/include"),
			   "vendor includes append helper output", append_buffer);
	char tiny[8];
	ptr = tiny;
	int tiny_ok =
		build_append_vendor_includes(&ptr, tiny + sizeof(tiny), scan_result);
	test_check(tiny_ok == 0, "oversized vendor include append fails explicitly",
			   "");
	test_group_end("Generator helpers and sanitized errors");
}

int test_main(void)
{
	fun_console_write_line("Running github-dependency-archive tests:");
	test_check(test_platform_get_cwd(g_base_cwd, sizeof(g_base_cwd)) ==
				   TEST_STATUS_OK,
			   "get initial cwd", "get_cwd failed");
	test_check(test_platform_prepare_work() == TEST_STATUS_OK,
			   "prepare work dir", "prepare_work failed");
	test_sha256_known_answer_vectors();
	test_github_messages_and_format_error();
	test_github_validation();
	test_github_transport_and_references();
	test_github_digest_and_decompression();
	test_github_extraction_and_staging();
	test_generator_helpers_and_sanitized_formatter();
	test_generator_multi_vendor();
	test_generator_vendor_roots();
	test_generator_overflows();
	test_base_cwd();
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
		fun_console_write_line("All github-dependency-archive tests passed!");
		return 0;
	}
	fun_console_write_line("github-dependency-archive tests FAILED");
	return 1;
}
