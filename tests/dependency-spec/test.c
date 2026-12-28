/* Dependency specification unit tests - unified test runner using fundamental */
#include "package/spec.h"

#include "fundamental/console/console.h"

static int g_checks = 0;
static int g_failures = 0;

static void test_fail(const char *label, const char *reason)
{
	fun_console_write("FAIL: ");
	fun_console_write(label);
	fun_console_write(" - ");
	fun_console_write_line(reason);
	g_failures++;
}

static void test_pass(const char *label)
{
	fun_console_write("PASS: ");
	fun_console_write_line(label);
}

/* Local length-bounded helpers keep the standalone test executable self-contained. */
static size_t test_strlen(const char *text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

static int test_bytes_equal(const char *left, const char *right, size_t length)
{
	for (size_t i = 0; i < length; i++) {
		if (left[i] != right[i])
			return 0;
	}
	return 1;
}

static void test_copy(char *output, const char *input)
{
	size_t i = 0;
	while (input[i] != '\0') {
		output[i] = input[i];
		i++;
	}
	output[i] = '\0';
}

static void test_append(char *output, const char *suffix)
{
	size_t at = test_strlen(output);
	size_t i = 0;
	while (suffix[i] != '\0') {
		output[at + i] = suffix[i];
		i++;
	}
	output[at + i] = '\0';
}

static void test_fill(char *buffer, size_t size, char value)
{
	for (size_t i = 0; i < size; i++)
		buffer[i] = value;
}

static int test_buffer_filled(const char *buffer, size_t size, char value)
{
	for (size_t i = 0; i < size; i++) {
		if (buffer[i] != value)
			return 0;
	}
	return 1;
}

static void test_check(int condition, const char *label, const char *reason)
{
	g_checks++;
	if (!condition)
		test_fail(label, reason);
}

static void test_write_count(int value)
{
	char digits[12];
	size_t count = 0;
	if (value <= 0) {
		digits[count++] = '0';
	} else {
		while (value > 0 && count < sizeof(digits)) {
			digits[count++] = (char)('0' + (value % 10));
			value /= 10;
		}
	}
	char output[13];
	for (size_t i = 0; i < count; i++)
		output[i] = digits[count - 1 - i];
	output[count] = '\0';
	fun_console_write_line(output);
}

/* ─── Parse test helpers ─────────────────────────────────────────── */

static void expect_parse_error(const char *input, FunDepSpecError expected,
							   const char *label)
{
	FunDepSpec spec;
	FunDepSpecError error = fun_dep_spec_parse(input, &spec);
	g_checks++;
	if (error != expected)
		test_fail(label, "unexpected parse error code");
}

static void expect_parse_ok(const char *input, FunDepSpecScheme scheme,
							FunDepSpecTransport transport,
							const char *expected_source,
							const char *expected_ref,
							const char *expected_digest, const char *label)
{
	FunDepSpec spec;
	FunDepSpecError error = fun_dep_spec_parse(input, &spec);
	g_checks++;
	if (error != FUN_DEP_SPEC_OK) {
		test_fail(label, "parse failed expected OK");
		return;
	}
	if (spec.scheme != scheme) {
		test_fail(label, "scheme mismatch");
		return;
	}
	if (spec.transport != transport) {
		test_fail(label, "transport mismatch");
		return;
	}
	size_t source_length = test_strlen(expected_source);
	if (spec.source != input || spec.source_length != source_length ||
		!test_bytes_equal(spec.source, expected_source, source_length)) {
		test_fail(label, "source slice mismatch");
		return;
	}
	if (expected_ref == NULL) {
		if (spec.has_ref != 0 || spec.ref != NULL || spec.ref_length != 0) {
			test_fail(label, "expected no reference");
			return;
		}
	} else {
		size_t ref_length = test_strlen(expected_ref);
		if (spec.has_ref != 1 || spec.ref_length != ref_length ||
			spec.ref != input + spec.source_length + 1 ||
			!test_bytes_equal(spec.ref, expected_ref, ref_length)) {
			test_fail(label, "reference slice mismatch");
			return;
		}
	}
	if (expected_digest == NULL) {
		if (spec.has_digest != 0) {
			test_fail(label, "expected no digest");
			return;
		}
	} else {
		size_t digest_length = test_strlen(expected_digest);
		if (digest_length != 64 || spec.has_digest != 1 ||
			!test_bytes_equal(spec.digest, expected_digest, 64)) {
			test_fail(label, "digest mismatch");
			return;
		}
	}
}

static void expect_default_name(const char *input, const char *expected_name,
								const char *label)
{
	FunDepSpec spec;
	FunDepSpecError error = fun_dep_spec_parse(input, &spec);
	g_checks++;
	if (error != FUN_DEP_SPEC_OK) {
		test_fail(label, "parse failed expected OK");
		return;
	}
	char output[128];
	test_fill(output, sizeof(output), 0x7F);
	size_t output_length = 12345;
	FunDepSpecNameResult result = fun_dep_spec_default_name(
		&spec, output, sizeof(output), &output_length);
	size_t expected_length = test_strlen(expected_name);
	if (result != FUN_DEP_SPEC_NAME_OK) {
		test_fail(label, "default name result not OK");
		return;
	}
	if (output_length != expected_length ||
		!test_bytes_equal(output, expected_name, expected_length) ||
		output[expected_length] != '\0') {
		test_fail(label, "default name mismatch");
		return;
	}
}

static void expect_no_default_name(const char *input, const char *label)
{
	FunDepSpec spec;
	FunDepSpecError error = fun_dep_spec_parse(input, &spec);
	g_checks++;
	if (error != FUN_DEP_SPEC_OK) {
		test_fail(label, "parse failed expected OK");
		return;
	}
	char output[128];
	test_fill(output, sizeof(output), 0x7F);
	size_t output_length = 12345;
	FunDepSpecNameResult result = fun_dep_spec_default_name(
		&spec, output, sizeof(output), &output_length);
	if (result != FUN_DEP_SPEC_NAME_NONE || output_length != 0) {
		test_fail(label, "expected NAME_NONE with length 0");
		return;
	}
	if (!test_buffer_filled(output, sizeof(output), 0x7F)) {
		test_fail(label, "NAME_NONE wrote to output buffer");
		return;
	}
}

static void expect_roundtrip(const char *input, const char *expected_rendered,
							 const char *label)
{
	FunDepSpec spec;
	FunDepSpecError error = fun_dep_spec_parse(input, &spec);
	g_checks++;
	if (error != FUN_DEP_SPEC_OK) {
		test_fail(label, "parse failed expected OK");
		return;
	}
	char output[512];
	test_fill(output, sizeof(output), 0x7F);
	size_t output_length = 0;
	error = fun_dep_spec_render(&spec, output, sizeof(output), &output_length);
	if (error != FUN_DEP_SPEC_OK) {
		test_fail(label, "render failed expected OK");
		return;
	}
	size_t expected_length = test_strlen(expected_rendered);
	if (output_length != expected_length ||
		!test_bytes_equal(output, expected_rendered, expected_length) ||
		output[expected_length] != '\0') {
		test_fail(label, "rendered bytes mismatch");
		return;
	}
}

static void expect_render_buffer_too_small(const char *input,
										   size_t output_size,
										   size_t expected_required,
										   const char *label)
{
	FunDepSpec spec;
	FunDepSpecError error = fun_dep_spec_parse(input, &spec);
	g_checks++;
	if (error != FUN_DEP_SPEC_OK) {
		test_fail(label, "parse failed expected OK");
		return;
	}
	char output[512];
	test_fill(output, sizeof(output), 0x5A);
	size_t output_length = 777;
	error = fun_dep_spec_render(&spec, output, output_size, &output_length);
	if (error != FUN_DEP_SPEC_ERR_BUFFER_TOO_SMALL ||
		output_length != expected_required) {
		test_fail(label, "expected BUFFER_TOO_SMALL with required length");
		return;
	}
	if (!test_buffer_filled(output, sizeof(output), 0x5A)) {
		test_fail(label, "buffer modified on BUFFER_TOO_SMALL");
		return;
	}
}

/* ─── Task 1.5: error messages ───────────────────────────────────── */

static void test_error_messages(void)
{
	int all_valid = 1;
	for (int i = FUN_DEP_SPEC_OK; i <= FUN_DEP_SPEC_ERR_BUFFER_TOO_SMALL; i++) {
		const char *message = fun_dep_spec_error_message((FunDepSpecError)i);
		if (message == NULL || message[0] == '\0') {
			all_valid = 0;
			continue;
		}
		for (int j = FUN_DEP_SPEC_OK; j < i; j++) {
			const char *other = fun_dep_spec_error_message((FunDepSpecError)j);
			if (other != NULL && test_strlen(message) == test_strlen(other) &&
				test_bytes_equal(message, other, test_strlen(message)))
				all_valid = 0;
		}
	}
	test_check(all_valid, "error messages",
			   "messages missing, empty, or duplicated");
	const char *fallback = fun_dep_spec_error_message((FunDepSpecError)999);
	test_check(fallback != NULL && fallback[0] != '\0',
			   "error message fallback", "fallback message empty");
	test_pass("Error messages");
}

/* ─── Task 2.1: scheme classification ────────────────────────────── */

static void test_scheme_classification(void)
{
	expect_parse_error("", FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "empty input missing scheme");
	expect_parse_error("../local-lib", FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "relative bare path missing scheme");
	expect_parse_error("/opt/local-lib", FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "absolute bare path missing scheme");
	expect_parse_error("local", FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "bare local missing scheme");
	expect_parse_error("git@github.com:user/repo.git",
					   FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "SCP-style input missing scheme");
	expect_parse_error("C:\\libs\\local-lib", FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "Windows drive backslash missing scheme");
	expect_parse_error("C:/libs/local-lib", FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "Windows drive slash missing scheme");
	expect_parse_error("C:libs", FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "Windows drive relative missing scheme");
	expect_parse_error("C://libs/x", FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "Windows drive double slash missing scheme");
	expect_parse_error("c://libs/x", FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "lowercase Windows drive missing scheme");
	expect_parse_error("://host/x", FUN_DEP_SPEC_ERR_MISSING_SCHEME,
					   "empty scheme token missing scheme");

	expect_parse_error("local:path", FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME,
					   "local:path unknown scheme");
	expect_parse_error("local://path", FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME,
					   "local://path unknown scheme");
	expect_parse_error("ftp://host/repo", FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME,
					   "ftp:// unknown scheme");
	expect_parse_error("GITHUB://owner/repo", FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME,
					   "uppercase GITHUB:// unknown scheme");
	expect_parse_error("GITHUB:owner/repo", FUN_DEP_SPEC_ERR_UNKNOWN_SCHEME,
					   "uppercase GITHUB: unknown scheme");

	expect_parse_error("github:owner/repo", FUN_DEP_SPEC_ERR_MALFORMED_SCHEME,
					   "github: without // malformed scheme");
	expect_parse_error("git:user/repo", FUN_DEP_SPEC_ERR_MALFORMED_SCHEME,
					   "git: without // malformed scheme");
	expect_parse_error("https:/host/repo", FUN_DEP_SPEC_ERR_MALFORMED_SCHEME,
					   "https:/ single slash malformed scheme");
	expect_parse_error("http:/host/repo", FUN_DEP_SPEC_ERR_MALFORMED_SCHEME,
					   "http:/ single slash malformed scheme");
	expect_parse_error("ssh:/host/repo", FUN_DEP_SPEC_ERR_MALFORMED_SCHEME,
					   "ssh:/ single slash malformed scheme");
	expect_parse_error("file:/x", FUN_DEP_SPEC_ERR_MALFORMED_SCHEME,
					   "file:/ single slash malformed scheme");
	expect_parse_error("git+file:/x", FUN_DEP_SPEC_ERR_MALFORMED_SCHEME,
					   "git+file:/ single slash malformed scheme");

	/* Bare recognized scheme prefixes are classified as schemes and then
	 * rejected by payload validation (implemented in task 2.3). */
	expect_parse_error("github://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "bare github:// malformed source");
	expect_parse_error("https://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "bare https:// malformed source");
	expect_parse_error("git://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "bare git:// malformed source");
	expect_parse_error("http://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "bare http:// malformed source");
	expect_parse_error("ssh://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "bare ssh:// malformed source");
	expect_parse_error("git+file://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "bare git+file:// malformed source");
	expect_parse_error("file://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "bare file:// malformed source");

	/* Failed parse leaves out untouched. */
	FunDepSpec sentinel;
	sentinel.scheme = FUN_DEP_SPEC_SCHEME_FILE;
	sentinel.transport = FUN_DEP_SPEC_TRANSPORT_FILE;
	sentinel.source = "sentinel";
	sentinel.source_length = 8;
	sentinel.ref = "ref";
	sentinel.ref_length = 3;
	sentinel.has_ref = 1;
	sentinel.has_digest = 1;
	FunDepSpecError error = fun_dep_spec_parse("local", &sentinel);
	test_check(error == FUN_DEP_SPEC_ERR_MISSING_SCHEME &&
				   sentinel.scheme == FUN_DEP_SPEC_SCHEME_FILE &&
				   sentinel.transport == FUN_DEP_SPEC_TRANSPORT_FILE &&
				   sentinel.source_length == 8 && sentinel.has_ref == 1 &&
				   sentinel.has_digest == 1,
			   "failed parse preserves out", "out was modified on failure");

	test_pass("Scheme classification");
}

/* ─── Task 2.2: digest validation ────────────────────────────────── */

static const char *const DIGEST_LOWER =
	"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
static const char *const DIGEST_UPPER =
	"0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";

static void test_digest(void)
{
	/* Absent digest on every source kind. */
	static const char *const bases_without_digest[] = {
		"github://owner/repo", "https://host/repo", "http://host/lib",
		"ssh://host/lib",	   "git://host/lib",	"git+file://../repo",
		"file://../shared",
	};
	FunDepSpecScheme schemes[] = {
		FUN_DEP_SPEC_SCHEME_GITHUB, FUN_DEP_SPEC_SCHEME_HTTPS,
		FUN_DEP_SPEC_SCHEME_HTTP,	FUN_DEP_SPEC_SCHEME_SSH,
		FUN_DEP_SPEC_SCHEME_GIT,	FUN_DEP_SPEC_SCHEME_GIT_FILE,
		FUN_DEP_SPEC_SCHEME_FILE,
	};
	FunDepSpecTransport transports[] = {
		FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE,
		FUN_DEP_SPEC_TRANSPORT_GIT,
		FUN_DEP_SPEC_TRANSPORT_GIT,
		FUN_DEP_SPEC_TRANSPORT_GIT,
		FUN_DEP_SPEC_TRANSPORT_GIT,
		FUN_DEP_SPEC_TRANSPORT_GIT,
		FUN_DEP_SPEC_TRANSPORT_FILE,
	};
	for (int i = 0; i < 7; i++) {
		expect_parse_ok(bases_without_digest[i], schemes[i], transports[i],
						bases_without_digest[i], NULL, NULL,
						"absent digest on source kind");
	}

	/* Valid digest on every source kind. */
	char input[256];
	for (int i = 0; i < 7; i++) {
		test_copy(input, bases_without_digest[i]);
		test_append(input, "#sha256=");
		test_append(input, DIGEST_LOWER);
		expect_parse_ok(input, schemes[i], transports[i],
						bases_without_digest[i], NULL, DIGEST_LOWER,
						"valid digest on source kind");
	}

	/* Uppercase digest normalized to lowercase. */
	expect_parse_ok(
		"https://host/lib#sha256=0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF",
		FUN_DEP_SPEC_SCHEME_HTTPS, FUN_DEP_SPEC_TRANSPORT_GIT,
		"https://host/lib", NULL, DIGEST_LOWER, "uppercase digest normalized");
	expect_parse_ok(
		"github://owner/repo#sha256=0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF",
		FUN_DEP_SPEC_SCHEME_GITHUB, FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE,
		"github://owner/repo", NULL, DIGEST_LOWER,
		"uppercase digest normalized on github");
	expect_parse_ok(
		"file://../shared#sha256=0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF",
		FUN_DEP_SPEC_SCHEME_FILE, FUN_DEP_SPEC_TRANSPORT_FILE,
		"file://../shared", NULL, DIGEST_LOWER,
		"uppercase digest normalized on file");

	/* Invalid length: 63, 65, empty, length precedence over characters. */
	test_copy(input, "github://owner/repo#sha256=");
	size_t start = test_strlen(input);
	for (int i = 0; i < 63; i++)
		input[start + (size_t)i] = 'a';
	input[start + 63] = '\0';
	expect_parse_error(input, FUN_DEP_SPEC_ERR_DIGEST_LENGTH, "63-byte digest");

	test_copy(input, "github://owner/repo#sha256=");
	start = test_strlen(input);
	for (int i = 0; i < 65; i++)
		input[start + (size_t)i] = 'a';
	input[start + 65] = '\0';
	expect_parse_error(input, FUN_DEP_SPEC_ERR_DIGEST_LENGTH, "65-byte digest");

	test_copy(input, "github://owner/repo#sha256=");
	start = test_strlen(input);
	for (int i = 0; i < 62; i++)
		input[start + (size_t)i] = 'a';
	input[start + 62] = 'z';
	input[start + 63] = '\0';
	expect_parse_error(input, FUN_DEP_SPEC_ERR_DIGEST_LENGTH,
					   "63-byte non-hex digest length wins");

	test_copy(input, "github://owner/repo#sha256=");
	start = test_strlen(input);
	for (int i = 0; i < 64; i++)
		input[start + (size_t)i] = 'a';
	input[start + 64] = 'z';
	input[start + 65] = '\0';
	expect_parse_error(input, FUN_DEP_SPEC_ERR_DIGEST_LENGTH,
					   "65-byte non-hex digest length wins");

	expect_parse_error("github://owner/repo#sha256=",
					   FUN_DEP_SPEC_ERR_DIGEST_LENGTH, "empty digest");

	/* Invalid characters at exactly 64 bytes. */
	test_copy(input, "github://owner/repo#sha256=");
	start = test_strlen(input);
	for (int i = 0; i < 63; i++)
		input[start + (size_t)i] = 'a';
	input[start + 63] = 'g';
	input[start + 64] = '\0';
	expect_parse_error(input, FUN_DEP_SPEC_ERR_DIGEST_CHARACTERS,
					   "non-hex digest character g");

	test_copy(input, "github://owner/repo#sha256=");
	start = test_strlen(input);
	for (int i = 0; i < 63; i++)
		input[start + (size_t)i] = 'A';
	input[start + 63] = 'Z';
	input[start + 64] = '\0';
	expect_parse_error(input, FUN_DEP_SPEC_ERR_DIGEST_CHARACTERS,
					   "non-hex uppercase digest character Z");

	/* Unsupported fragments and literal hash in raw paths. */
	expect_parse_error("file://../share#md5=0123",
					   FUN_DEP_SPEC_ERR_DIGEST_FORMAT,
					   "unsupported md5 fragment");
	expect_parse_error("github://owner/repo#foo",
					   FUN_DEP_SPEC_ERR_DIGEST_FORMAT,
					   "unsupported bare fragment");
	expect_parse_error("github://owner/repo#", FUN_DEP_SPEC_ERR_DIGEST_FORMAT,
					   "empty fragment");
	expect_parse_error("github://owner/repo#sha256",
					   FUN_DEP_SPEC_ERR_DIGEST_FORMAT,
					   "sha256 fragment without equals");
	expect_parse_error("file://../share#1", FUN_DEP_SPEC_ERR_DIGEST_FORMAT,
					   "literal hash in file raw path");
	expect_parse_error("git+file://../repo#frag",
					   FUN_DEP_SPEC_ERR_DIGEST_FORMAT,
					   "literal hash in git+file raw path");

	/* Digest parsing precedes scheme classification. */
	expect_parse_error("../local#md5=0123", FUN_DEP_SPEC_ERR_DIGEST_FORMAT,
					   "digest format before missing scheme");
	test_copy(input, "../local#sha256=");
	start = test_strlen(input);
	for (int i = 0; i < 63; i++)
		input[start + (size_t)i] = 'a';
	input[start + 63] = 'z';
	input[start + 64] = '\0';
	expect_parse_error(input, FUN_DEP_SPEC_ERR_DIGEST_CHARACTERS,
					   "digest characters checked before scheme");

	test_pass("Digest validation");
}

/* ─── Task 2.3: payload parsing and transport ────────────────────── */

static void test_payload_and_transport(void)
{
	/* GitHub accepted forms. */
	char github_scenario[320];
	test_copy(github_scenario,
			  "github://nebojsa-simic/fundamental@v0.3.1#sha256=");
	test_append(github_scenario, DIGEST_UPPER);
	expect_parse_ok(github_scenario, FUN_DEP_SPEC_SCHEME_GITHUB,
					FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE,
					"github://nebojsa-simic/fundamental", "v0.3.1",
					DIGEST_LOWER,
					"github source with ref and uppercase digest");
	expect_parse_ok("github://owner/repo", FUN_DEP_SPEC_SCHEME_GITHUB,
					FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE,
					"github://owner/repo", NULL, NULL, "bare github source");
	expect_parse_ok("github://owner/repo@latest", FUN_DEP_SPEC_SCHEME_GITHUB,
					FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE,
					"github://owner/repo", "latest", NULL,
					"github latest ref accepted");

	/* Malformed GitHub payloads. */
	expect_parse_error("github:///repo", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "github empty owner");
	expect_parse_error("github://owner", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "github missing repo");
	expect_parse_error("github://owner/repo/extra",
					   FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "github extra segment");
	expect_parse_error("github://owner/repo@v1@v2",
					   FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "github extra at sign in payload");
	expect_parse_error("github://owner/", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "github empty repo");
	expect_parse_error("github:///", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "github slash only");
	expect_parse_error("github://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "github empty payload");
	expect_parse_error("github://ow@ner/repo",
					   FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "github at sign in owner/payload");

	/* Git transport URL schemes. */
	expect_parse_ok("https://github.com/user/lib.git@main",
					FUN_DEP_SPEC_SCHEME_HTTPS, FUN_DEP_SPEC_TRANSPORT_GIT,
					"https://github.com/user/lib.git", "main", NULL,
					"https with ref");
	expect_parse_ok("http://host/lib", FUN_DEP_SPEC_SCHEME_HTTP,
					FUN_DEP_SPEC_TRANSPORT_GIT, "http://host/lib", NULL, NULL,
					"http bare");
	expect_parse_ok("ssh://host/lib@v1", FUN_DEP_SPEC_SCHEME_SSH,
					FUN_DEP_SPEC_TRANSPORT_GIT, "ssh://host/lib", "v1", NULL,
					"ssh with ref");
	expect_parse_ok("git://host/user/lib.git", FUN_DEP_SPEC_SCHEME_GIT,
					FUN_DEP_SPEC_TRANSPORT_GIT, "git://host/user/lib.git", NULL,
					NULL, "git bare");
	expect_parse_ok("ssh://git@host/user/lib.git", FUN_DEP_SPEC_SCHEME_SSH,
					FUN_DEP_SPEC_TRANSPORT_GIT, "ssh://git@host/user/lib.git",
					NULL, NULL, "ssh userinfo without ref");
	expect_parse_ok("ssh://git@host/user/lib.git@release-1",
					FUN_DEP_SPEC_SCHEME_SSH, FUN_DEP_SPEC_TRANSPORT_GIT,
					"ssh://git@host/user/lib.git", "release-1", NULL,
					"ssh userinfo with ref");
	char https_digest[320];
	test_copy(https_digest, "https://github.com/user/lib.git@v1#sha256=");
	test_append(https_digest, DIGEST_LOWER);
	expect_parse_ok(https_digest, FUN_DEP_SPEC_SCHEME_HTTPS,
					FUN_DEP_SPEC_TRANSPORT_GIT,
					"https://github.com/user/lib.git", "v1", DIGEST_LOWER,
					"git transport with digest");
	expect_parse_ok("https://host", FUN_DEP_SPEC_SCHEME_HTTPS,
					FUN_DEP_SPEC_TRANSPORT_GIT, "https://host", NULL, NULL,
					"https with empty path accepted");

	/* Missing or malformed authority. */
	expect_parse_error("https:///user/lib.git",
					   FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "https empty authority");
	expect_parse_error("ssh://@host/lib", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "ssh empty userinfo");
	expect_parse_error("https://user@/lib", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "https empty host");
	expect_parse_error("https://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "https empty payload");
	expect_parse_error("http://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "http empty payload");
	expect_parse_error("ssh://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "ssh empty payload");
	expect_parse_error("git://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "git empty payload");
	expect_parse_error("ssh://@host", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "ssh pathless empty userinfo");
	expect_parse_error("ssh://user@", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "ssh pathless empty host");

	/* Valid digest with malformed source reports the source error. */
	char digest_malformed[320];
	test_copy(digest_malformed, "file://#sha256=");
	test_append(digest_malformed, DIGEST_LOWER);
	expect_parse_error(digest_malformed, FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "valid digest with empty file source");
	test_copy(digest_malformed, "github://#sha256=");
	test_append(digest_malformed, DIGEST_LOWER);
	expect_parse_error(digest_malformed, FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "valid digest with empty github source");

	/* Local git source forms. */
	expect_parse_ok("git+file://../local-lib@main",
					FUN_DEP_SPEC_SCHEME_GIT_FILE, FUN_DEP_SPEC_TRANSPORT_GIT,
					"git+file://../local-lib", "main", NULL,
					"git+file relative path with ref");
	expect_parse_ok("git+file://C:/work/local-lib@v2",
					FUN_DEP_SPEC_SCHEME_GIT_FILE, FUN_DEP_SPEC_TRANSPORT_GIT,
					"git+file://C:/work/local-lib", "v2", NULL,
					"git+file drive path with ref");
	expect_parse_ok("git+file://C:\\work\\local-lib@v2",
					FUN_DEP_SPEC_SCHEME_GIT_FILE, FUN_DEP_SPEC_TRANSPORT_GIT,
					"git+file://C:\\work\\local-lib", "v2", NULL,
					"git+file backslash drive path with ref");
	char git_file_unc[320];
	test_copy(git_file_unc, "git+file://\\\\server\\share\\local-lib#sha256=");
	test_append(git_file_unc, DIGEST_LOWER);
	expect_parse_ok(git_file_unc, FUN_DEP_SPEC_SCHEME_GIT_FILE,
					FUN_DEP_SPEC_TRANSPORT_GIT,
					"git+file://\\\\server\\share\\local-lib", NULL,
					DIGEST_LOWER, "git+file UNC path with digest");
	expect_parse_ok("git+file:///opt/repo@v1", FUN_DEP_SPEC_SCHEME_GIT_FILE,
					FUN_DEP_SPEC_TRANSPORT_GIT, "git+file:///opt/repo", "v1",
					NULL, "git+file absolute path with ref");
	expect_parse_ok("git+file://../a@b@v1", FUN_DEP_SPEC_SCHEME_GIT_FILE,
					FUN_DEP_SPEC_TRANSPORT_GIT, "git+file://../a@b", "v1", NULL,
					"git+file earlier at sign preserved in raw path");
	expect_parse_error("git+file://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "git+file empty path");
	expect_parse_error("git+file://@main", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "git+file empty path before ref");

	/* File source forms. */
	expect_parse_ok("file://../shared", FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file://../shared", NULL, NULL,
					"file relative path");
	expect_parse_ok("file:///opt/shared", FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file:///opt/shared", NULL,
					NULL, "file absolute path");
	expect_parse_ok("file://C:\\libs\\shared", FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file://C:\\libs\\shared",
					NULL, NULL, "file drive backslash path");
	expect_parse_ok("file://\\\\server\\share\\shared",
					FUN_DEP_SPEC_SCHEME_FILE, FUN_DEP_SPEC_TRANSPORT_FILE,
					"file://\\\\server\\share\\shared", NULL, NULL,
					"file UNC path");
	expect_parse_ok("file://../shared@v1", FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file://../shared@v1", NULL,
					NULL, "file at sign in path is not a ref");
	expect_parse_ok("file://@", FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file://@", NULL, NULL,
					"file at sign only path");
	char file_digest[320];
	test_copy(file_digest, "file://../shared#sha256=");
	test_append(file_digest, DIGEST_LOWER);
	expect_parse_ok(file_digest, FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file://../shared", NULL,
					DIGEST_LOWER, "file with digest");
	expect_parse_error("file://", FUN_DEP_SPEC_ERR_MALFORMED_SOURCE,
					   "file empty path");

	test_pass("Payload parsing and transport");
}

/* ─── Task 2.4: reference validation ─────────────────────────────── */

static void test_reference_validation(void)
{
	char with_empty_ref_and_digest[320];
	test_copy(with_empty_ref_and_digest, "github://owner/repo@#sha256=");
	test_append(with_empty_ref_and_digest, DIGEST_LOWER);

	expect_parse_error("github://owner/repo@", FUN_DEP_SPEC_ERR_EMPTY_REFERENCE,
					   "empty reference github");
	expect_parse_error("https://host/repo@", FUN_DEP_SPEC_ERR_EMPTY_REFERENCE,
					   "empty reference https");
	expect_parse_error("git+file://../repo@", FUN_DEP_SPEC_ERR_EMPTY_REFERENCE,
					   "empty reference git+file");
	expect_parse_error(with_empty_ref_and_digest,
					   FUN_DEP_SPEC_ERR_EMPTY_REFERENCE,
					   "empty reference with digest");

	expect_parse_error("https://host/repo@bad..ref",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference with double dot");
	expect_parse_error("https://host/repo@/lead",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference leading slash");
	expect_parse_error("https://host/repo@trail.lock",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference component ends with .lock");
	expect_parse_error("https://host/repo@abc.",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference trailing dot");
	expect_parse_error("https://host/repo@a//b",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference double slash");
	expect_parse_error("https://host/repo@a/",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference trailing slash");
	expect_parse_error("https://host/repo@.hidden",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference component leading dot");
	expect_parse_error("https://host/repo@a/.hidden",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference nested component leading dot");
	expect_parse_error("https://host/repo@a/b.lock",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference nested component .lock");
	expect_parse_error("github://owner/repo@.hidden",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "github reference leading dot");
	expect_parse_error("https://host/repo@a b",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference containing space");
	expect_parse_error("https://host/repo@a\tb",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference containing tab");
	expect_parse_error("https://host/repo@a\177b",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference containing DEL control char");
	expect_parse_error("https://host/repo@a~b",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference containing tilde");
	expect_parse_error("https://host/repo@a^b",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference containing caret");
	expect_parse_error("https://host/repo@a:b",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference containing colon");
	expect_parse_error("https://host/repo@a?b",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference containing question");
	expect_parse_error("https://host/repo@a*b",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference containing star");
	expect_parse_error("https://host/repo@a[b",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference containing bracket");
	expect_parse_error("https://host/repo@a\\b",
					   FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "reference containing backslash");

	char input[512];
	/* Overlong references, including invalid characters (length wins). */
	test_copy(input, "github://owner/repo@");
	size_t start = test_strlen(input);
	for (int i = 0; i < 256; i++)
		input[start + (size_t)i] = 'a';
	input[start + 256] = '\0';
	expect_parse_error(input, FUN_DEP_SPEC_ERR_OVERLONG_REFERENCE,
					   "256-byte reference overlong");

	test_copy(input, "github://owner/repo@");
	start = test_strlen(input);
	for (int i = 0; i < 256; i++)
		input[start + (size_t)i] = '.';
	input[start + 256] = '\0';
	expect_parse_error(input, FUN_DEP_SPEC_ERR_OVERLONG_REFERENCE,
					   "overlong beats invalid format");

	/* 255-byte boundary accepted. */
	test_copy(input, "github://owner/repo@");
	start = test_strlen(input);
	for (int i = 0; i < 255; i++)
		input[start + (size_t)i] = 'a';
	input[start + 255] = '\0';
	FunDepSpec spec;
	FunDepSpecError error = fun_dep_spec_parse(input, &spec);
	test_check(error == FUN_DEP_SPEC_OK && spec.has_ref == 1 &&
				   spec.ref_length == 255 &&
				   test_bytes_equal(spec.ref, input + start, 255),
			   "255-byte reference boundary", "expected accepted 255-byte ref");

	/* latest rules. */
	expect_parse_ok("github://owner/repo@latest", FUN_DEP_SPEC_SCHEME_GITHUB,
					FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE,
					"github://owner/repo", "latest", NULL,
					"latest accepted on github");
	expect_parse_error("https://host/repo@latest",
					   FUN_DEP_SPEC_ERR_LATEST_NOT_SUPPORTED,
					   "latest rejected on https");
	expect_parse_error("http://host/repo@latest",
					   FUN_DEP_SPEC_ERR_LATEST_NOT_SUPPORTED,
					   "latest rejected on http");
	expect_parse_error("ssh://host/repo@latest",
					   FUN_DEP_SPEC_ERR_LATEST_NOT_SUPPORTED,
					   "latest rejected on ssh");
	expect_parse_error("git://host/repo@latest",
					   FUN_DEP_SPEC_ERR_LATEST_NOT_SUPPORTED,
					   "latest rejected on git");
	expect_parse_error("git+file://../repo@latest",
					   FUN_DEP_SPEC_ERR_LATEST_NOT_SUPPORTED,
					   "latest rejected on git+file");
	expect_parse_ok("file://../latest", FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file://../latest", NULL, NULL,
					"latest is a file path not a ref");
	expect_default_name("file://../latest", "latest",
						"latest file path default name");

	/* Valid reference with digest and slash components. */
	test_copy(input, "https://host/repo@release/v1.2#sha256=");
	test_append(input, DIGEST_LOWER);
	expect_parse_ok(input, FUN_DEP_SPEC_SCHEME_HTTPS,
					FUN_DEP_SPEC_TRANSPORT_GIT, "https://host/repo",
					"release/v1.2", DIGEST_LOWER,
					"valid reference with slash and digest");

	/* Invalid ref with valid digest still reports invalid reference. */
	test_copy(input, "https://host/repo@bad..ref#sha256=");
	test_append(input, DIGEST_LOWER);
	expect_parse_error(input, FUN_DEP_SPEC_ERR_INVALID_REFERENCE,
					   "invalid ref with valid digest");

	test_pass("Reference validation");
}

/* ─── Task 2.5: default names ────────────────────────────────────── */

static void test_default_names(void)
{
	/* Names from every source kind. */
	expect_default_name("github://owner/tool@latest", "tool", "github name");
	expect_default_name("https://host/org/my-lib.git@main", "my-lib",
						"https name strips .git");
	expect_default_name("http://host/org/app", "app", "http name");
	expect_default_name("ssh://git@host/user/repo.git", "repo",
						"ssh userinfo name");
	expect_default_name("git://host/user/lib.git", "lib", "git name");
	expect_default_name("git+file://../local-lib", "local-lib",
						"git+file name");
	expect_default_name("file://C:\\libs\\shared", "shared", "file drive name");

	/* Trailing separators are ignored. */
	expect_default_name("file://../shared/", "shared", "file trailing slash");
	expect_default_name("https://host/org/my-lib.git/", "my-lib",
						"https trailing slash");
	expect_default_name("file://C:\\libs\\shared\\", "shared",
						"file trailing backslash");
	expect_default_name("git+file://../local-lib/", "local-lib",
						"git+file trailing slash");
	expect_default_name("file://..\\shared/", "shared",
						"mixed separators before trailing slash");

	/* Unavailable names. */
	expect_no_default_name("file:///", "file root no name");
	expect_no_default_name("file://../", "file parent dir trailing slash");
	expect_no_default_name("file://.", "file dot no name");
	expect_no_default_name("file://..", "file dot dot no name");
	expect_no_default_name("file://C:/", "file drive root no name");
	expect_no_default_name("file://C:", "file bare drive no name");
	expect_no_default_name("file://c:", "file lowercase bare drive no name");
	expect_no_default_name("file://C:\\", "file drive backslash root no name");
	expect_no_default_name("file://.git", "file dot git no name");
	expect_no_default_name("github://owner/.", "github dot no name");
	expect_no_default_name("github://owner/..", "github dot dot no name");
	expect_no_default_name("github://owner/.git", "github dot git no name");
	expect_no_default_name("https://host", "https empty path no name");
	expect_no_default_name("ssh://git@host", "ssh pathless userinfo no name");
	expect_no_default_name("https://host/", "https slash path no name");
	expect_no_default_name("https://host/.", "https dot no name");
	expect_no_default_name("https://host/..", "https dot dot no name");
	expect_no_default_name("git+file://../.", "git+file dot no name");

	/* Single, case-sensitive .git removal. */
	expect_default_name("file://repo.git.git", "repo.git",
						"only one .git removed");
	expect_default_name("file://lib.GIT", "lib.GIT",
						"uppercase .GIT preserved");
	expect_default_name("file://repo.git", "repo", "single .git removed");
	expect_default_name("file://dir.git/file.git/", "file",
						"directory .git not stripped only component");
	expect_default_name("github://owner/tool.git", "tool",
						"github .git stripped");

	/* Both separators, case, and percent bytes preserved. */
	expect_default_name("file://dir/sub\\name", "name", "mixed separators");
	expect_default_name("file://C:\\libs\\my%20lib", "my%20lib",
						"no percent decoding");
	expect_default_name("file://C:\\libs\\MyLib.GIT", "MyLib.GIT",
						"case preserved");
	expect_default_name("file://../shared@v1", "shared@v1",
						"file at sign kept in name");
	expect_default_name("file:///opt/my-lib-1.0", "my-lib-1.0",
						"dots inside name preserved");
	expect_default_name("https://host/org/my-lib.git/", "my-lib",
						"https path component after trailing slash");

	test_pass("Default names");
}

/* ─── Task 2.6: default name result handling ─────────────────────── */

static void test_default_name_results(void)
{
	FunDepSpec spec;
	FunDepSpecError error = fun_dep_spec_parse("github://owner/tool", &spec);
	test_check(error == FUN_DEP_SPEC_OK, "default name result setup",
			   "parse failed");

	/* Success: NUL-terminated output, length excludes NUL. */
	char output[64];
	test_fill(output, sizeof(output), 0x7F);
	size_t length = 999;
	FunDepSpecNameResult result =
		fun_dep_spec_default_name(&spec, output, sizeof(output), &length);
	test_check(result == FUN_DEP_SPEC_NAME_OK && length == 4 &&
				   test_bytes_equal(output, "tool", 4) && output[4] == '\0',
			   "default name success", "name or length wrong");

	/* Exact size succeeds; one byte short fails without truncation. */
	test_fill(output, sizeof(output), 0x7F);
	length = 999;
	result = fun_dep_spec_default_name(&spec, output, 5, &length);
	test_check(result == FUN_DEP_SPEC_NAME_OK && length == 4 &&
				   test_bytes_equal(output, "tool", 4) && output[4] == '\0',
			   "default name exact buffer size", "exact size failed");

	test_fill(output, sizeof(output), 0x7F);
	length = 999;
	result = fun_dep_spec_default_name(&spec, output, 4, &length);
	test_check(result == FUN_DEP_SPEC_NAME_BUFFER_TOO_SMALL && length == 4 &&
				   test_buffer_filled(output, sizeof(output), 0x7F),
			   "default name too small buffer size",
			   "truncated or wrong length");

	test_fill(output, sizeof(output), 0x7F);
	length = 999;
	result = fun_dep_spec_default_name(&spec, output, 1, &length);
	test_check(result == FUN_DEP_SPEC_NAME_BUFFER_TOO_SMALL && length == 4 &&
				   test_buffer_filled(output, sizeof(output), 0x7F),
			   "default name too small buffer 1", "truncated or wrong length");

	test_fill(output, sizeof(output), 0x7F);
	length = 999;
	result = fun_dep_spec_default_name(&spec, output, 0, &length);
	test_check(result == FUN_DEP_SPEC_NAME_BUFFER_TOO_SMALL && length == 4 &&
				   test_buffer_filled(output, sizeof(output), 0x7F),
			   "default name too small buffer 0",
			   "wrote output or wrong length");

	/* Length query with NULL output and zero size. */
	length = 999;
	result = fun_dep_spec_default_name(&spec, NULL, 0, &length);
	test_check(result == FUN_DEP_SPEC_NAME_BUFFER_TOO_SMALL && length == 4,
			   "default name length query available",
			   "expected BUFFER_TOO_SMALL with length 4");

	/* Unavailable result reports length zero and writes nothing. */
	FunDepSpec none_spec;
	error = fun_dep_spec_parse("file:///", &none_spec);
	test_check(error == FUN_DEP_SPEC_OK, "default name unavailable setup",
			   "parse failed");
	test_fill(output, sizeof(output), 0x7F);
	length = 999;
	result =
		fun_dep_spec_default_name(&none_spec, output, sizeof(output), &length);
	test_check(result == FUN_DEP_SPEC_NAME_NONE && length == 0 &&
				   test_buffer_filled(output, sizeof(output), 0x7F),
			   "default name unavailable",
			   "expected NONE length 0 with no writes");

	length = 999;
	result = fun_dep_spec_default_name(&none_spec, NULL, 0, &length);
	test_check(result == FUN_DEP_SPEC_NAME_NONE && length == 0,
			   "default name unavailable length query",
			   "expected NONE length 0");

	/* Null arguments. */
	test_fill(output, sizeof(output), 0x7F);
	length = 999;
	result = fun_dep_spec_default_name(NULL, output, sizeof(output), &length);
	test_check(result == FUN_DEP_SPEC_NAME_NULL_ARGUMENT,
			   "default name null spec", "expected NULL_ARGUMENT");

	result = fun_dep_spec_default_name(&spec, output, sizeof(output), NULL);
	test_check(result == FUN_DEP_SPEC_NAME_NULL_ARGUMENT,
			   "default name null output_length", "expected NULL_ARGUMENT");

	result = fun_dep_spec_default_name(&spec, NULL, 8, &length);
	test_check(result == FUN_DEP_SPEC_NAME_NULL_ARGUMENT,
			   "default name null output with nonzero size",
			   "expected NULL_ARGUMENT");

	result = fun_dep_spec_default_name(NULL, output, sizeof(output), NULL);
	test_check(result == FUN_DEP_SPEC_NAME_NULL_ARGUMENT,
			   "default name all null", "expected NULL_ARGUMENT");

	result = fun_dep_spec_default_name(&none_spec, NULL, 8, &length);
	test_check(result == FUN_DEP_SPEC_NAME_NULL_ARGUMENT,
			   "default name null output checked before none",
			   "expected NULL_ARGUMENT");

	test_pass("Default name result handling");
}

/* ─── Task 3.1: canonical rendering ──────────────────────────────── */

static void test_render(void)
{
	static const char *const roundtrip_inputs[] = {
		"github://owner/repo",
		"github://owner/repo@v0.3.1",
		"https://github.com/user/lib.git@main",
		"https://host/repo",
		"http://host/lib",
		"ssh://host/lib@v1",
		"ssh://git@host/user/lib.git",
		"ssh://git@host/user/lib.git@release-1",
		"git://host/user/lib.git",
		"git+file://../local-lib@main",
		"git+file://C:/work/local-lib@v2",
		"file://../shared",
		"file:///opt/shared",
		"file://C:\\libs\\shared",
		"file://\\\\server\\share\\shared",
		"file://../shared@v1",
	};
	for (int i = 0; i < 16; i++)
		expect_roundtrip(roundtrip_inputs[i], roundtrip_inputs[i],
						 "round-trip accepted form");

	char input[400];
	test_copy(input, "github://nebojsa-simic/fundamental@v0.3.1#sha256=");
	test_append(input, DIGEST_LOWER);
	expect_roundtrip(input, input, "round-trip github with ref and digest");

	test_copy(input, "git+file://\\\\server\\share\\local-lib#sha256=");
	test_append(input, DIGEST_LOWER);
	expect_roundtrip(input, input, "round-trip git+file UNC with digest");

	test_copy(input, "file://../shared#sha256=");
	test_append(input, DIGEST_LOWER);
	expect_roundtrip(input, input, "round-trip file with digest");

	/* Uppercase digest renders lowercase, all other bytes unchanged. */
	const char *upper_input =
		"github://owner/repo@v1#sha256="
		"0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";
	const char *lower_expected =
		"github://owner/repo@v1#sha256="
		"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
	expect_roundtrip(upper_input, lower_expected,
					 "render uppercase digest lowercase");

	/* Buffer too small: no partial output, exact error and required length. */
	FunDepSpec spec;
	const char *small_input = "github://owner/repo@main";
	FunDepSpecError error = fun_dep_spec_parse(small_input, &spec);
	test_check(error == FUN_DEP_SPEC_OK, "render buffer test setup",
			   "parse failed");
	size_t full_length = test_strlen(small_input);
	expect_render_buffer_too_small(small_input, full_length, full_length,
								   "render buffer missing terminator");
	expect_render_buffer_too_small(small_input, 0, full_length,
								   "render zero-size buffer");
	expect_render_buffer_too_small(small_input, 1, full_length,
								   "render one-byte buffer");

	char output[512];
	test_fill(output, sizeof(output), 0x7F);
	size_t output_length = 999;
	error = fun_dep_spec_render(&spec, output, full_length + 1, &output_length);
	test_check(error == FUN_DEP_SPEC_OK && output_length == full_length &&
				   test_bytes_equal(output, small_input, full_length + 1),
			   "render exact buffer size", "render exact size failed");

	const char *digest_input =
		"https://host/lib@v1#sha256="
		"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
	size_t digest_full_length = test_strlen(digest_input);
	expect_render_buffer_too_small(digest_input, digest_full_length,
								   digest_full_length,
								   "render digest buffer too small");

	/* Null arguments for parse and render. */
	FunDepSpec parsed;
	error = fun_dep_spec_parse(NULL, &parsed);
	test_check(error == FUN_DEP_SPEC_ERR_NULL_ARGUMENT, "parse null input",
			   "expected NULL_ARGUMENT");
	error = fun_dep_spec_parse("github://owner/repo", NULL);
	test_check(error == FUN_DEP_SPEC_ERR_NULL_ARGUMENT, "parse null out",
			   "expected NULL_ARGUMENT");
	error = fun_dep_spec_parse(NULL, NULL);
	test_check(error == FUN_DEP_SPEC_ERR_NULL_ARGUMENT, "parse null both",
			   "expected NULL_ARGUMENT");

	error = fun_dep_spec_render(NULL, output, sizeof(output), &output_length);
	test_check(error == FUN_DEP_SPEC_ERR_NULL_ARGUMENT, "render null spec",
			   "expected NULL_ARGUMENT");
	error = fun_dep_spec_render(&spec, output, sizeof(output), NULL);
	test_check(error == FUN_DEP_SPEC_ERR_NULL_ARGUMENT,
			   "render null output_length", "expected NULL_ARGUMENT");
	error = fun_dep_spec_render(&spec, NULL, 8, &output_length);
	test_check(error == FUN_DEP_SPEC_ERR_NULL_ARGUMENT,
			   "render null output with nonzero size",
			   "expected NULL_ARGUMENT");
	output_length = 999;
	error = fun_dep_spec_render(&spec, NULL, 0, &output_length);
	test_check(error == FUN_DEP_SPEC_ERR_BUFFER_TOO_SMALL &&
				   output_length == full_length,
			   "render null output length query",
			   "expected BUFFER_TOO_SMALL with required length");

	test_pass("Canonical rendering");
}

/* ─── Task 3.2: purity and platform independence ─────────────────── */

static void test_purity_and_platform(void)
{
	/* Nonexistent path and unverified digest parse and render successfully. */
	const char *zero_digest =
		"0000000000000000000000000000000000000000000000000000000000000000";
	char input[320];
	test_copy(input, "file://../does-not-exist#sha256=");
	test_append(input, zero_digest);
	expect_parse_ok(input, FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file://../does-not-exist",
					NULL, zero_digest,
					"nonexistent path with unverified zero digest");
	expect_default_name(input, "does-not-exist",
						"nonexistent path default name");
	expect_roundtrip(input, input, "nonexistent path round-trip with digest");
	expect_parse_ok("file://../does-not-exist", FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file://../does-not-exist",
					NULL, NULL, "nonexistent path without digest");

	/* Windows drive path: identical bytes, ref, transport, and name. */
	expect_parse_ok("file://C:\\libs\\shared", FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file://C:\\libs\\shared",
					NULL, NULL, "Windows drive path parsed identically");
	expect_default_name("file://C:\\libs\\shared", "shared",
						"Windows drive path default name");
	expect_roundtrip("file://C:\\libs\\shared", "file://C:\\libs\\shared",
					 "Windows drive path round-trip");
	expect_parse_ok("file://C:/libs/shared", FUN_DEP_SPEC_SCHEME_FILE,
					FUN_DEP_SPEC_TRANSPORT_FILE, "file://C:/libs/shared", NULL,
					NULL, "Windows drive slash path parsed identically");
	expect_default_name("file://C:/libs/shared", "shared",
						"Windows drive slash path default name");

	/* Windows UNC git+file path with reference. */
	expect_parse_ok("git+file://\\\\server\\share\\repo@v1",
					FUN_DEP_SPEC_SCHEME_GIT_FILE, FUN_DEP_SPEC_TRANSPORT_GIT,
					"git+file://\\\\server\\share\\repo", "v1", NULL,
					"UNC git+file path parsed identically");
	expect_default_name("git+file://\\\\server\\share\\repo@v1", "repo",
						"UNC git+file path default name");
	expect_roundtrip("git+file://\\\\server\\share\\repo@v1",
					 "git+file://\\\\server\\share\\repo@v1",
					 "UNC git+file path round-trip");

	/* Windows UNC file path. */
	expect_parse_ok("file://\\\\server\\share\\shared",
					FUN_DEP_SPEC_SCHEME_FILE, FUN_DEP_SPEC_TRANSPORT_FILE,
					"file://\\\\server\\share\\shared", NULL, NULL,
					"UNC file path parsed identically");
	expect_default_name("file://\\\\server\\share\\shared", "shared",
						"UNC file path default name");

	test_pass("Purity and platform independence");
}

/* ─── Main ───────────────────────────────────────────────────────── */

static int run_tests(void)
{
	fun_console_write_line("Running dependency-spec tests:");

	test_error_messages();
	test_scheme_classification();
	test_digest();
	test_payload_and_transport();
	test_reference_validation();
	test_default_names();
	test_default_name_results();
	test_render();
	test_purity_and_platform();

	fun_console_write("Total checks: ");
	test_write_count(g_checks);

	if (g_failures == 0) {
		fun_console_write_line("All dependency-spec tests passed!");
		return 0;
	}
	fun_console_write_line("Dependency-spec tests FAILED");
	return 1;
}

#ifdef _WIN32
int cli_main(int argc, const char **argv)
{
	(void)argc;
	(void)argv;
	return run_tests();
}
#else
int main(void)
{
	return run_tests();
}
#endif
