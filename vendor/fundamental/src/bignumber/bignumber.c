/* bignumber — variable-width unsigned big-number arithmetic.  No stdlib. */
#include "fundamental/bignumber/bignumber.h"

/* ------------------------------------------------------------------
 * Internal constants and helpers
 * ------------------------------------------------------------------ */

/* secp256r1 prime p (big-endian bytes) */
static const uint8_t p256_prime_bytes[32] = {
	0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF,
	0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

/* delta = 2^256 mod p = 2^224 - 2^192 - 2^96 + 1 (big-endian bytes) */
static const uint8_t p256_delta_bytes[32] = {
	0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFE, 0xFF, 0xFF, 0xFF,
	0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01
};

/* secp384r1 prime p (big-endian bytes):
   28x FF, FFFFFFFE, FFFFFFFF, 8x 00, FFFFFFFF */
static const uint8_t p384_prime_bytes[48] = {
	0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	0xFF, 0xFF, 0xFF, 0xFE,
	0xFF, 0xFF, 0xFF, 0xFF,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0xFF, 0xFF, 0xFF, 0xFF
};

static uint32_t clamp_limbs(uint32_t limbs)
{
	if (limbs == 0)
		return 1;
	if (limbs > BIGNUMBER_MAX_LIMBS)
		return BIGNUMBER_MAX_LIMBS;
	return limbs;
}

/* ------------------------------------------------------------------
 * Construction
 * ------------------------------------------------------------------ */

BigNumber fun_bignumber_zero(uint32_t limbs)
{
	BigNumber r;
	uint32_t i;
	r.limbs = clamp_limbs(limbs);
	for (i = 0; i < r.limbs; i++)
		r.d[i] = 0;
	for (i = r.limbs; i < BIGNUMBER_MAX_LIMBS; i++)
		r.d[i] = 0;
	return r;
}

BigNumber fun_bignumber_from_u32(uint32_t limbs, uint32_t v)
{
	BigNumber r = fun_bignumber_zero(limbs);
	r.d[0] = v;
	return r;
}

BigNumber fun_bignumber_from_bytes(uint32_t limbs, const uint8_t *bytes)
{
	BigNumber r = fun_bignumber_zero(limbs);
	uint32_t i;
	for (i = 0; i < r.limbs; i++) {
		uint32_t idx = (r.limbs - 1 - i) * 4;
		r.d[i] = ((uint32_t)bytes[idx] << 24) |
				 ((uint32_t)bytes[idx + 1] << 16) |
				 ((uint32_t)bytes[idx + 2] << 8) | (uint32_t)bytes[idx + 3];
	}
	return r;
}

void fun_bignumber_to_bytes(const BigNumber *a, uint8_t *bytes)
{
	uint32_t n = clamp_limbs(a->limbs);
	uint32_t i;
	for (i = 0; i < n; i++) {
		uint32_t w = a->d[n - 1 - i];
		bytes[i * 4] = (uint8_t)(w >> 24);
		bytes[i * 4 + 1] = (uint8_t)(w >> 16);
		bytes[i * 4 + 2] = (uint8_t)(w >> 8);
		bytes[i * 4 + 3] = (uint8_t)w;
	}
}

/* ------------------------------------------------------------------
 * Queries
 * ------------------------------------------------------------------ */

int fun_bignumber_is_zero(const BigNumber *a)
{
	uint32_t i, n = clamp_limbs(a->limbs);
	for (i = 0; i < n; i++)
		if (a->d[i])
			return 0;
	return 1;
}

int fun_bignumber_is_one(const BigNumber *a)
{
	uint32_t i, n = clamp_limbs(a->limbs);
	if (a->d[0] != 1)
		return 0;
	for (i = 1; i < n; i++)
		if (a->d[i])
			return 0;
	return 1;
}

int fun_bignumber_is_odd(const BigNumber *a)
{
	return a->d[0] & 1;
}

int fun_bignumber_compare(const BigNumber *a, const BigNumber *b)
{
	uint32_t al = clamp_limbs(a->limbs);
	uint32_t bl = clamp_limbs(b->limbs);
	uint32_t max = al > bl ? al : bl;
	uint32_t i;
	/* Compare limbs from high to low, treating missing limbs as zero */
	for (i = max; i-- > 0;) {
		uint32_t av = (i < al) ? a->d[i] : 0;
		uint32_t bv = (i < bl) ? b->d[i] : 0;
		if (av > bv)
			return 1;
		if (av < bv)
			return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------
 * Basic arithmetic
 * ------------------------------------------------------------------ */

BigNumber fun_bignumber_add(const BigNumber *a, const BigNumber *b)
{
	uint32_t n = clamp_limbs(a->limbs);
	uint32_t bl = clamp_limbs(b->limbs);
	BigNumber r = fun_bignumber_zero(n);
	uint64_t carry = 0;
	uint32_t i;
	for (i = 0; i < n; i++) {
		uint64_t bi = (i < bl) ? b->d[i] : 0;
		uint64_t s = (uint64_t)a->d[i] + bi + carry;
		r.d[i] = (uint32_t)s;
		carry = s >> 32;
	}
	return r;
}

BigNumber fun_bignumber_subtract(const BigNumber *a, const BigNumber *b)
{
	uint32_t n = clamp_limbs(a->limbs);
	uint32_t bl = clamp_limbs(b->limbs);
	BigNumber r = fun_bignumber_zero(n);
	uint32_t borrow = 0;
	uint32_t i;
	for (i = 0; i < n; i++) {
		uint64_t ai = a->d[i];
		uint64_t bi = (i < bl) ? b->d[i] : 0;
		if (borrow) {
			if (ai == 0)
				ai = 0xFFFFFFFF;
			else {
				ai--;
				borrow = 0;
			}
		}
		if (ai < bi) {
			borrow = 1;
			r.d[i] = (uint32_t)(ai + ((uint64_t)1 << 32) - bi);
		} else {
			r.d[i] = (uint32_t)(ai - bi);
		}
	}
	return r;
}

BigNumber fun_bignumber_shift_right_one(const BigNumber *a)
{
	uint32_t n = clamp_limbs(a->limbs);
	BigNumber r = fun_bignumber_zero(n);
	uint32_t carry = 0;
	uint32_t i;
	for (i = n; i-- > 0;) {
		uint32_t nc = a->d[i] & 1;
		r.d[i] = (a->d[i] >> 1) | (carry << 31);
		carry = nc;
	}
	return r;
}

/* ------------------------------------------------------------------
 * Modular arithmetic
 *
 * The add/subtract operations are branchless: they compute both the
 * "keep" and "reduced" candidates and select with a limb mask derived
 * from the carry/borrow flags, so the control flow does not depend on
 * secret operand values.
 * ------------------------------------------------------------------ */

/* r = a + b (mod 2^256); *carry_out = carry out of the top limb. */
static BigNumber bn_add_carry(const BigNumber *a, const BigNumber *b,
							  uint32_t *carry_out)
{
	uint32_t n = clamp_limbs(a->limbs);
	uint32_t bl = clamp_limbs(b->limbs);
	BigNumber r = fun_bignumber_zero(n);
	uint64_t carry = 0;
	uint32_t i;
	for (i = 0; i < n; i++) {
		uint64_t bi = (i < bl) ? b->d[i] : 0;
		uint64_t s = (uint64_t)a->d[i] + bi + carry;
		r.d[i] = (uint32_t)s;
		carry = s >> 32;
	}
	*carry_out = (uint32_t)carry;
	return r;
}

/* r = a - b (mod 2^256); *borrow_out = 1 if a < b. */
static BigNumber bn_sub_borrow(const BigNumber *a, const BigNumber *b,
							   uint32_t *borrow_out)
{
	uint32_t n = clamp_limbs(a->limbs);
	uint32_t bl = clamp_limbs(b->limbs);
	BigNumber r = fun_bignumber_zero(n);
	uint64_t borrow = 0;
	uint32_t i;
	/* The borrow is derived from the wrapped high word of the 64-bit
	   difference, so there is no value-dependent branch. */
	for (i = 0; i < n; i++) {
		uint32_t bi = (i < bl) ? b->d[i] : 0;
		uint64_t d = (uint64_t)a->d[i] - (uint64_t)bi - borrow;
		r.d[i] = (uint32_t)d;
		borrow = (d >> 32) & 1u;
	}
	*borrow_out = (uint32_t)borrow;
	return r;
}

BigNumber fun_bignumber_modular_add(const BigNumber *a, const BigNumber *b,
									const BigNumber *modulus)
{
	uint32_t n = clamp_limbs(a->limbs);
	uint32_t carry, borrow, sel, mask, i;
	BigNumber sum, diff, r;

	sum = bn_add_carry(a, b, &carry);
	diff = bn_sub_borrow(&sum, modulus, &borrow);
	/* Subtract when the sum overflowed 2^256 (carry) or is >= modulus
	   (i.e. no borrow from sum - modulus). */
	sel = carry | (borrow ^ 1u);
	mask = (uint32_t)0 - sel;
	r = fun_bignumber_zero(n);
	for (i = 0; i < n; i++)
		r.d[i] = sum.d[i] ^ (mask & (sum.d[i] ^ diff.d[i]));
	return r;
}

BigNumber fun_bignumber_modular_subtract(const BigNumber *a, const BigNumber *b,
										 const BigNumber *modulus)
{
	uint32_t n = clamp_limbs(a->limbs);
	uint32_t borrow, carry, mask, i;
	BigNumber diff, cand, r;

	diff = bn_sub_borrow(a, b, &borrow);
	cand = bn_add_carry(&diff, modulus, &carry);
	/* If a < b (borrow), add the modulus back. */
	mask = (uint32_t)0 - borrow;
	(void)carry;
	r = fun_bignumber_zero(n);
	for (i = 0; i < n; i++)
		r.d[i] = diff.d[i] ^ (mask & (diff.d[i] ^ cand.d[i]));
	return r;
}

/* ------------------------------------------------------------------
 * Wide multiplication
 * ------------------------------------------------------------------ */

void fun_bignumber_multiply_wide(uint64_t *out, const BigNumber *a,
								 const BigNumber *b)
{
	uint32_t n = clamp_limbs(a->limbs);
	uint32_t nb = clamp_limbs(b->limbs);
	uint32_t n2 = n + nb;
	uint32_t i;
	for (i = 0; i < n2; i++)
		out[i] = 0;
	for (i = 0; i < n; i++) {
		uint64_t carry = 0;
		uint32_t j;
		for (j = 0; j < nb; j++) {
			uint64_t t =
				(uint64_t)a->d[i] * (uint64_t)b->d[j] + out[i + j] + carry;
			out[i + j] = t & 0xFFFFFFFFULL;
			carry = t >> 32;
		}
		out[i + nb] += carry;
	}
}

/* ------------------------------------------------------------------
 * Reduction — generic (any modulus) and fast P-256 path
 * ------------------------------------------------------------------ */

static int is_p256_prime(const BigNumber *m)
{
	uint32_t i;
	if (m->limbs != 8)
		return 0;
	for (i = 0; i < 8; i++) {
		uint32_t idx = (7 - i) * 4;
		uint32_t w = ((uint32_t)p256_prime_bytes[idx] << 24) |
					 ((uint32_t)p256_prime_bytes[idx + 1] << 16) |
					 ((uint32_t)p256_prime_bytes[idx + 2] << 8) |
					 (uint32_t)p256_prime_bytes[idx + 3];
		if (m->d[i] != w)
			return 0;
	}
	return 1;
}

static int is_p384_prime(const BigNumber *m)
{
	uint32_t i;
	if (m->limbs != 12)
		return 0;
	for (i = 0; i < 12; i++) {
		uint32_t idx = (11 - i) * 4;
		uint32_t w = ((uint32_t)p384_prime_bytes[idx] << 24) |
					 ((uint32_t)p384_prime_bytes[idx + 1] << 16) |
					 ((uint32_t)p384_prime_bytes[idx + 2] << 8) |
					 (uint32_t)p384_prime_bytes[idx + 3];
		if (m->d[i] != w)
			return 0;
	}
	return 1;
}

/*
 * Generic reduction of a 2n-limb product modulo an n-limb modulus.
 * Uses bit-by-bit long division: process product bits from MSB to LSB,
 * maintaining a running remainder r < modulus.  Each step shifts r left,
 * brings in one product bit, then conditionally subtracts the modulus.
 * Works for arbitrary moduli (not just P-256).
 */
static BigNumber reduce_generic(const uint64_t *prod, const BigNumber *modulus)
{
	uint32_t n = clamp_limbs(modulus->limbs);
	BigNumber r = fun_bignumber_zero(n);
	int total_bits = (int)(n * 2 * 32);
	int b;

	for (b = total_bits - 1; b >= 0; b--) {
		uint32_t in_bit = (uint32_t)((prod[b / 32] >> (b % 32)) & 1);
		uint32_t carry = in_bit;
		uint32_t borrow, sel, mask, i;
		BigNumber diff;

		for (i = 0; i < n; i++) {
			uint32_t nc = r.d[i] >> 31;
			r.d[i] = (r.d[i] << 1) | carry;
			carry = nc;
		}
		/* Branchless conditional subtract: subtract when the shifted
		   remainder overflowed the top bit (carry) or is >= modulus
		   (no borrow from r - modulus). */
		diff = bn_sub_borrow(&r, modulus, &borrow);
		sel = carry | (borrow ^ 1u);
		mask = (uint32_t)0 - sel;
		for (i = 0; i < n; i++)
			r.d[i] = r.d[i] ^ (mask & (r.d[i] ^ diff.d[i]));
	}
	return r;
}

/*
 * Fast NIST P-256 reduction.
 * p = 2^256 - delta, delta = 2^256 - p.
 * x = hi*2^256 + lo; x mod p = hi*delta + lo (applied iteratively).
 */
static BigNumber reduce_p256(const uint64_t *prod, const BigNumber *modulus)
{
	uint32_t n = clamp_limbs(modulus->limbs);
	BigNumber delta = fun_bignumber_from_bytes(8, p256_delta_bytes);
	BigNumber lo = fun_bignumber_zero(n);
	BigNumber hi = fun_bignumber_zero(n);
	uint32_t i;
	uint32_t iter;

	/* Caller guarantees is_p256_prime(modulus), so n == 8. */
	for (i = 0; i < n; i++) {
		lo.d[i] = (uint32_t)prod[i];
		hi.d[i] = (uint32_t)prod[i + n];
	}

	/* Fixed iteration count (no secret-dependent early exit). Once hi
	   reaches zero the extra rounds are no-ops (0*delta + lo == lo). */
	for (iter = 0; iter < 32; iter++) {
		uint64_t acc[2 * BIGNUMBER_MAX_LIMBS];
		uint32_t n2 = n * 2;
		uint64_t carry = 0;

		fun_bignumber_multiply_wide(acc, &hi, &delta);
		for (i = n2; i < 2 * BIGNUMBER_MAX_LIMBS; i++)
			acc[i] = 0;

		for (i = 0; i < n; i++) {
			uint64_t s = acc[i] + (uint64_t)lo.d[i] + carry;
			acc[i] = s & 0xFFFFFFFFULL;
			carry = s >> 32;
		}
		/* Propagate the carry over the whole high half.  The bound is
		   public (n2 depends on the modulus width only); once carry is
		   zero the remaining iterations are no-ops. */
		for (i = n; i < n2; i++) {
			uint64_t s = acc[i] + carry;
			acc[i] = s & 0xFFFFFFFFULL;
			carry = s >> 32;
		}

		for (i = 0; i < n; i++) {
			lo.d[i] = (uint32_t)acc[i];
			hi.d[i] = (uint32_t)acc[i + n];
		}
	}

	/* Final branchless conditional subtract (lo < 2*modulus). */
	{
		uint32_t borrow, mask, i;
		BigNumber diff = bn_sub_borrow(&lo, modulus, &borrow);
		mask = (uint32_t)0 - (borrow ^ 1u);
		for (i = 0; i < n; i++)
			lo.d[i] = lo.d[i] ^ (mask & (lo.d[i] ^ diff.d[i]));
	}
	return lo;
}

/*
 * Fast NIST P-384 reduction.
 * p = 2^384 - delta, delta = 2^384 - p = 2^128 + 2^96 - 2^32 + 1.
 * x = hi*2^384 + lo; x mod p = hi*delta + lo (applied iteratively).
 * delta is sparse (four terms), so hi*delta is four shifted limb
 * add/sub passes rather than a full 12x12 schoolbook multiply.
 * Same structure as reduce_p256, widened to 12 limbs.
 */

/* acc[0..acc_len) += src shifted left by `words` limbs. */
static void bn_acc_add_shifted(uint32_t *acc, uint32_t acc_len,
							   const BigNumber *src, uint32_t words)
{
	uint64_t carry = 0;
	uint32_t m;
	uint32_t i;

	/* Two fixed-length loops; both bounds (words, src->limbs, acc_len)
	   are public widths, so the iteration count never depends on the
	   operand values, and the carry is always propagated to the end. */
	m = words + src->limbs;
	if (m > acc_len)
		m = acc_len;
	for (i = words; i < m; i++) {
		uint64_t s = (uint64_t)acc[i] + src->d[i - words] + carry;
		acc[i] = (uint32_t)s;
		carry = s >> 32;
	}
	for (i = m; i < acc_len; i++) {
		uint64_t s = (uint64_t)acc[i] + carry;
		acc[i] = (uint32_t)s;
		carry = s >> 32;
	}
}

/* acc[0..acc_len) -= src shifted left by `words` limbs (caller guarantees
   acc >= src shifted). */
static void bn_acc_sub_shifted(uint32_t *acc, uint32_t acc_len,
							   const BigNumber *src, uint32_t words)
{
	uint64_t borrow = 0;
	uint32_t m;
	uint32_t i;

	/* Same fixed-length structure as the add variant: the loop bounds
	   are public widths, the borrow comes from the wrapped high word. */
	m = words + src->limbs;
	if (m > acc_len)
		m = acc_len;
	for (i = words; i < m; i++) {
		uint64_t s = (uint64_t)acc[i] - (uint64_t)src->d[i - words] - borrow;
		acc[i] = (uint32_t)s;
		borrow = (s >> 32) & 1u;
	}
	for (i = m; i < acc_len; i++) {
		uint64_t s = (uint64_t)acc[i] - borrow;
		acc[i] = (uint32_t)s;
		borrow = (s >> 32) & 1u;
	}
}

static BigNumber reduce_p384(const uint64_t *prod, const BigNumber *modulus)
{
	uint32_t n = clamp_limbs(modulus->limbs);
	BigNumber lo = fun_bignumber_zero(n);
	BigNumber hi = fun_bignumber_zero(n);
	uint32_t i;
	uint32_t iter;

	/* Caller guarantees is_p384_prime(modulus), so n == 12. */
	for (i = 0; i < n; i++) {
		lo.d[i] = (uint32_t)prod[i];
		hi.d[i] = (uint32_t)prod[i + n];
	}

	/* Fixed iteration count (no secret-dependent early exit). The sparse
	   delta is ~2^128, so fold 1 leaves hi < 2^129 and fold 2 leaves
	   hi <= 1; fold 3 clears a possible hi == 1, after which the value
	   is < 2^384. Since 2^384 < 2p, the single final masked conditional
	   subtract returns < p. */
	for (iter = 0; iter < 4; iter++) {
		uint32_t acc[2 * BIGNUMBER_MAX_LIMBS];
		uint32_t n2 = n * 2;
		uint64_t carry = 0;

		for (i = 0; i < n2; i++)
			acc[i] = 0;
		/* acc = hi * delta with delta = 2^128 + 2^96 - 2^32 + 1.
		   Add the positive terms first so the running value never goes
		   negative before the 2^32 term is subtracted. */
		bn_acc_add_shifted(acc, n2, &hi, 4);
		bn_acc_add_shifted(acc, n2, &hi, 3);
		bn_acc_add_shifted(acc, n2, &hi, 0);
		bn_acc_sub_shifted(acc, n2, &hi, 1);
		/* acc += lo */
		for (i = 0; i < n; i++) {
			uint64_t s = acc[i] + (uint64_t)lo.d[i] + carry;
			acc[i] = (uint32_t)s;
			carry = s >> 32;
		}
		for (i = n; i < n2; i++) {
			uint64_t s = acc[i] + carry;
			acc[i] = (uint32_t)s;
			carry = s >> 32;
		}
		for (i = 0; i < n; i++) {
			lo.d[i] = acc[i];
			hi.d[i] = acc[i + n];
		}
	}

	/* Final branchless conditional subtract (lo < 2*modulus). */
	{
		uint32_t borrow, mask, i;
		BigNumber diff = bn_sub_borrow(&lo, modulus, &borrow);
		mask = (uint32_t)0 - (borrow ^ 1u);
		for (i = 0; i < n; i++)
			lo.d[i] = lo.d[i] ^ (mask & (lo.d[i] ^ diff.d[i]));
	}
	return lo;
}

BigNumber fun_bignumber_modular_multiply(const BigNumber *a, const BigNumber *b,
										 const BigNumber *modulus)
{
	uint64_t prod[2 * BIGNUMBER_MAX_LIMBS];
	uint32_t i;

	for (i = 0; i < 2 * BIGNUMBER_MAX_LIMBS; i++)
		prod[i] = 0;

	fun_bignumber_multiply_wide(prod, a, b);

	if (is_p256_prime(modulus))
		return reduce_p256(prod, modulus);
	if (is_p384_prime(modulus))
		return reduce_p384(prod, modulus);
	return reduce_generic(prod, modulus);
}

/* ------------------------------------------------------------------
 * Modular inverse - constant-time binary extended GCD.
 *
 * Runs a fixed 2*bits + 2 iterations; every operand-dependent decision
 * is expressed as a masked update instead of a branch, and every borrow
 * is derived from the wrapped high word of a 64-bit subtraction, so the
 * control flow and the memory access pattern do not depend on the
 * operand values.
 *
 * Scope of the constant-time claim: this function and its reduction /
 * multiply path (bn_sub_borrow, bn_sub_borrow_n, bn_acc_add_shifted,
 * bn_acc_sub_shifted, bn_is_zero_mask, bn_is_one_mask, bn_cswap_limbs,
 * bn_halve_mod, reduce_p256, reduce_p384, reduce_generic and
 * fun_bignumber_multiply_wide).  The general
 * bignumber helpers fun_bignumber_compare, the division helpers and
 * fun_bignumber_modular_pow still contain data-dependent early exits and
 * must not be used on secret values.
 *
 * Valid for odd prime moduli.  Returns zero when there is no inverse
 * (including a == 0, which falls out of the "no unit element" path).
 * ------------------------------------------------------------------ */

/* Branchless conditional swap of the low n limbs of two BigNumbers.
   n comes from the modulus width, never from the values. */
static void bn_cswap_limbs(BigNumber *a, BigNumber *b, uint32_t bit, uint32_t n)
{
	uint32_t mask = (uint32_t)0 - (bit & 1u);
	uint32_t i;

	for (i = 0; i < n; i++) {
		uint32_t t = mask & (a->d[i] ^ b->d[i]);
		a->d[i] ^= t;
		b->d[i] ^= t;
	}
}

/* r = a - b over n limbs (mod 2^(32n)); returns the final borrow. */
static uint32_t bn_sub_borrow_n(uint32_t *r, const uint32_t *a,
								const uint32_t *b, uint32_t n)
{
	uint64_t borrow = 0;
	uint32_t i;

	for (i = 0; i < n; i++) {
		uint64_t d = (uint64_t)a[i] - (uint64_t)b[i] - borrow;
		r[i] = (uint32_t)d;
		borrow = (d >> 32) & 1u;
	}
	return (uint32_t)borrow;
}

/* 1 when x == 0, else 0, without a value-dependent branch. */
static uint32_t bn_is_zero_mask(const BigNumber *x, uint32_t n)
{
	uint32_t acc = 0;
	uint32_t i;

	for (i = 0; i < n; i++)
		acc |= x->d[i];
	return ((acc | (0u - acc)) >> 31) ^ 1u;
}

/* 1 when x == 1, else 0, without a value-dependent branch. */
static uint32_t bn_is_one_mask(const BigNumber *x, uint32_t n)
{
	uint32_t acc = x->d[0] ^ 1u;
	uint32_t i;

	for (i = 1; i < n; i++)
		acc |= x->d[i];
	return ((acc | (0u - acc)) >> 31) ^ 1u;
}

/*
 * r = (x + (x odd ? modulus : 0)) >> 1, for odd modulus.
 * Equivalent to multiplying x by (modulus+1)/2 = 1/2 (mod modulus).
 */
static BigNumber bn_halve_mod(const BigNumber *x, const BigNumber *modulus)
{
	uint32_t n = clamp_limbs(x->limbs);
	uint32_t mask = (uint32_t)0 - (x->d[0] & 1u);
	uint32_t sums[BIGNUMBER_MAX_LIMBS];
	uint32_t carry = 0;
	uint32_t i;
	BigNumber r = fun_bignumber_zero(n);

	for (i = 0; i < n; i++) {
		uint64_t s = (uint64_t)x->d[i] +
					 (uint64_t)(modulus->d[i] & mask) + carry;
		sums[i] = (uint32_t)s;
		carry = (uint32_t)(s >> 32);
	}
	/* The sum is even, so shifting right by one is exact.  Bit j of the
	   result is bit j+1 of the sum; the final bit comes from the carry. */
	for (i = 0; i < n; i++) {
		uint32_t upper = (i + 1 < n) ? sums[i + 1] : (uint32_t)carry;
		r.d[i] = (sums[i] >> 1) | (upper << 31);
	}
	return r;
}

BigNumber fun_bignumber_modular_inverse(const BigNumber *a,
										const BigNumber *modulus)
{
	uint32_t n = clamp_limbs(modulus->limbs);
	uint32_t bits = n * 32;
	BigNumber one = fun_bignumber_from_u32(n, 1);
	BigNumber u, v, x0, x1;
	BigNumber a_reduced;
	BigNumber result;
	uint32_t k;
	uint32_t i;

	/* Reduce a modulo m so the operand range matches the modulus width. */
	{
		BigNumber factor = fun_bignumber_from_u32(n, 1);
		a_reduced = fun_bignumber_modular_multiply(a, &factor, modulus);
	}
	/* A zero operand needs no early return: the loop then leaves u == 0
	   and v == modulus, so neither ever equals the unit element and the
	   "no unit element" mask below already selects zero. */

	/* Invariants (mod m): x0 * a == u, x1 * a == v. */
	u = a_reduced;
	v = *modulus;
	x0 = one;
	x1 = fun_bignumber_zero(n);

	for (k = 0; k < 2 * bits + 2; k++) {
		uint32_t u_odd = u.d[0] & 1u;
		uint32_t v_odd = v.d[0] & 1u;
		uint32_t both = u_odd & v_odd;
		uint32_t lt;
		uint32_t sub_mask;
		uint32_t u_even;
		uint32_t swap_mask;
		uint32_t add_mask;
		uint32_t carry;
		uint32_t scratch[BIGNUMBER_MAX_LIMBS];
		BigNumber diff;
		BigNumber cand;
		uint64_t bw;

		/* When both are odd, order the pair so the subtraction stays
		   non-negative: swap if u < v.  u < v is the borrow of the
		   full-width difference, so no comparison branch is taken. */
		lt = bn_sub_borrow_n(scratch, u.d, v.d, n) & both;
		bn_cswap_limbs(&u, &v, lt, n);
		bn_cswap_limbs(&x0, &x1, lt, n);

		/* Both odd: u -= v; x0 -= x1 (mod m). */
		sub_mask = (uint32_t)0 - both;
		bw = 0;
		for (i = 0; i < n; i++) {
			uint64_t s = (uint64_t)u.d[i] - (uint64_t)(v.d[i] & sub_mask) - bw;
			u.d[i] = (uint32_t)s;
			bw = (s >> 32) & 1u;
		}

		diff = fun_bignumber_zero(n);
		bw = 0;
		for (i = 0; i < n; i++) {
			uint64_t s =
				(uint64_t)x0.d[i] - (uint64_t)(x1.d[i] & sub_mask) - bw;
			diff.d[i] = (uint32_t)s;
			bw = (s >> 32) & 1u;
		}
		/* If it went negative, add the modulus back. */
		add_mask = (uint32_t)0 - (uint32_t)bw;
		cand = fun_bignumber_zero(n);
		carry = 0;
		for (i = 0; i < n; i++) {
			uint64_t s = (uint64_t)diff.d[i] +
						 ((uint64_t)modulus->d[i] & add_mask) + carry;
			cand.d[i] = (uint32_t)s;
			carry = (uint32_t)(s >> 32);
		}
		for (i = 0; i < n; i++)
			x0.d[i] = diff.d[i] ^ (add_mask & (diff.d[i] ^ cand.d[i]));

		/* Exactly one of u, v is now even; halve that pair. */
		u_even = 1u - (u.d[0] & 1u);
		swap_mask = (uint32_t)0 - (u_even ^ 1u);
		bn_cswap_limbs(&u, &v, swap_mask, n);
		bn_cswap_limbs(&x0, &x1, swap_mask, n);
		u = bn_halve_mod(&u, modulus);
		x0 = bn_halve_mod(&x0, modulus);
		bn_cswap_limbs(&u, &v, swap_mask, n);
		bn_cswap_limbs(&x0, &x1, swap_mask, n);
	}

	/* Select the coefficient of the operand that reached 1. */
	{
		uint32_t u_sel = bn_is_one_mask(&u, n);
		uint32_t v_sel = bn_is_one_mask(&v, n);
		uint32_t m1 = (uint32_t)0 - u_sel;
		/* No unit element (non-invertible operand, including a == 0)
		   selects zero. */
		uint32_t none = ((u_sel | v_sel) ^ 1u) | bn_is_zero_mask(&a_reduced, n);
		uint32_t m2 = (uint32_t)0 - none;
		BigNumber zero = fun_bignumber_zero(n);

		result = x1;
		for (i = 0; i < n; i++)
			result.d[i] = result.d[i] ^ (m1 & (result.d[i] ^ x0.d[i]));
		for (i = 0; i < n; i++)
			result.d[i] = result.d[i] ^ (m2 & (result.d[i] ^ zero.d[i]));
	}
	return result;
}

/* ------------------------------------------------------------------
 * Modular exponentiation - MSB-first square-and-multiply
 * ------------------------------------------------------------------ */

BigNumber fun_bignumber_modular_pow(const BigNumber *base,
									const BigNumber *exponent,
									const BigNumber *modulus)
{
	uint32_t n = clamp_limbs(exponent->limbs);
	int total_bits = 0;
	BigNumber result = fun_bignumber_from_u32(modulus->limbs, 1);
	BigNumber b = *base;
	int i;

	/* Iterate only over the exponent's significant bits.  (Exponent values
	   are often stored at the full modulus width, e.g. RSA e=65537, so
	   iterating n*32 bits would be orders of magnitude too slow.) */
	for (i = (int)(n * 32) - 1; i >= 0; i--) {
		if ((exponent->d[i / 32] >> (i % 32)) & 1) {
			total_bits = i + 1;
			break;
		}
	}
	if (total_bits == 0)
		return result; /* exponent 0 → 1 */

	for (i = total_bits - 1; i >= 0; i--) {
		result = fun_bignumber_modular_multiply(&result, &result, modulus);
		if ((exponent->d[i / 32] >> (i % 32)) & 1)
			result = fun_bignumber_modular_multiply(&result, &b, modulus);
	}
	return result;
}