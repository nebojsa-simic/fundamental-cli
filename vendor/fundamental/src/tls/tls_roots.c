/*
 * Root CA loading for TLS.
 *
 * Primary source: the embedded default root bundle (generated at build time
 * from certs/ca-bundle.pem into tls_root_certs.c).  Override: the
 * `tls.ca_bundle` config key may point at a PEM file of root certificates.
 */
#include <stdint.h>
#include <stddef.h>

#include "fundamental/tls/tls.h"
#include "fundamental/crypto/crypto.h"
#include "fundamental/config/config.h"
#include "fundamental/file/file.h"
#include "fundamental/filesystem/filesystem.h"
#include "fundamental/filesystem/path.h"
#include "fundamental/memory/memory.h"
#include "fundamental/async/async.h"
#include "fundamental/string/string.h"

#define TLS_PEM_MAX_CERTS 32
#define TLS_PEM_MAX_DER 8192
#define TLS_PEM_MAX_FILE (2u * 1024u * 1024u)

size_t fun_tls_parse_pem_roots(const char *pem, size_t pem_len,
							   fun_crypto_x509_cert *roots, size_t max_roots)
{
	uint8_t *block;
	uint8_t *der[TLS_PEM_MAX_CERTS];
	size_t sizes[TLS_PEM_MAX_CERTS];
	size_t num = 0;
	size_t nroots = 0;
	MemoryResult mr;

	if (!pem || pem_len == 0 || !roots || max_roots == 0)
		return 0;
	if (max_roots > TLS_PEM_MAX_CERTS)
		max_roots = TLS_PEM_MAX_CERTS;

	mr = fun_memory_allocate((size_t)TLS_PEM_MAX_CERTS * TLS_PEM_MAX_DER);
	if (fun_error_is_error(mr.error))
		return 0;
	block = (uint8_t *)mr.value;

	for (size_t i = 0; i < TLS_PEM_MAX_CERTS; i++) {
		der[i] = block + i * TLS_PEM_MAX_DER;
		sizes[i] = TLS_PEM_MAX_DER;
	}

	if (fun_crypto_pem_parse(pem, pem_len, der, sizes, &num,
							 TLS_PEM_MAX_CERTS) < 0) {
		Memory m = (Memory)block;
		fun_memory_free(&m);
		return 0;
	}

	for (size_t i = 0; i < num && nroots < max_roots; i++) {
		if (fun_crypto_x509_parse(der[i], sizes[i], &roots[nroots]) == 0)
			nroots++;
	}

	{
		Memory m = (Memory)block;
		fun_memory_free(&m);
	}
	return nroots;
}

static int read_whole_file(const char *path, Memory *out, uint64_t *out_size)
{
	char path_buf[512];
	const char *components[FUN_PATH_MAX_COMPONENTS];
	_Static_assert(sizeof(components) / sizeof(components[0]) ==
					   FUN_PATH_MAX_COMPONENTS,
				   "components must match FUN_PATH_MAX_COMPONENTS");
	Path parsed = { components, 0, false, FUN_PATH_MAX_COMPONENTS };
	uint64_t size = 0;
	voidResult size_result;
	MemoryResult mem_result;
	Read read_req;
	AsyncResult read_result;

	if (fun_error_is_error(
			fun_path_from_cstr(path, path_buf, sizeof(path_buf), &parsed)))
		return -1;
	size_result = fun_file_size(parsed, &size);
	if (fun_error_is_error(size_result.error) || size == 0 ||
		size > TLS_PEM_MAX_FILE)
		return -1;

	mem_result = fun_memory_allocate((size_t)size + 1);
	if (fun_error_is_error(mem_result.error))
		return -1;

	read_req = (Read){ .file_path = path,
					   .output = mem_result.value,
					   .bytes_to_read = size,
					   .offset = 0,
					   .mode = FILE_MODE_AUTO };
	read_result = fun_read_file_in_memory(read_req);
	fun_async_await(&read_result, -1);
	if (fun_error_is_error(read_result.error)) {
		fun_memory_free(&mem_result.value);
		return -1;
	}

	((uint8_t *)mem_result.value)[size] = '\0';
	*out = mem_result.value;
	*out_size = size;
	return 0;
}

size_t fun_tls_roots_load(fun_crypto_x509_cert *roots, size_t max_roots)
{
	Config *cfg = fun_config_get_global();
	if (cfg) {
		StringResult bundle = fun_config_get_string(cfg, "tls.ca_bundle");

		if (fun_error_is_ok(bundle.error) && bundle.value && bundle.value[0]) {
			Memory file = (Memory)0;
			uint64_t size = 0;
			size_t n;
			if (read_whole_file(bundle.value, &file, &size) == 0) {
				n = fun_tls_parse_pem_roots((const char *)file, (size_t)size,
											roots, max_roots);
				fun_memory_free(&file);
				return n;
			}
			/* Configured bundle failed to load: fall through to
			 * embedded. */
		}
	}

	return fun_tls_default_roots(roots, max_roots);
}