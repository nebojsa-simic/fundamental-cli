/* SHA-384 per FIPS 180-4 */
#include <stdint.h>
#include "fundamental/crypto/crypto.h"

static const uint64_t K[80] = {
	0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f,
	0xe9b5dba58189dbbc, 0x3956c25bf348b538, 0x59f111f1b605d019,
	0x923f82a4af194f9b, 0xab1c5ed5da6d8118, 0xd807aa98a3030242,
	0x12835b0145706fbe, 0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2,
	0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235,
	0xc19bf174cf692694, 0xe49b69c19ef14ad2, 0xefbe4786384f25e3,
	0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65, 0x2de92c6f592b0275,
	0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5,
	0x983e5152ee66dfab, 0xa831c66d2db43210, 0xb00327c898fb213f,
	0xbf597fc7beef0ee4, 0xc6e00bf33da88fc2, 0xd5a79147930aa725,
	0x06ca6351e003826f, 0x142929670a0e6e70, 0x27b70a8546d22ffc,
	0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed, 0x53380d139d95b3df,
	0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6,
	0x92722c851482353b, 0xa2bfe8a14cf10364, 0xa81a664bbc423001,
	0xc24b8b70d0f89791, 0xc76c51a30654be30, 0xd192e819d6ef5218,
	0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8,
	0x19a4c116b8d2d0c8, 0x1e376c085141ab53, 0x2748774cdf8eeb99,
	0x34b0bcb5e19b48a8, 0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb,
	0x5b9cca4f7763e373, 0x682e6ff3d6b2b8a3, 0x748f82ee5defb2fc,
	0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec,
	0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915,
	0xc67178f2e372532b, 0xca273eceea26619c, 0xd186b8c721c0c207,
	0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178, 0x06f067aa72176fba,
	0x0a637dc5a2c898a6, 0x113f9804bef90dae, 0x1b710b35131c471b,
	0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc,
	0x431d67c49c100d4c, 0x4cc5d4becb3e42b6, 0x597f299cfc657e2a,
	0x5fcb6fab3ad6faec, 0x6c44198c4a475817
};

static uint64_t rotr64(uint64_t x, uint64_t n)
{
	return (x >> n) | (x << (64 - n));
}
static uint64_t ch(uint64_t x, uint64_t y, uint64_t z)
{
	return (x & y) ^ (~x & z);
}
static uint64_t maj(uint64_t x, uint64_t y, uint64_t z)
{
	return (x & y) ^ (x & z) ^ (y & z);
}
static uint64_t S0(uint64_t x)
{
	return rotr64(x, 28) ^ rotr64(x, 34) ^ rotr64(x, 39);
}
static uint64_t S1(uint64_t x)
{
	return rotr64(x, 14) ^ rotr64(x, 18) ^ rotr64(x, 41);
}
static uint64_t s0(uint64_t x)
{
	return rotr64(x, 1) ^ rotr64(x, 8) ^ (x >> 7);
}
static uint64_t s1(uint64_t x)
{
	return rotr64(x, 19) ^ rotr64(x, 61) ^ (x >> 6);
}

static void sha384_transform(const uint8_t block[128], uint64_t state[8])
{
	uint64_t w[80], a, b, c, d, e, f, g, h, t1, t2;
	int i;

	for (i = 0; i < 16; i++)
		w[i] = ((uint64_t)block[i * 8] << 56) |
			   ((uint64_t)block[i * 8 + 1] << 48) |
			   ((uint64_t)block[i * 8 + 2] << 40) |
			   ((uint64_t)block[i * 8 + 3] << 32) |
			   ((uint64_t)block[i * 8 + 4] << 24) |
			   ((uint64_t)block[i * 8 + 5] << 16) |
			   ((uint64_t)block[i * 8 + 6] << 8) |
			   (uint64_t)block[i * 8 + 7];
	for (i = 16; i < 80; i++)
		w[i] = s1(w[i - 2]) + w[i - 7] + s0(w[i - 15]) + w[i - 16];

	a = state[0];
	b = state[1];
	c = state[2];
	d = state[3];
	e = state[4];
	f = state[5];
	g = state[6];
	h = state[7];
	for (i = 0; i < 80; i++) {
		t1 = h + S1(e) + ch(e, f, g) + K[i] + w[i];
		t2 = S0(a) + maj(a, b, c);
		h = g;
		g = f;
		f = e;
		e = d + t1;
		d = c;
		c = b;
		b = a;
		a = t1 + t2;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
	state[4] += e;
	state[5] += f;
	state[6] += g;
	state[7] += h;
}

void fun_crypto_sha384(const uint8_t *input, size_t length, uint8_t output[48])
{
	uint64_t state[8] = { 0xcbbb9d5dc1059ed8, 0x629a292a367cd507,
						  0x9159015a3070dd17, 0x152fecd8f70e5939,
						  0x67332667ffc00b31, 0x8eb44a8768581511,
						  0xdb0c2e0d64f98fa7, 0x47b5481dbefa4fa4 };
	uint8_t block[128];
	size_t total = 0, i;
	uint64_t hi, lo;
	int j;

	while (length - total >= 128) {
		sha384_transform(input + total, state);
		total += 128;
	}

	for (i = 0; i < 128; i++)
		block[i] = 0;
	for (i = 0; i < length - total; i++)
		block[i] = input[total + i];
	block[length - total] = 0x80;

	hi = (uint64_t)length >> 61;
	lo = (uint64_t)length << 3;
	if (length - total >= 112) {
		sha384_transform(block, state);
		for (i = 0; i < 128; i++)
			block[i] = 0;
	}
	for (j = 0; j < 8; j++)
		block[112 + j] = (uint8_t)(hi >> (56 - j * 8));
	for (j = 0; j < 8; j++)
		block[120 + j] = (uint8_t)(lo >> (56 - j * 8));
	sha384_transform(block, state);

	for (j = 0; j < 6; j++) {
		output[j * 8] = (uint8_t)(state[j] >> 56);
		output[j * 8 + 1] = (uint8_t)(state[j] >> 48);
		output[j * 8 + 2] = (uint8_t)(state[j] >> 40);
		output[j * 8 + 3] = (uint8_t)(state[j] >> 32);
		output[j * 8 + 4] = (uint8_t)(state[j] >> 24);
		output[j * 8 + 5] = (uint8_t)(state[j] >> 16);
		output[j * 8 + 6] = (uint8_t)(state[j] >> 8);
		output[j * 8 + 7] = (uint8_t)state[j];
	}
}
