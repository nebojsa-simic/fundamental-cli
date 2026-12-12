#include "fun/vendor.h"

#include "fundamental/archive/archive.h"
#include "fundamental/async/async.h"
#include "fundamental/compression/compression.h"
#include "fundamental/console/console.h"
#include "fundamental/dns/dns.h"
#include "fundamental/error/error.h"
#include "fundamental/file/file.h"
#include "fundamental/filesystem/filesystem.h"
#include "fundamental/filesystem/path.h"
#include "fundamental/http/http.h"
#include "fundamental/json/json.h"
#include "fundamental/memory/memory.h"
#include "fundamental/network/network.h"
#include "fundamental/string/string.h"

#define API_HOST "api.github.com"
#define API_PATH "/repos/nebojsa-simic/fundamental/releases/latest"
#define CODELOAD_HOST "codeload.github.com"
#define CODELOAD_PATH_PREFIX "/nebojsa-simic/fundamental/tar.gz/refs/tags/"

#define API_BODY_CAP (256 * 1024)
#define TARBALL_CAP (16 * 1024 * 1024)
#define TAG_CAP 256
#define VENDOR_DIR "vendor/fundamental"
#define USER_AGENT "fun-cli"

static AsyncResult http_get_retry(const HttpGet *request, void *body,
								  size_t capacity, HttpResponse *response,
								  int timeout_ms, int attempts)
{
	AsyncResult result = fun_http_get(request, body, capacity, response);
	fun_async_await(&result, timeout_ms);

	for (int i = 1; i < attempts && result.status != ASYNC_COMPLETED; i++) {
		result = fun_http_get(request, body, capacity, response);
		fun_async_await(&result, timeout_ms);
	}

	return result;
}

static int starts_with(StringWithLength view, const char *prefix)
{
	size_t prefix_length = 0;
	while (prefix[prefix_length] != '\0')
		prefix_length++;

	if (view.length < prefix_length)
		return 0;

	for (size_t i = 0; i < prefix_length; i++) {
		if (view.data[i] != prefix[i])
			return 0;
	}

	return 1;
}

static bool archive_filter(StringWithLength path, void *context)
{
	(void)context;
	return starts_with(path, "arch/") || starts_with(path, "include/") ||
		   starts_with(path, "src/");
}

static ErrorResult archive_map(StringWithLength alternate_name,
							   StringWithLength name, OutputString output,
							   size_t output_size, void *context)
{
	(void)context;

	StringWithLength selected =
		(alternate_name.data != NULL && alternate_name.length > 0) ?
			alternate_name :
			name;

	size_t slash = 0;
	while (slash < selected.length && selected.data[slash] != '/')
		slash++;

	if (slash >= selected.length) {
		output[0] = '\0';
		return ERROR_RESULT_NO_ERROR;
	}

	slash++;
	size_t rest = selected.length - slash;
	if (rest >= output_size)
		return ERROR_RESULT_BUFFER_TOO_SMALL;

	for (size_t i = 0; i < rest; i++)
		output[i] = selected.data[slash + i];
	output[rest] = '\0';

	return ERROR_RESULT_NO_ERROR;
}

static int ensure_vendor_dir(void)
{
	char buffer[256];
	const char *components[32];
	Path path = { .components = components,
				  .count = 0,
				  .is_absolute = false,
				  .capacity = 32 };

	ErrorResult parsed =
		fun_path_from_cstr(VENDOR_DIR, buffer, sizeof(buffer), &path);
	if (fun_error_is_error(parsed))
		return 1;

	ErrorResult created = fun_filesystem_create_directory(path);
	if (fun_error_is_error(created))
		return 1;

	return 0;
}

static int write_version_file(const char *tag)
{
	char version[TAG_CAP + 2];
	size_t length = 0;

	while (tag[length] != '\0' && length < TAG_CAP + 1) {
		version[length] = tag[length];
		length++;
	}

	version[length] = '\n';
	length++;

	AsyncResult result = fun_write_memory_to_file((Write){
		.file_path = VENDOR_DIR "/VERSION",
		.input = (Memory)version,
		.bytes_to_write = length,
		.offset = 0,
	});
	fun_async_await(&result, -1);

	if (result.status != ASYNC_COMPLETED)
		return 1;

	return 0;
}

int fun_vendor_fundamental(void)
{
	int status = 1;
	Memory api_body = NULL;
	Memory tarball = NULL;
	Memory tar_data = NULL;
	char tag[TAG_CAP];
	char path[512];

	tag[0] = '\0';

	fun_console_write_line("Fetching latest fundamental release...");

	NetworkAddressResult api_address = fun_dns_resolve(API_HOST, 443);
	if (fun_error_is_error(api_address.error)) {
		fun_console_error_line("Error: could not resolve api.github.com");
		goto cleanup;
	}

	MemoryResult api_alloc = fun_memory_allocate(API_BODY_CAP);
	if (fun_error_is_error(api_alloc.error)) {
		fun_console_error_line("Error: out of memory");
		goto cleanup;
	}
	api_body = api_alloc.value;

	HttpGet api_request = {
		.address = api_address.value,
		.host = API_HOST,
		.path = API_PATH,
		.user_agent = USER_AGENT,
		.extra_headers = NULL,
		.use_tls = 1,
	};
	HttpResponse api_response;
	AsyncResult api_result = http_get_retry(
		&api_request, api_body, API_BODY_CAP, &api_response, 30000, 6);

	if (api_result.status != ASYNC_COMPLETED) {
		char message[192];
		StringTemplateParam params[] = {
			{ .key = (String) "code",
			  .value = { .intValue = (int64_t)api_result.error.code } },
			{ .key = (String) "msg",
			  .value = { .stringValue = api_result.error.message != NULL ?
											api_result.error.message :
											"unknown error" } },
		};
		fun_string_template("Error: failed to fetch release metadata (#{code} "
							"${msg})",
							params, 2, message, sizeof(message));
		fun_console_error_line(message);
		goto cleanup;
	}
	if (api_response.status_code != 200) {
		fun_console_error_line(
			"Error: no fundamental release found (create a release first)");
		goto cleanup;
	}

	ErrorResult tag_result =
		fun_json_query_string((String)api_body, api_response.body_length,
							  "tag_name", tag, sizeof(tag));
	if (fun_error_is_error(tag_result) || tag[0] == '\0') {
		fun_console_error_line("Error: release metadata missing tag_name");
		goto cleanup;
	}

	fun_console_write("Latest release: ");
	fun_console_write_line(tag);

	fun_memory_free(&api_body);

	voidResult joined =
		fun_string_join(CODELOAD_PATH_PREFIX, tag, path, sizeof(path));
	if (fun_error_is_error(joined.error)) {
		fun_console_error_line("Error: release tag too long");
		goto cleanup;
	}

	fun_console_write_line("Downloading source archive...");

	NetworkAddressResult tarball_address = fun_dns_resolve(CODELOAD_HOST, 443);
	if (fun_error_is_error(tarball_address.error)) {
		fun_console_error_line("Error: could not resolve codeload.github.com");
		goto cleanup;
	}

	MemoryResult tarball_alloc = fun_memory_allocate(TARBALL_CAP);
	if (fun_error_is_error(tarball_alloc.error)) {
		fun_console_error_line("Error: out of memory");
		goto cleanup;
	}
	tarball = tarball_alloc.value;

	HttpGet tarball_request = {
		.address = tarball_address.value,
		.host = CODELOAD_HOST,
		.path = path,
		.user_agent = USER_AGENT,
		.extra_headers = NULL,
		.use_tls = 1,
	};
	HttpResponse tarball_response;
	AsyncResult tarball_result = http_get_retry(
		&tarball_request, tarball, TARBALL_CAP, &tarball_response, 30000, 6);

	if (tarball_result.status != ASYNC_COMPLETED) {
		char message[192];
		StringTemplateParam params[] = {
			{ .key = (String) "code",
			  .value = { .intValue = (int64_t)tarball_result.error.code } },
			{ .key = (String) "msg",
			  .value = { .stringValue = tarball_result.error.message != NULL ?
											tarball_result.error.message :
											"unknown error" } },
		};
		fun_string_template("Error: failed to download source archive "
							"(#{code} ${msg})",
							params, 2, message, sizeof(message));
		fun_console_error_line(message);
		goto cleanup;
	}
	if (tarball_response.status_code != 200) {
		fun_console_error_line("Error: source archive download failed");
		goto cleanup;
	}
	if (tarball_response.truncated) {
		fun_console_error_line("Error: source archive too large");
		goto cleanup;
	}

	size_tResult tar_size = fun_compression_uncompressed_size(
		FUN_COMPRESSION_GZIP, (const uint8_t *)tarball,
		tarball_response.body_length);
	if (fun_error_is_error(tar_size.error)) {
		fun_console_error_line("Error: could not read source archive size");
		goto cleanup;
	}

	MemoryResult tar_alloc = fun_memory_allocate(tar_size.value);
	if (fun_error_is_error(tar_alloc.error)) {
		fun_console_error_line("Error: out of memory");
		goto cleanup;
	}
	tar_data = tar_alloc.value;

	size_tResult tar_length = fun_compression_decompress(
		FUN_COMPRESSION_GZIP, (const uint8_t *)tarball,
		tarball_response.body_length, (uint8_t *)tar_data, tar_size.value);
	if (fun_error_is_error(tar_length.error)) {
		fun_console_error_line("Error: could not decompress source archive");
		goto cleanup;
	}

	FunArchiveTarReader tar_reader;
	ErrorResult tar_init =
		fun_archive_tar_init(&tar_reader, tar_data, tar_length.value);
	if (fun_error_is_error(tar_init)) {
		fun_console_error_line("Error: could not parse source archive");
		goto cleanup;
	}

	if (ensure_vendor_dir() != 0) {
		fun_console_error_line("Error: could not create vendor directory");
		goto cleanup;
	}

	FunArchiveReader archive_reader = fun_archive_tar_reader(&tar_reader);
	FunArchiveExtractOptions options = {
		.target_directory = VENDOR_DIR,
		.map_path = archive_map,
		.map_context = NULL,
		.filter = archive_filter,
		.filter_context = NULL,
	};
	FunArchiveStats stats = { 0 };
	ErrorResult extracted =
		fun_archive_extract(&archive_reader, &options, &stats);
	if (fun_error_is_error(extracted)) {
		fun_console_error_line("Error: failed to extract source archive");
		goto cleanup;
	}

	if (write_version_file(tag) != 0) {
		fun_console_error_line("Error: could not write VERSION file");
		goto cleanup;
	}

	{
		char summary[192];
		StringTemplateParam params[] = {
			{ .key = (String) "files",
			  .value = { .intValue = (int64_t)stats.files } },
			{ .key = (String) "dirs",
			  .value = { .intValue = (int64_t)stats.directories } },
			{ .key = (String) "bytes",
			  .value = { .intValue = (int64_t)stats.bytes_written } },
		};
		fun_string_template(
			"Vendored #{files} files, #{dirs} dirs, #{bytes} bytes", params, 3,
			summary, sizeof(summary));
		fun_console_write_line(summary);
	}

	fun_console_write_line("Fundamental vendored successfully.");
	status = 0;

cleanup:
	fun_memory_free(&api_body);
	fun_memory_free(&tarball);
	fun_memory_free(&tar_data);
	return status;
}