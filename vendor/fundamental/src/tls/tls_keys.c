/* TLS 1.2 session key derivation (RFC 5246 §6.3 / RFC 5288). */
#include <stdint.h>
#include <stddef.h>

#include "fundamental/tls/tls.h"

void fun_tls_derive_keys(const uint8_t master_secret[48],
						 const uint8_t client_random[32],
						 const uint8_t server_random[32], TlsSessionKeys *keys)
{
	uint8_t seed[64];
	uint8_t key_block[40];
	size_t i;

	if (!keys)
		return;

	for (i = 0; i < 32; i++)
		seed[i] = server_random[i];
	for (i = 0; i < 32; i++)
		seed[32 + i] = client_random[i];

	fun_tls_prf_label(master_secret, 48, "key expansion", seed, sizeof(seed),
					  key_block, sizeof(key_block));

	for (i = 0; i < 16; i++)
		keys->client_write_key[i] = key_block[i];
	for (i = 0; i < 16; i++)
		keys->server_write_key[i] = key_block[16 + i];
	for (i = 0; i < 4; i++)
		keys->client_write_iv[i] = key_block[32 + i];
	for (i = 0; i < 4; i++)
		keys->server_write_iv[i] = key_block[36 + i];

	keys->client_seq = 0;
	keys->server_seq = 0;
	keys->client_cipher_active = 0;
	keys->server_cipher_active = 0;
}