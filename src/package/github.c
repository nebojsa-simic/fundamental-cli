#include "package/github_internal.h"

#include <stdint.h>

#include "fundamental/archive/archive.h"
#include "fundamental/compression/compression.h"
#include "fundamental/crypto/crypto.h"
#include "fundamental/dns/dns.h"
#include "fundamental/error/error.h"
#include "fundamental/http/http.h"
#include "fundamental/json/json.h"
#include "fundamental/memory/memory.h"
#include "fundamental/network/network.h"
#include "fundamental/string/string.h"
#include "package/spec_internal.h"

#define GITHUB_HOST_API "api.github.com"
#define GITHUB_HOST_CODELOAD "codeload.github.com"
#define GITHUB_USER_AGENT "fun-cli"
/* Sized above the worst-case validated request including owner/repo segments:
 * tag archive = "/" + 255 + "/" + 255 + len("/tar.gz/refs/tags/") +
 * 3*255 bytes of percent-encoded tag (1295 content bytes plus NUL). */
#define GITHUB_REQUEST_PATH_MAX 2048

static void github_free_memory(void *pointer)
{
	if (pointer == NULL)
		return;
	Memory memory = pointer;
	fun_memory_free(&memory);
}

static int github_bytes_equal(const char *left, const char *right,
							  size_t length)
{
	for (size_t i = 0; i < length; i++) {
		if (left[i] != right[i])
			return 0;
	}
	return 1;
}

static int github_is_hex_digit(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
		   (c >= 'A' && c <= 'F');
}

static char github_ascii_lower(char c)
{
	if (c >= 'A' && c <= 'Z')
		return (char)(c - 'A' + 'a');
	return c;
}

static unsigned char github_hex_value(char c)
{
	if (c >= '0' && c <= '9')
		return (unsigned char)(c - '0');
	if (c >= 'a' && c <= 'f')
		return (unsigned char)(c - 'a' + 10);
	return (unsigned char)(c - 'A' + 10);
}

static FunPackageGithubError github_map_copy_error(FunPackageCopyError error)
{
	switch (error) {
	case FUN_PACKAGE_COPY_OK:
		return FUN_PACKAGE_GITHUB_OK;
	case FUN_PACKAGE_COPY_ERR_NULL_ARGUMENT:
		return FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT;
	case FUN_PACKAGE_COPY_ERR_INVALID_NAME:
		return FUN_PACKAGE_GITHUB_ERR_INVALID_NAME;
	case FUN_PACKAGE_COPY_ERR_INVALID_PATH:
		return FUN_PACKAGE_GITHUB_ERR_INVALID_PATH;
	case FUN_PACKAGE_COPY_ERR_PATH_TOO_LONG:
		return FUN_PACKAGE_GITHUB_ERR_PATH_TOO_LONG;
	case FUN_PACKAGE_COPY_ERR_DESTINATION_INVALID:
		return FUN_PACKAGE_GITHUB_ERR_INVALID_DESTINATION;
	case FUN_PACKAGE_COPY_ERR_OUT_OF_MEMORY:
		return FUN_PACKAGE_GITHUB_ERR_OUT_OF_MEMORY;
	case FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED:
		return FUN_PACKAGE_GITHUB_ERR_ROLLBACK_FAILED;
	default:
		return FUN_PACKAGE_GITHUB_ERR_IO;
	}
}

/* ─── Pure validation and request path construction ─────────────── */

typedef struct {
	const char *owner;
	size_t owner_length;
	const char *repo;
	size_t repo_length;
} GithubSlug;

static int github_segment_allowed(const char *segment, size_t length)
{
	if (length == 0 || length > 255)
		return 0;
	if ((length == 1 && segment[0] == '.') ||
		(length == 2 && segment[0] == '.' && segment[1] == '.'))
		return 0;
	for (size_t i = 0; i < length; i++) {
		char c = segment[i];
		int allowed = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
					  (c >= '0' && c <= '9') || c == '.' || c == '_' ||
					  c == '-';
		if (!allowed)
			return 0;
	}
	return 1;
}

static FunPackageGithubError github_validate_spec(const FunDepSpec *spec,
												  GithubSlug *slug)
{
	if (spec->transport != FUN_DEP_SPEC_TRANSPORT_GITHUB_RELEASE ||
		spec->scheme != FUN_DEP_SPEC_SCHEME_GITHUB)
		return FUN_PACKAGE_GITHUB_ERR_UNSUPPORTED_TRANSPORT;
	if (spec->source == NULL || spec->source_length < 9)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	if (!github_bytes_equal(spec->source, "github://", 9))
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	const char *payload = spec->source + 9;
	size_t payload_length = spec->source_length - 9;
	size_t slash = 0;
	while (slash < payload_length && payload[slash] != '/')
		slash++;
	if (slash == 0 || slash >= payload_length)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	size_t owner_length = slash;
	const char *owner = payload;
	const char *repo = payload + slash + 1;
	size_t repo_length = payload_length - slash - 1;
	if (repo_length == 0)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	for (size_t i = 0; i < repo_length; i++) {
		if (repo[i] == '/')
			return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	}
	if (!github_segment_allowed(owner, owner_length) ||
		!github_segment_allowed(repo, repo_length))
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;

	if (spec->has_ref != 0 && spec->has_ref != 1)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	if (spec->has_ref == 1) {
		if (spec->ref == NULL || spec->ref_length == 0 ||
			spec->ref_length > 255)
			return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
		if (!fun_dep_spec_reference_format_valid(spec->ref, spec->ref_length))
			return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	} else if (spec->ref_length != 0) {
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	}

	if (spec->has_digest) {
		for (size_t i = 0; i < 64; i++) {
			char c = spec->digest[i];
			if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
				return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
		}
	}

	slug->owner = owner;
	slug->owner_length = owner_length;
	slug->repo = repo;
	slug->repo_length = repo_length;
	return FUN_PACKAGE_GITHUB_OK;
}

static int github_ref_is_commit(const char *ref, size_t length)
{
	if (length != 40)
		return 0;
	for (size_t i = 0; i < length; i++) {
		if (!github_is_hex_digit(ref[i]))
			return 0;
	}
	return 1;
}

static int github_ref_is_latest(const char *ref, size_t length)
{
	return length == 6 && github_bytes_equal(ref, "latest", 6);
}

static FunPackageGithubError
github_build_metadata_path(const GithubSlug *slug, char *path, size_t path_size)
{
	size_t pos = 0;
	const char *prefix = "/repos/";
	for (size_t i = 0; prefix[i] != '\0'; i++) {
		if (pos + 1 >= path_size)
			return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
		path[pos++] = prefix[i];
	}
	if (pos + slug->owner_length + 1 >= path_size)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	for (size_t i = 0; i < slug->owner_length; i++)
		path[pos++] = slug->owner[i];
	path[pos++] = '/';
	if (pos + slug->repo_length >= path_size)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	for (size_t i = 0; i < slug->repo_length; i++)
		path[pos++] = slug->repo[i];
	const char *suffix = "/releases/latest";
	for (size_t i = 0; suffix[i] != '\0'; i++) {
		if (pos + 1 >= path_size)
			return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
		path[pos++] = suffix[i];
	}
	path[pos] = '\0';
	return FUN_PACKAGE_GITHUB_OK;
}

static FunPackageGithubError
github_build_archive_prefix_path(const GithubSlug *slug, char *path,
								 size_t path_size, size_t *pos_out)
{
	size_t pos = 0;
	if (path_size < 2)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	path[pos++] = '/';
	if (pos + slug->owner_length + 1 >= path_size)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	for (size_t i = 0; i < slug->owner_length; i++)
		path[pos++] = slug->owner[i];
	path[pos++] = '/';
	if (pos + slug->repo_length + 7 >= path_size)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	for (size_t i = 0; i < slug->repo_length; i++)
		path[pos++] = slug->repo[i];
	const char *suffix = "/tar.gz";
	for (size_t i = 0; suffix[i] != '\0'; i++)
		path[pos++] = suffix[i];
	path[pos] = '\0';
	*pos_out = pos;
	return FUN_PACKAGE_GITHUB_OK;
}

static FunPackageGithubError
github_build_commit_path(const GithubSlug *slug, const char *ref,
						 size_t ref_length, char *path, size_t path_size)
{
	size_t pos = 0;
	FunPackageGithubError error =
		github_build_archive_prefix_path(slug, path, path_size, &pos);
	if (error != FUN_PACKAGE_GITHUB_OK)
		return error;
	if (pos + 1 >= path_size)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	path[pos++] = '/';
	if (pos + ref_length >= path_size)
		return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
	for (size_t i = 0; i < ref_length; i++)
		path[pos++] = github_ascii_lower(ref[i]);
	path[pos] = '\0';
	return FUN_PACKAGE_GITHUB_OK;
}

static FunPackageGithubError github_build_tag_path(const GithubSlug *slug,
												   const char *ref,
												   size_t ref_length,
												   char *path, size_t path_size)
{
	static const char hex_digits[] = "0123456789ABCDEF";
	size_t pos = 0;
	FunPackageGithubError error =
		github_build_archive_prefix_path(slug, path, path_size, &pos);
	if (error != FUN_PACKAGE_GITHUB_OK)
		return error;
	const char *tag_prefix = "/refs/tags/";
	for (size_t i = 0; tag_prefix[i] != '\0'; i++) {
		if (pos + 1 >= path_size)
			return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
		path[pos++] = tag_prefix[i];
	}
	for (size_t i = 0; i < ref_length; i++) {
		unsigned char c = (unsigned char)ref[i];
		int literal = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
					  (c >= '0' && c <= '9') || c == '-' || c == '.' ||
					  c == '_' || c == '/';
		if (literal) {
			if (pos + 1 >= path_size)
				return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
			path[pos++] = (char)c;
		} else {
			if (pos + 3 >= path_size)
				return FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC;
			path[pos++] = '%';
			path[pos++] = hex_digits[(c >> 4) & 0x0F];
			path[pos++] = hex_digits[c & 0x0F];
		}
	}
	path[pos] = '\0';
	return FUN_PACKAGE_GITHUB_OK;
}

/* ─── Default transport operations ──────────────────────────────── */

static FunPackageGithubError
github_default_http_get(const char *host, const char *path, unsigned char *body,
						size_t capacity, size_t *body_length, int *status_code,
						int *truncated)
{
	if (host == NULL || path == NULL || body == NULL || body_length == NULL ||
		status_code == NULL || truncated == NULL)
		return FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT;
	NetworkAddressResult address = fun_dns_resolve(host, 443);
	if (fun_error_is_error(address.error))
		return FUN_PACKAGE_GITHUB_ERR_NETWORK;
	HttpGet request = {
		.address = address.value,
		.host = host,
		.path = path,
		.user_agent = GITHUB_USER_AGENT,
		.extra_headers = NULL,
		.use_tls = 1,
	};
	HttpResponse response;
	AsyncResult result = fun_http_get(&request, body, capacity, &response);
	fun_async_await(&result, FUN_PACKAGE_GITHUB_TIMEOUT_MS);
	if (result.status != ASYNC_COMPLETED)
		return FUN_PACKAGE_GITHUB_ERR_NETWORK;
	size_t length = response.body_length;
	int is_truncated = response.truncated ? 1 : 0;
	if (length > capacity) {
		length = capacity;
		is_truncated = 1;
	}
	*body_length = length;
	*status_code = response.status_code;
	*truncated = is_truncated;
	return FUN_PACKAGE_GITHUB_OK;
}

static const FunPackageGithubOps g_default_github_ops = {
	github_default_http_get,
};

const FunPackageGithubOps *fun_package_github_default_ops(void)
{
	return &g_default_github_ops;
}

FunPackageGithubLimits fun_package_github_default_limits(void)
{
	FunPackageGithubLimits limits;
	limits.compressed_max_bytes = FUN_PACKAGE_GITHUB_COMPRESSED_MAX_BYTES;
	limits.decompressed_max_bytes = FUN_PACKAGE_GITHUB_DECOMPRESSED_MAX_BYTES;
	limits.metadata_max_bytes = FUN_PACKAGE_GITHUB_METADATA_MAX_BYTES;
	limits.max_attempts = FUN_PACKAGE_GITHUB_MAX_ATTEMPTS;
	return limits;
}

/* ─── Fetch with bounded retries ────────────────────────────────── */

static FunPackageGithubError
github_http_fetch(const FunPackageGithubOps *ops,
				  const FunPackageGithubLimits *limits, const char *host,
				  const char *path, unsigned char *body, size_t capacity,
				  size_t *body_length, int *status_code, int *truncated)
{
	if (ops == NULL || ops->http_get == NULL)
		return FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT;
	if (limits->max_attempts <= 0)
		return FUN_PACKAGE_GITHUB_ERR_NETWORK;
	for (int attempt = 0; attempt < limits->max_attempts; attempt++) {
		size_t attempt_length = 0;
		int attempt_status = 0;
		int attempt_truncated = 0;
		FunPackageGithubError error =
			ops->http_get(host, path, body, capacity, &attempt_length,
						  &attempt_status, &attempt_truncated);
		if (error == FUN_PACKAGE_GITHUB_ERR_NETWORK)
			continue;
		if (error != FUN_PACKAGE_GITHUB_OK)
			return error;
		if (attempt_length > capacity) {
			attempt_length = capacity;
			attempt_truncated = 1;
		}
		*body_length = attempt_length;
		*status_code = attempt_status;
		*truncated = attempt_truncated;
		return FUN_PACKAGE_GITHUB_OK;
	}
	return FUN_PACKAGE_GITHUB_ERR_NETWORK;
}

/* ─── Metadata resolution ───────────────────────────────────────── */

static FunPackageGithubError github_resolve_latest_tag(
	const FunPackageGithubOps *ops, const FunPackageGithubLimits *limits,
	const char *path, char *tag_out, size_t *tag_length_out)
{
	size_t capacity = limits->metadata_max_bytes;
	MemoryResult allocation = fun_memory_allocate(capacity == 0 ? 1 : capacity);
	if (fun_error_is_error(allocation.error))
		return FUN_PACKAGE_GITHUB_ERR_OUT_OF_MEMORY;
	Memory body = allocation.value;
	size_t body_length = 0;
	int status_code = 0;
	int truncated = 0;
	FunPackageGithubError error = github_http_fetch(
		ops, limits, GITHUB_HOST_API, path, (unsigned char *)body, capacity,
		&body_length, &status_code, &truncated);
	if (error != FUN_PACKAGE_GITHUB_OK) {
		fun_memory_free(&body);
		return error;
	}
	if (truncated || status_code != 200) {
		fun_memory_free(&body);
		return FUN_PACKAGE_GITHUB_ERR_RELEASE_METADATA;
	}
	FunJsonToken token;
	ErrorResult query = fun_json_query((String)body, (uint64_t)body_length,
									   (String) "tag_name", &token);
	if (fun_error_is_error(query) || token.type != FUN_JSON_STRING ||
		token.length == 0 || token.length > FUN_PACKAGE_GITHUB_TAG_MAX_BYTES) {
		fun_memory_free(&body);
		return FUN_PACKAGE_GITHUB_ERR_RELEASE_METADATA;
	}
	char buffer[FUN_PACKAGE_GITHUB_TAG_MAX_BYTES + 2];
	ErrorResult copied =
		fun_json_token_copy_string(&token, buffer, sizeof(buffer));
	if (fun_error_is_error(copied)) {
		fun_memory_free(&body);
		return FUN_PACKAGE_GITHUB_ERR_RELEASE_METADATA;
	}
	size_t tag_length = (size_t)token.length;
	fun_memory_free(&body);
	if (!fun_dep_spec_reference_format_valid(buffer, tag_length))
		return FUN_PACKAGE_GITHUB_ERR_RELEASE_METADATA;
	for (size_t i = 0; i < tag_length; i++)
		tag_out[i] = buffer[i];
	tag_out[tag_length] = '\0';
	*tag_length_out = tag_length;
	return FUN_PACKAGE_GITHUB_OK;
}

/* ─── Archive extraction mapping and filtering ──────────────────── */

static int github_path_has_prefix(StringWithLength path, const char *prefix)
{
	size_t prefix_length = 0;
	while (prefix[prefix_length] != '\0')
		prefix_length++;
	if (path.length < prefix_length)
		return 0;
	for (size_t i = 0; i < prefix_length; i++) {
		if (path.data[i] != prefix[i])
			return 0;
	}
	return 1;
}

static bool github_archive_filter(StringWithLength path, void *context)
{
	(void)context;
	return github_path_has_prefix(path, "arch/") ||
		   github_path_has_prefix(path, "include/") ||
		   github_path_has_prefix(path, "src/");
}

static ErrorResult github_archive_map(StringWithLength alternate_name,
									  StringWithLength name,
									  OutputString output, size_t output_size,
									  void *context)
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

/* ─── Bounded decompression ─────────────────────────────────────── */

static FunPackageGithubError
github_decompress_archive(const unsigned char *archive, size_t archive_length,
						  const FunPackageGithubLimits *limits,
						  unsigned char **output_out, size_t *length_out)
{
	size_tResult hint_result = fun_compression_uncompressed_size(
		FUN_COMPRESSION_GZIP, archive, archive_length);
	if (fun_error_is_error(hint_result.error))
		return FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID;
	size_t hint = hint_result.value;
	if (hint > limits->decompressed_max_bytes)
		return FUN_PACKAGE_GITHUB_ERR_ARCHIVE_TOO_LARGE;
	size_t max_bytes = limits->decompressed_max_bytes;
	size_t first_capacity = hint == 0 ? (max_bytes >= 1 ? 1 : 0) : hint;
	size_t allocation_size = first_capacity == 0 ? 1 : first_capacity;
	MemoryResult allocation = fun_memory_allocate(allocation_size);
	if (fun_error_is_error(allocation.error))
		return FUN_PACKAGE_GITHUB_ERR_OUT_OF_MEMORY;
	Memory buffer = allocation.value;
	size_tResult decompressed = fun_compression_decompress(
		FUN_COMPRESSION_GZIP, archive, archive_length, (unsigned char *)buffer,
		first_capacity);
	if (fun_error_is_error(decompressed.error)) {
		if (decompressed.error.code != ERROR_CODE_BUFFER_TOO_SMALL) {
			fun_memory_free(&buffer);
			return FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID;
		}
		if (first_capacity >= max_bytes) {
			fun_memory_free(&buffer);
			return FUN_PACKAGE_GITHUB_ERR_ARCHIVE_TOO_LARGE;
		}
		size_t retry_size = max_bytes == 0 ? 1 : max_bytes;
		MemoryResult resized = fun_memory_reallocate(buffer, retry_size);
		if (fun_error_is_error(resized.error)) {
			fun_memory_free(&buffer);
			return FUN_PACKAGE_GITHUB_ERR_OUT_OF_MEMORY;
		}
		buffer = resized.value;
		decompressed = fun_compression_decompress(FUN_COMPRESSION_GZIP, archive,
												  archive_length,
												  (unsigned char *)buffer,
												  max_bytes);
		if (fun_error_is_error(decompressed.error)) {
			fun_memory_free(&buffer);
			if (decompressed.error.code == ERROR_CODE_BUFFER_TOO_SMALL)
				return FUN_PACKAGE_GITHUB_ERR_ARCHIVE_TOO_LARGE;
			return FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID;
		}
	}
	*output_out = (unsigned char *)buffer;
	*length_out = decompressed.value;
	return FUN_PACKAGE_GITHUB_OK;
}

static FunPackageGithubError github_validate_tar(unsigned char *data,
												 size_t length)
{
	FunArchiveTarReader reader;
	ErrorResult init = fun_archive_tar_init(&reader, data, length);
	if (fun_error_is_error(init))
		return FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID;
	for (;;) {
		FunArchiveEntry entry;
		boolResult next = fun_archive_tar_next(&reader, &entry);
		if (fun_error_is_error(next.error))
			return FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID;
		if (!next.value)
			break;
	}
	return FUN_PACKAGE_GITHUB_OK;
}

static FunPackageGithubError
github_cleanup_created_vendor(const FunPackageOps *fs_ops, int vendor_created,
							  const char *vendor, size_t vendor_length,
							  FunPackageGithubError result)
{
	if (!vendor_created)
		return result;
	FunPackageCopyError cleanup = fun_package_cleanup_vendor(
		fs_ops, 1, vendor, vendor_length, FUN_PACKAGE_COPY_OK);
	if (cleanup != FUN_PACKAGE_COPY_OK)
		return FUN_PACKAGE_GITHUB_ERR_IO;
	return result;
}

/* ─── Installer ─────────────────────────────────────────────────── */

FunPackageGithubError fun_package_install_github_at(
	const FunDepSpec *spec, const char *name, FunPackageGithubResult *result,
	const char *vendor, size_t vendor_length,
	const FunPackageGithubOps *github_ops, const FunPackageOps *fs_ops,
	const FunPackageGithubLimits *limits)
{
	if (result != NULL) {
		result->resolved_tag[0] = '\0';
		result->archive_sha256[0] = '\0';
	}
	if (github_ops == NULL || fs_ops == NULL || vendor == NULL ||
		spec == NULL || name == NULL || result == NULL)
		return FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT;

	FunPackageGithubLimits default_limits = fun_package_github_default_limits();
	if (limits == NULL)
		limits = &default_limits;

	GithubSlug slug;
	FunPackageGithubError error = github_validate_spec(spec, &slug);
	if (error != FUN_PACKAGE_GITHUB_OK)
		return error;

	size_t name_length = 0;
	FunPackageCopyError name_error =
		fun_package_validate_name(name, &name_length);
	if (name_error != FUN_PACKAGE_COPY_OK)
		return github_map_copy_error(name_error);

	char destination[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t destination_length = 0;
	char hash_hex[16];
	FunPackageCopyError path_error = fun_package_validate_install_paths(
		fs_ops, vendor, vendor_length, name, destination, &destination_length,
		hash_hex);
	if (path_error != FUN_PACKAGE_COPY_OK)
		return github_map_copy_error(path_error);

	char request_path[GITHUB_REQUEST_PATH_MAX];
	const char *request_host = GITHUB_HOST_CODELOAD;
	char resolved_tag[FUN_PACKAGE_GITHUB_TAG_MAX_BYTES + 1];
	size_t resolved_tag_length = 0;
	resolved_tag[0] = '\0';
	int needs_metadata = 0;

	if (!spec->has_ref || github_ref_is_latest(spec->ref, spec->ref_length)) {
		needs_metadata = 1;
		request_host = GITHUB_HOST_API;
		error = github_build_metadata_path(&slug, request_path,
										   sizeof(request_path));
	} else if (github_ref_is_commit(spec->ref, spec->ref_length)) {
		error = github_build_commit_path(&slug, spec->ref, spec->ref_length,
										 request_path, sizeof(request_path));
	} else {
		error = github_build_tag_path(&slug, spec->ref, spec->ref_length,
									  request_path, sizeof(request_path));
		if (error == FUN_PACKAGE_GITHUB_OK) {
			for (size_t i = 0; i < spec->ref_length; i++)
				resolved_tag[i] = spec->ref[i];
			resolved_tag[spec->ref_length] = '\0';
			resolved_tag_length = spec->ref_length;
		}
	}
	if (error != FUN_PACKAGE_GITHUB_OK)
		return error;

	if (needs_metadata) {
		error = github_resolve_latest_tag(github_ops, limits, request_path,
										  resolved_tag, &resolved_tag_length);
		if (error != FUN_PACKAGE_GITHUB_OK)
			return error;
		error = github_build_tag_path(&slug, resolved_tag, resolved_tag_length,
									  request_path, sizeof(request_path));
		if (error != FUN_PACKAGE_GITHUB_OK)
			return error;
		request_host = GITHUB_HOST_CODELOAD;
	}

	size_t compressed_capacity = limits->compressed_max_bytes;
	MemoryResult archive_allocation =
		fun_memory_allocate(compressed_capacity == 0 ? 1 : compressed_capacity);
	if (fun_error_is_error(archive_allocation.error))
		return FUN_PACKAGE_GITHUB_ERR_OUT_OF_MEMORY;
	Memory archive = archive_allocation.value;
	size_t archive_length = 0;
	int status_code = 0;
	int truncated = 0;
	error = github_http_fetch(github_ops, limits, request_host, request_path,
							  (unsigned char *)archive, compressed_capacity,
							  &archive_length, &status_code, &truncated);
	if (error != FUN_PACKAGE_GITHUB_OK) {
		fun_memory_free(&archive);
		return error;
	}
	if (truncated) {
		fun_memory_free(&archive);
		return FUN_PACKAGE_GITHUB_ERR_ARCHIVE_TOO_LARGE;
	}
	if (status_code != 200) {
		fun_memory_free(&archive);
		return FUN_PACKAGE_GITHUB_ERR_DOWNLOAD;
	}

	static const char hex_digits[] = "0123456789abcdef";
	unsigned char actual[32];
	fun_crypto_sha256((const uint8_t *)archive, archive_length, actual);
	char archive_sha256[65];
	for (size_t i = 0; i < 32; i++) {
		archive_sha256[i * 2] = hex_digits[(actual[i] >> 4) & 0x0F];
		archive_sha256[i * 2 + 1] = hex_digits[actual[i] & 0x0F];
	}
	archive_sha256[64] = '\0';

	if (spec->has_digest) {
		unsigned char expected[32];
		for (size_t i = 0; i < 32; i++) {
			expected[i] =
				(unsigned char)((github_hex_value(spec->digest[i * 2]) << 4) |
								github_hex_value(spec->digest[i * 2 + 1]));
		}
		int matches = 1;
		for (size_t i = 0; i < 32; i++) {
			if (expected[i] != actual[i]) {
				matches = 0;
				break;
			}
		}
		if (!matches) {
			fun_memory_free(&archive);
			return FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH;
		}
	}

	unsigned char *tar_data = NULL;
	size_t tar_length = 0;
	error = github_decompress_archive((const unsigned char *)archive,
									  archive_length, limits, &tar_data,
									  &tar_length);
	fun_memory_free(&archive);
	if (error != FUN_PACKAGE_GITHUB_OK)
		return error;

	error = github_validate_tar(tar_data, tar_length);
	if (error != FUN_PACKAGE_GITHUB_OK) {
		github_free_memory(tar_data);
		return error;
	}

	FunPackageEntryKind vendor_kind = FUN_PACKAGE_ENTRY_MISSING;
	FunPackageCopyError copy_error = fun_package_check_vendor_destination(
		fs_ops, vendor, vendor_length, destination, destination_length,
		&vendor_kind);
	if (copy_error != FUN_PACKAGE_COPY_OK) {
		github_free_memory(tar_data);
		return github_map_copy_error(copy_error);
	}

	int vendor_created = 0;
	copy_error = fun_package_ensure_vendor(fs_ops, vendor, vendor_length,
										   vendor_kind, &vendor_created);
	if (copy_error != FUN_PACKAGE_COPY_OK) {
		github_free_memory(tar_data);
		return github_map_copy_error(copy_error);
	}

	char staging[FUN_PACKAGE_PATH_MAX_BYTES];
	size_t staging_length = 0;
	copy_error = fun_package_create_staging(fs_ops, vendor, vendor_length,
											hash_hex, staging, &staging_length);
	if (copy_error != FUN_PACKAGE_COPY_OK) {
		github_free_memory(tar_data);
		FunPackageGithubError mapped = github_map_copy_error(copy_error);
		return github_cleanup_created_vendor(fs_ops, vendor_created, vendor,
											 vendor_length, mapped);
	}

	FunArchiveTarReader stage_reader;
	ErrorResult stage_init =
		fun_archive_tar_init(&stage_reader, tar_data, tar_length);
	if (fun_error_is_error(stage_init)) {
		github_free_memory(tar_data);
		FunPackageCopyError removal =
			fs_ops->remove_tree(staging, staging_length);
		FunPackageGithubError result_error =
			removal != FUN_PACKAGE_COPY_OK ?
				FUN_PACKAGE_GITHUB_ERR_IO :
				FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID;
		return github_cleanup_created_vendor(fs_ops, vendor_created, vendor,
											 vendor_length, result_error);
	}
	FunArchiveReader archive_reader = fun_archive_tar_reader(&stage_reader);
	FunArchiveExtractOptions options = {
		.target_directory = staging[0] != '\0' ? staging : NULL,
		.map_path = github_archive_map,
		.map_context = NULL,
		.filter = github_archive_filter,
		.filter_context = NULL,
	};
	FunArchiveStats stats = { 0 };
	ErrorResult extracted =
		fun_archive_extract(&archive_reader, &options, &stats);
	github_free_memory(tar_data);
	if (fun_error_is_error(extracted)) {
		FunPackageCopyError removal =
			fs_ops->remove_tree(staging, staging_length);
		FunPackageGithubError result_error =
			removal != FUN_PACKAGE_COPY_OK ?
				FUN_PACKAGE_GITHUB_ERR_IO :
				FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID;
		return github_cleanup_created_vendor(fs_ops, vendor_created, vendor,
											 vendor_length, result_error);
	}

	char version_bytes[FUN_PACKAGE_GITHUB_TAG_MAX_BYTES + 1];
	const char *version_source = resolved_tag;
	size_t version_length = resolved_tag_length;
	if (spec->has_ref != 0 &&
		github_ref_is_commit(spec->ref, spec->ref_length)) {
		for (size_t i = 0; i < spec->ref_length; i++)
			version_bytes[i] = github_ascii_lower(spec->ref[i]);
		version_bytes[spec->ref_length] = '\0';
		version_source = version_bytes;
		version_length = spec->ref_length;
	}
	copy_error = fun_package_write_version_file(fs_ops, staging, staging_length,
												version_source, version_length);
	if (copy_error != FUN_PACKAGE_COPY_OK) {
		(void)fs_ops->remove_tree(staging, staging_length);
		return github_cleanup_created_vendor(fs_ops, vendor_created, vendor,
											 vendor_length,
											 FUN_PACKAGE_GITHUB_ERR_IO);
	}

	FunPackageEntryKind revalidation = FUN_PACKAGE_ENTRY_MISSING;
	copy_error = fun_package_entry_kind(fs_ops, destination, destination_length,
										&revalidation);
	if (copy_error != FUN_PACKAGE_COPY_OK) {
		FunPackageCopyError removal =
			fs_ops->remove_tree(staging, staging_length);
		FunPackageGithubError result_error =
			removal != FUN_PACKAGE_COPY_OK ? FUN_PACKAGE_GITHUB_ERR_IO :
											 github_map_copy_error(copy_error);
		return github_cleanup_created_vendor(fs_ops, vendor_created, vendor,
											 vendor_length, result_error);
	}
	if (revalidation != FUN_PACKAGE_ENTRY_MISSING &&
		revalidation != FUN_PACKAGE_ENTRY_DIRECTORY) {
		FunPackageCopyError removal =
			fs_ops->remove_tree(staging, staging_length);
		FunPackageGithubError result_error =
			removal != FUN_PACKAGE_COPY_OK ?
				FUN_PACKAGE_GITHUB_ERR_IO :
				FUN_PACKAGE_GITHUB_ERR_INVALID_DESTINATION;
		return github_cleanup_created_vendor(fs_ops, vendor_created, vendor,
											 vendor_length, result_error);
	}

	FunPackageCopyError swap_error = fun_package_swap_staged(
		fs_ops, vendor, vendor_length, name, staging, staging_length);
	if (swap_error != FUN_PACKAGE_COPY_OK) {
		FunPackageCopyError removal =
			fs_ops->remove_tree(staging, staging_length);
		if (swap_error != FUN_PACKAGE_COPY_ERR_ROLLBACK_FAILED &&
			removal != FUN_PACKAGE_COPY_OK)
			swap_error = FUN_PACKAGE_COPY_ERR_IO;
		FunPackageGithubError mapped = github_map_copy_error(swap_error);
		return github_cleanup_created_vendor(fs_ops, vendor_created, vendor,
											 vendor_length, mapped);
	}

	for (size_t i = 0; i < resolved_tag_length; i++)
		result->resolved_tag[i] = resolved_tag[i];
	result->resolved_tag[resolved_tag_length] = '\0';
	for (size_t i = 0; i < 65; i++)
		result->archive_sha256[i] = archive_sha256[i];
	return FUN_PACKAGE_GITHUB_OK;
}

FunPackageGithubError fun_package_install_github(const FunDepSpec *spec,
												 const char *name,
												 FunPackageGithubResult *result)
{
	return fun_package_install_github_at(spec, name, result, "vendor", 6,
										 fun_package_github_default_ops(),
										 fun_package_default_ops(), NULL);
}

/* ─── Error messages and diagnostics ────────────────────────────── */

const char *fun_package_github_error_message(FunPackageGithubError error)
{
	switch (error) {
	case FUN_PACKAGE_GITHUB_OK:
		return "GitHub dependency install succeeded";
	case FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT:
		return "GitHub dependency argument is null";
	case FUN_PACKAGE_GITHUB_ERR_INVALID_SPEC:
		return "GitHub dependency specification is malformed";
	case FUN_PACKAGE_GITHUB_ERR_UNSUPPORTED_TRANSPORT:
		return "Dependency transport is not a GitHub release archive";
	case FUN_PACKAGE_GITHUB_ERR_INVALID_NAME:
		return "GitHub dependency name is invalid";
	case FUN_PACKAGE_GITHUB_ERR_INVALID_PATH:
		return "GitHub dependency path is invalid";
	case FUN_PACKAGE_GITHUB_ERR_PATH_TOO_LONG:
		return "GitHub dependency path exceeds the size limit";
	case FUN_PACKAGE_GITHUB_ERR_INVALID_DESTINATION:
		return "GitHub dependency destination is not a valid directory";
	case FUN_PACKAGE_GITHUB_ERR_BUFFER_TOO_SMALL:
		return "GitHub dependency output buffer is too small";
	case FUN_PACKAGE_GITHUB_ERR_NETWORK:
		return "GitHub dependency network request failed";
	case FUN_PACKAGE_GITHUB_ERR_RELEASE_METADATA:
		return "GitHub release metadata could not be resolved";
	case FUN_PACKAGE_GITHUB_ERR_DOWNLOAD:
		return "GitHub dependency archive download failed";
	case FUN_PACKAGE_GITHUB_ERR_ARCHIVE_TOO_LARGE:
		return "GitHub dependency archive exceeds the size limit";
	case FUN_PACKAGE_GITHUB_ERR_DIGEST_MISMATCH:
		return "GitHub dependency digest mismatch";
	case FUN_PACKAGE_GITHUB_ERR_ARCHIVE_INVALID:
		return "GitHub dependency archive is invalid";
	case FUN_PACKAGE_GITHUB_ERR_IO:
		return "GitHub dependency file operation failed";
	case FUN_PACKAGE_GITHUB_ERR_OUT_OF_MEMORY:
		return "GitHub dependency memory allocation failed";
	case FUN_PACKAGE_GITHUB_ERR_ROLLBACK_FAILED:
		return "GitHub dependency rollback failed after swapping destination";
	}
	return "Unknown GitHub dependency error";
}

static size_t github_message_length(const char *text)
{
	size_t length = 0;
	while (text[length] != '\0')
		length++;
	return length;
}

FunPackageGithubError
fun_package_github_format_error(FunPackageGithubError error, const char *name,
								char *output, size_t output_size)
{
	if (name == NULL || output == NULL)
		return FUN_PACKAGE_GITHUB_ERR_NULL_ARGUMENT;
	if (output_size == 0)
		return FUN_PACKAGE_GITHUB_ERR_BUFFER_TOO_SMALL;
	const char *message = fun_package_github_error_message(error);
	size_t required = github_message_length(message) + 2; /* ": " */
	for (size_t i = 0; name[i] != '\0'; i++) {
		unsigned char byte = (unsigned char)name[i];
		if (byte < 0x20 || byte == 0x7F)
			required += 4;
		else
			required += 1;
	}
	if (output_size < required + 1)
		return FUN_PACKAGE_GITHUB_ERR_BUFFER_TOO_SMALL;
	static const char hex_digits[] = "0123456789ABCDEF";
	size_t pos = 0;
	for (const char *cursor = message; *cursor != '\0'; cursor++)
		output[pos++] = *cursor;
	output[pos++] = ':';
	output[pos++] = ' ';
	for (size_t i = 0; name[i] != '\0'; i++) {
		unsigned char byte = (unsigned char)name[i];
		if (byte < 0x20 || byte == 0x7F) {
			output[pos++] = '\\';
			output[pos++] = 'x';
			output[pos++] = hex_digits[(byte >> 4) & 0x0F];
			output[pos++] = hex_digits[byte & 0x0F];
		} else {
			output[pos++] = (char)byte;
		}
	}
	output[pos] = '\0';
	return FUN_PACKAGE_GITHUB_OK;
}
