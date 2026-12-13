/* RSA PKCS#1 v1.5 signature verification. */
#include <stddef.h>
#include <stdint.h>

#include "fundamental/bignumber/bignumber.h"
#include "fundamental/crypto/crypto.h"

static const uint8_t digestinfo_sha256[19] = { 0x30, 0x31, 0x30, 0x0d, 0x06,
											   0x09, 0x60, 0x86, 0x48, 0x01,
											   0x65, 0x03, 0x04, 0x02, 0x01,
											   0x05, 0x00, 0x04, 0x20 };

static const uint8_t digestinfo_sha384[19] = { 0x30, 0x41, 0x30, 0x0d, 0x06,
											   0x09, 0x60, 0x86, 0x48, 0x01,
											   0x65, 0x03, 0x04, 0x02, 0x02,
											   0x05, 0x00, 0x04, 0x30 };

static const uint8_t digestinfo_sha512[19] = { 0x30, 0x51, 0x30, 0x0d, 0x06,
											   0x09, 0x60, 0x86, 0x48, 0x01,
											   0x65, 0x03, 0x04, 0x02, 0x03,
											   0x05, 0x00, 0x04, 0x40 };

static const uint8_t *digestinfo_prefix(size_t hash_len)
{
	switch (hash_len) {
	case 32:
		return digestinfo_sha256;
	case 48:
		return digestinfo_sha384;
	case 64:
		return digestinfo_sha512;
	default:
		return NULL;
	}
}

int fun_crypto_rsa_verify(const fun_crypto_rsa_key *key, const uint8_t *hash,
						  size_t hash_len, const uint8_t *sig, size_t sig_len)
{
	const uint8_t *prefix;
	const uint8_t *em;
	uint32_t limbs;
	size_t nbytes, pad, i, idx, ps_len, t_len;
	uint32_t diff;
	BigNumber modulus, exponent, signature, message;
	uint8_t mbuf[FUN_CRYPTO_RSA_MAX_MODULUS];
	uint8_t sbuf[FUN_CRYPTO_RSA_MAX_MODULUS];
	uint8_t embuf[FUN_CRYPTO_RSA_MAX_MODULUS];

	if (key == NULL || hash == NULL || sig == NULL)
		return 1;
	if (key->modulus_len == 0 || key->modulus_len > FUN_CRYPTO_RSA_MAX_MODULUS)
		return 1;
	if (sig_len > key->modulus_len)
		return 1;

	prefix = digestinfo_prefix(hash_len);
	if (prefix == NULL)
		return 1;

	limbs = (uint32_t)((key->modulus_len + 3) / 4);
	nbytes = (size_t)limbs * 4;

	pad = nbytes - key->modulus_len;
	for (i = 0; i < nbytes; i++)
		mbuf[i] = 0;
	for (i = 0; i < key->modulus_len; i++)
		mbuf[pad + i] = key->modulus[i];

	pad = nbytes - sig_len;
	for (i = 0; i < nbytes; i++)
		sbuf[i] = 0;
	for (i = 0; i < sig_len; i++)
		sbuf[pad + i] = sig[i];

	modulus = fun_bignumber_from_bytes(limbs, mbuf);
	signature = fun_bignumber_from_bytes(limbs, sbuf);
	exponent = fun_bignumber_from_u32(limbs, key->exponent);
	message = fun_bignumber_modular_pow(&signature, &exponent, &modulus);
	fun_bignumber_to_bytes(&message, embuf);

	em = embuf + (nbytes - key->modulus_len);

	if (key->modulus_len < 11 + 19 + hash_len)
		return 1;
	if (em[0] != 0x00 || em[1] != 0x01)
		return 1;

	idx = 2;
	while (idx < key->modulus_len && em[idx] == 0xFF)
		idx++;
	ps_len = idx - 2;
	if (ps_len < 8 || idx >= key->modulus_len || em[idx] != 0x00)
		return 1;

	idx++;
	t_len = key->modulus_len - idx;
	if (t_len != 19 + hash_len)
		return 1;

	diff = 0;
	for (i = 0; i < 19; i++)
		diff |= (uint32_t)(em[idx + i] ^ prefix[i]);
	for (i = 0; i < hash_len; i++)
		diff |= (uint32_t)(em[idx + 19 + i] ^ hash[i]);

	return diff != 0;
}
