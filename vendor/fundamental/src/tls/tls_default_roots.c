/*
 * Embedded default root CA accessor (no file/config dependencies).
 * The root DER blobs themselves live in tls_root_certs.c.
 */
#include <stddef.h>
#include <stdint.h>

#include "fundamental/tls/tls.h"
#include "fundamental/crypto/crypto.h"

extern const uint8_t *const tls_default_roots_der[];
extern const size_t tls_default_roots_len[];
extern const size_t tls_default_roots_count;

size_t fun_tls_default_roots(fun_crypto_x509_cert *roots, size_t max_roots)
{
	size_t n = 0;

	if (!roots || max_roots == 0)
		return 0;

	for (size_t i = 0; i < tls_default_roots_count && n < max_roots; i++) {
		if (tls_default_roots_der[i] == (const uint8_t *)0)
			continue;
		if (fun_crypto_x509_parse(tls_default_roots_der[i],
								  tls_default_roots_len[i], &roots[n]) == 0)
			n++;
	}
	return n;
}