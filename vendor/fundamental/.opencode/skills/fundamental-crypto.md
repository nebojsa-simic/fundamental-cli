---
name: fundamental-crypto
description: Crypto primitives with the Fundamental Library - SHA-256/384, HMAC, AES-128-GCM, ECDH/ECDSA on P-256 and P-384, RSA PKCS#1 v1.5 verify, X.509 parsing and chain validation
license: MIT
compatibility: Complements fundamental-expert; underpins fundamental-tls
metadata:
  author: fundamental-library
  version: "1.0"
  category: security
  related: fundamental-tls
---

# Fundamental Library - Crypto Skill

Freestanding (`-nostdlib`) cryptographic primitives for TLS and certificate
handling. Pure computation, caller-provided buffers, no allocation.

## Quick Reference

| Task | Function |
|------|----------|
| SHA-256 | `fun_crypto_sha256(in, len, out[32])` |
| SHA-384 | `fun_crypto_sha384(in, len, out[48])` |
| HMAC-SHA256 | `fun_crypto_hmac_sha256(key, klen, msg, mlen, out[32])` |
| AES-128 block encrypt | `fun_crypto_aes128_encrypt(key[16], in[16], out[16])` |
| AES-128-GCM encrypt/decrypt | `fun_crypto_aes128_gcm_encrypt/decrypt(...)` |
| ECDH P-256 | `fun_crypto_ecdh_p256(priv[32], &peer, shared[32])` |
| ECDSA P-256 verify | `fun_crypto_ecdsa_verify(hash[32], &pub, r[32], s[32])` |
| ECDSA P-384 verify | `fun_crypto_ecdsa_p384_verify(hash[48], &pub, r[48], s[48])` |
| RSA PKCS#1 v1.5 verify | `fun_crypto_rsa_verify(&key, hash, hash_len, sig, sig_len)` |
| X.509 parse (DER) | `fun_crypto_x509_parse(der, len, &cert)` |
| Chain validation | `fun_crypto_x509_validate_chain_at(certs, n, roots, nr, host, now)` |
| PEM parse | `fun_crypto_pem_parse(pem, len, ders, sizes, &n, max)` |

## RSA verification

```c
#include "fundamental/crypto/crypto.h"

/* key.modulus is big-endian; typical RSA keys are 256 (2048-bit) or
   512 (4096-bit) bytes. exponent is the public exponent (usually 65537). */
fun_crypto_rsa_key key;
/* fill key.modulus[], key.modulus_len, key.exponent */

uint8_t hash[32];                    /* e.g. SHA-256 of the signed message */
fun_crypto_sha256(msg, msg_len, hash);

int ok = fun_crypto_rsa_verify(&key, hash, sizeof(hash), sig, sig_len);
/* ok == 0 => valid */
```

## P-384 ECDSA verification

```c
fun_crypto_ec_p384_point pub;        /* 48-byte x and y */
uint8_t h[48], r[48], s[48];
fun_crypto_sha384(msg, msg_len, h);
int ok = fun_crypto_ecdsa_p384_verify(h, &pub, r, s);  /* 0 => valid */
```

## X.509 parsing and chain validation

```c
fun_crypto_x509_cert leaf, intermediate, root;

/* cert fields include key_type (P-256 / P-384 / RSA), public_key /
   public_key_p384 / rsa_key, signature_algorithm, SANs, validity, etc. */
fun_crypto_x509_parse(leaf_der, leaf_len, &leaf);

fun_crypto_x509_cert chain[2] = { leaf, intermediate };
fun_crypto_x509_cert roots[1] = { root };
int rc = fun_crypto_x509_validate_chain_at(chain, 2, roots, 1,
                                           "example.com", now_unix);
/* rc == 0 => valid; else ERROR_CODE_TLS_CERTIFICATE_* */
```

Supported certificate keys and signatures: **P-256 ECDSA, P-384 ECDSA
(ecdsa-with-SHA384), RSA (PKCS#1 v1.5, sha256/sha384/sha512 WithRSAEncryption)**.
Unknown/unsupported algorithms cause validation to fail (trust anchors with
legacy self-signatures still parse, since their own signature is not verified).

## Key types

```c
fun_crypto_ec_point        /* x[32], y[32]  — P-256 */
fun_crypto_ec_p384_point   /* x[48], y[48]  — P-384 */
fun_crypto_rsa_key         /* modulus[512], modulus_len, exponent — RSA */
```

## See Also

- `fundamental-tls.md` — TLS handshake / certificate validation built on this
- `include/fundamental/crypto/crypto.h`, `include/fundamental/bignumber/bignumber.h`