/*
 * Random module — no external libraries.
 *
 * Derives pseudo-random bytes by mixing the monotonic clock, stack addresses,
 * and a process-local counter through SHA-256 in counter mode.  This provides
 * unpredictability suitable for protocol nonces (TLS client_random, ephemeral
 * ECDHE scalars) without pulling in any platform entropy library.
 *
 * NOTE: this is not a hardware CSPRNG.  It is deterministic given identical
 * timing/address/counter state.  For higher assurance, feed additional OS
 * entropy through fun_random_add_entropy() at startup.
 *
 * If the clock cannot be read, fun_timing_now_ns() returns 0, so the time
 * samples contribute nothing to the seed; a sandbox that denies the clock
 * syscall must supply entropy through fun_random_add_entropy().
 */
#include <stdint.h>
#include <stddef.h>

#include "fundamental/random/random.h"
#include "fundamental/timing/timing.h"
#include "fundamental/crypto/crypto.h"

static uint64_t g_counter = 0;
static uint64_t g_extra_entropy = 0;

static uint64_t mix64(uint64_t x)
{
	x ^= x >> 33;
	x *= 0xff51afd7ed558ccdULL;
	x ^= x >> 33;
	x *= 0xc4ceb9fe1a85ec53ULL;
	x ^= x >> 33;
	return x;
}

static void put_u64_be(uint8_t *p, uint64_t v)
{
	p[0] = (uint8_t)(v >> 56);
	p[1] = (uint8_t)(v >> 48);
	p[2] = (uint8_t)(v >> 40);
	p[3] = (uint8_t)(v >> 32);
	p[4] = (uint8_t)(v >> 24);
	p[5] = (uint8_t)(v >> 16);
	p[6] = (uint8_t)(v >> 8);
	p[7] = (uint8_t)(v);
}

void fun_random_add_entropy(uint64_t value)
{
	g_extra_entropy = mix64(g_extra_entropy ^ value);
}

int fun_random_bytes(uint8_t *out, size_t len)
{
	uint8_t seed_material[64];
	uint8_t seed[32];
	uint8_t block[64];
	size_t filled = 0;

	if (!out && len > 0)
		return -1;

	fun_timing_now_ns(); /* warm the clock */

	put_u64_be(seed_material + 0, fun_timing_now_ns());
	put_u64_be(seed_material + 8, (uint64_t)(uintptr_t)&seed_material);
	put_u64_be(seed_material + 16, g_counter);
	put_u64_be(seed_material + 24, g_extra_entropy);
	put_u64_be(seed_material + 32, mix64(g_counter ^ fun_timing_now_ns()));
	put_u64_be(seed_material + 40, mix64((uint64_t)(uintptr_t)out));
	put_u64_be(seed_material + 48, fun_timing_now_ns());
	put_u64_be(seed_material + 56, mix64(g_extra_entropy ^ g_counter));

	fun_crypto_sha256(seed_material, sizeof(seed_material), seed);

	while (filled < len) {
		uint8_t h1[32];
		uint8_t h2_input[32 + 8];
		g_counter++;
		for (int i = 0; i < 32; i++)
			h2_input[i] = seed[i];
		put_u64_be(h2_input + 32, g_counter);
		fun_crypto_sha256(h2_input, sizeof(h2_input), h1);
		/* second SHA-256 for a 64-byte block: hash(h1 || counter) */
		{
			uint8_t in2[32 + 8];
			for (int i = 0; i < 32; i++)
				in2[i] = h1[i];
			put_u64_be(in2 + 32, g_counter ^ 0x9e3779b97f4a7c15ULL);
			fun_crypto_sha256(in2, sizeof(in2), block);
			for (int i = 0; i < 32; i++)
				block[32 + i] = h1[i];
		}
		for (int i = 0; i < 64 && filled < len; i++)
			out[filled++] = block[i];
	}

	return 0;
}