/* TLS 1.2 PRF (RFC 5246 §5) using P_hash with HMAC-SHA256. */
#include <stdint.h>
#include <stddef.h>

#include "fundamental/tls/tls.h"
#include "fundamental/crypto/crypto.h"

#define TLS_PRF_MAX_COMBINED 512

static size_t local_strlen(const char *s)
{
	size_t n = 0;
	while (s[n] != '\0')
		n++;
	return n;
}

int fun_tls_prf_sha256(const uint8_t *secret, size_t secret_len,
					   const uint8_t *label, size_t label_len,
					   const uint8_t *seed, size_t seed_len, uint8_t *output,
					   size_t output_len)
{
	uint8_t combined[TLS_PRF_MAX_COMBINED];
	uint8_t a[32];
	uint8_t block[32];
	uint8_t inner[32 + TLS_PRF_MAX_COMBINED];
	size_t combined_len = label_len + seed_len;
	size_t written = 0;
	size_t i;

	if (output_len == 0)
		return 0;
	if (!secret || !output)
		return -1;
	if (combined_len > TLS_PRF_MAX_COMBINED)
		return -1;
	if (output_len > TLS_PRF_MAX_COMBINED)
		return -1;
	if (!label && label_len > 0)
		return -1;
	if (!seed && seed_len > 0)
		return -1;

	for (i = 0; i < label_len; i++)
		combined[i] = label[i];
	for (i = 0; i < seed_len; i++)
		combined[label_len + i] = seed[i];

	/* A(1) = HMAC(secret, seed) */
	if (fun_crypto_hmac_sha256(secret, secret_len, combined, combined_len, a) !=
		0)
		return -1;

	while (written < output_len) {
		/* block = HMAC(secret, A(i) || seed) */
		for (i = 0; i < 32; i++)
			inner[i] = a[i];
		for (i = 0; i < combined_len; i++)
			inner[32 + i] = combined[i];
		if (fun_crypto_hmac_sha256(secret, secret_len, inner, 32 + combined_len,
								   block) != 0)
			return -1;

		{
			size_t take = output_len - written;
			if (take > 32)
				take = 32;
			for (i = 0; i < take; i++)
				output[written + i] = block[i];
			written += take;
		}

		if (written >= output_len)
			break;

		/* A(i+1) = HMAC(secret, A(i)) */
		if (fun_crypto_hmac_sha256(secret, secret_len, a, 32, a) != 0)
			return -1;
	}

	return 0;
}

int fun_tls_prf_label(const uint8_t *secret, size_t secret_len,
					  const char *label, const uint8_t *seed, size_t seed_len,
					  uint8_t *output, size_t output_len)
{
	if (!label)
		return -1;
	return fun_tls_prf_sha256(secret, secret_len, (const uint8_t *)label,
							  local_strlen(label), seed, seed_len, output,
							  output_len);
}