#ifndef LIBRARY_TLS_H
#define LIBRARY_TLS_H

#include <stddef.h>
#include <stdint.h>

#include "../crypto/crypto.h"
#include "../error/error.h"

/*
 * TLS module — TLS 1.2 client.
 *
 * Single cipher suite: TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256 (0xC0,0x2B).
 * Builds on the crypto primitives and the network module's TCP transport.
 * Freestanding: no C standard library dependency.
 */

/* ------------------------------------------------------------------
 * Protocol constants
 * ------------------------------------------------------------------ */

#define TLS_CONTENT_CHANGE_CIPHER_SPEC 20
#define TLS_CONTENT_ALERT 21
#define TLS_CONTENT_HANDSHAKE 22
#define TLS_CONTENT_APPLICATION_DATA 23

#define TLS_VERSION_MAJOR 3
#define TLS_VERSION_MINOR 3 /* TLS 1.2 */
#define TLS_VERSION ((TLS_VERSION_MAJOR << 8) | TLS_VERSION_MINOR)

#define TLS_CIPHER_ECDHE_ECDSA_AES128_GCM_SHA256 0xC02B

#define TLS_HANDSHAKE_CLIENT_HELLO 1
#define TLS_HANDSHAKE_SERVER_HELLO 2
#define TLS_HANDSHAKE_CERTIFICATE 11
#define TLS_HANDSHAKE_SERVER_KEY_EXCHANGE 12
#define TLS_HANDSHAKE_SERVER_HELLO_DONE 14
#define TLS_HANDSHAKE_CLIENT_KEY_EXCHANGE 16
#define TLS_HANDSHAKE_FINISHED 20

#define TLS_RECORD_HEADER_LEN 5
#define TLS_MAX_PLAINTEXT 16384
#define TLS_GCM_TAG_LEN 16
#define TLS_GCM_EXPLICIT_NONCE_LEN 8
/* header + explicit nonce + tag */
#define TLS_MAX_RECORD_OVERHEAD \
	(TLS_RECORD_HEADER_LEN + TLS_GCM_EXPLICIT_NONCE_LEN + TLS_GCM_TAG_LEN)

#define TLS_ALERT_LEVEL_WARNING 1
#define TLS_ALERT_LEVEL_FATAL 2

/* Record-layer result codes (returned by encrypt/decrypt). */
#define TLS_RECORD_OK 0
#define TLS_RECORD_ERR_BUFFER_TOO_SMALL 1
#define TLS_RECORD_ERR_BAD_MAC 2
#define TLS_RECORD_ERR_MALFORMED 3
#define TLS_RECORD_ERR_UNSUPPORTED 4

/* ------------------------------------------------------------------
 * PRF (RFC 5246 §5, P_hash with HMAC-SHA256)
 * ------------------------------------------------------------------ */

/*
 * TLS 1.2 PRF.  Computes output_len bytes into output.
 * When output_len == 0 nothing is written and 0 is returned.
 * Returns 0 on success, -1 on invalid arguments / PRF failure.
 */
int fun_tls_prf_sha256(const uint8_t *secret, size_t secret_len,
					   const uint8_t *label, size_t label_len,
					   const uint8_t *seed, size_t seed_len, uint8_t *output,
					   size_t output_len);

/*
 * Convenience wrapper: PRF(secret, label_string, seed...).
 * `label` is a NUL-terminated ASCII label such as "master secret".
 */
int fun_tls_prf_label(const uint8_t *secret, size_t secret_len,
					  const char *label, const uint8_t *seed, size_t seed_len,
					  uint8_t *output, size_t output_len);

/* ------------------------------------------------------------------
 * Record layer (AES-128-GCM, RFC 5288)
 * ------------------------------------------------------------------ */

/*
 * Encrypt a record.  Writes a complete record (5-byte header + 8-byte
 * explicit nonce + ciphertext + 16-byte tag) into `out`.
 *
 * write_key: 16-byte AES key.  write_iv: 4-byte implicit salt.
 * seq: record sequence number (used as explicit nonce).
 * plaintext_len must be <= TLS_MAX_PLAINTEXT.
 *
 * Returns TLS_RECORD_OK on success and sets *out_len to the record size,
 * or TLS_RECORD_ERR_BUFFER_TOO_SMALL if out_capacity is insufficient.
 */
int fun_tls_record_encrypt(uint8_t content_type, const uint8_t write_key[16],
						   const uint8_t write_iv[4], uint64_t seq,
						   const uint8_t *plaintext, size_t plaintext_len,
						   uint8_t *out, size_t out_capacity, size_t *out_len);

/*
 * Decrypt a complete record (header + explicit nonce + ciphertext + tag).
 * On success writes plaintext to `out`, sets *out_content_type and *out_len,
 * and returns TLS_RECORD_OK.
 * Returns TLS_RECORD_ERR_BAD_MAC on authentication failure,
 * TLS_RECORD_ERR_MALFORMED on bad framing, or
 * TLS_RECORD_ERR_BUFFER_TOO_SMALL.
 */
int fun_tls_record_decrypt(const uint8_t read_key[16], const uint8_t read_iv[4],
						   uint64_t seq, const uint8_t *record,
						   size_t record_len, uint8_t *out, size_t out_capacity,
						   uint8_t *out_content_type, size_t *out_len);

/*
 * Parse the 5-byte record header.  Returns TLS_RECORD_OK and sets
 * *content_type and *length (payload length after the header), or
 * TLS_RECORD_ERR_MALFORMED if the header is not a valid TLS 1.2 record.
 */
int fun_tls_record_parse_header(const uint8_t header[TLS_RECORD_HEADER_LEN],
								uint8_t *content_type, size_t *length);

/* ------------------------------------------------------------------
 * Session keys
 * ------------------------------------------------------------------ */

typedef struct {
	uint8_t client_write_key[16];
	uint8_t server_write_key[16];
	uint8_t client_write_iv[4];
	uint8_t server_write_iv[4];
	uint64_t client_seq;
	uint64_t server_seq;
	int client_cipher_active;
	int server_cipher_active;
} TlsSessionKeys;

/* Derive session keys from a 48-byte master secret and the two randoms. */
void fun_tls_derive_keys(const uint8_t master_secret[48],
						 const uint8_t client_random[32],
						 const uint8_t server_random[32], TlsSessionKeys *keys);

/* ------------------------------------------------------------------
 * Root CA loading
 * ------------------------------------------------------------------ */

/*
 * Parse PEM-encoded root CA certificates into parsed cert structures.
 * Only certificates whose key/signature algorithms are supported (P-256
 * ECDSA / ecdsa-with-SHA256) are accepted; others are skipped.
 * Returns the number of roots populated.
 */
size_t fun_tls_parse_pem_roots(const char *pem, size_t pem_len,
							   fun_crypto_x509_cert *roots, size_t max_roots);

/*
 * Load trusted roots for a connection: if the `tls.ca_bundle` config key is
 * set, its PEM file is parsed; otherwise the embedded default roots are used.
 * Returns the number of roots populated (may be 0).
 *
 * NOTE: this pulls in the file/config modules.  Use fun_tls_default_roots()
 * when only the embedded bundle is required.
 */
size_t fun_tls_roots_load(fun_crypto_x509_cert *roots, size_t max_roots);

/* Populate roots from the embedded default bundle only (no file/config deps). */
size_t fun_tls_default_roots(fun_crypto_x509_cert *roots, size_t max_roots);

/* ------------------------------------------------------------------
 * Handshake state machine
 * ------------------------------------------------------------------ */

typedef enum {
	TLS_HS_SEND_CLIENT_HELLO = 0,
	TLS_HS_WAIT_SERVER_HELLO,
	TLS_HS_WAIT_CERTIFICATE,
	TLS_HS_WAIT_SERVER_KEY_EXCHANGE,
	TLS_HS_WAIT_SERVER_HELLO_DONE,
	TLS_HS_SEND_CLIENT_KEY_EXCHANGE,
	TLS_HS_SEND_CHANGE_CIPHER_SPEC,
	TLS_HS_SEND_FINISHED,
	TLS_HS_WAIT_CHANGE_CIPHER_SPEC,
	TLS_HS_WAIT_FINISHED,
	TLS_HS_CONNECTED,
	TLS_HS_ERROR
} TlsHandshakePhase;

/*
 * Handshake I/O callbacks.  Each returns the number of bytes transferred,
 * 1 for "would block", or -1 on error.  The same semantics as the
 * arch-layer network calls.
 */
typedef int (*TlsSendFn)(void *ctx, const uint8_t *data, size_t len);
typedef int (*TlsRecvFn)(void *ctx, uint8_t *data, size_t len, size_t *got);

/*
 * Buffer-driven handshake state machine.
 *
 * The caller owns the connection; the handshake reads incoming handshake
 * bytes through `recv_fn` and writes outgoing records through `send_fn`.
 *
 * trusted_roots / num_roots: parsed root CA certificates used to validate the
 * server chain.  hostname: expected server name (SNI + certificate check).
 *
 * fun_tls_handshake_step advances the machine until it either blocks
 * (returns TLS_HS_PENDING), completes (TLS_HS_DONE), or fails (TLS_HS_FAILED).
 */
#define TLS_HS_PENDING 0
#define TLS_HS_DONE 1
#define TLS_HS_FAILED 2

typedef struct TlsHandshake TlsHandshake;

/* Allocate/initialise a handshake state.  Returns NULL on allocation failure. */
TlsHandshake *
fun_tls_handshake_create(const char *hostname,
						 const fun_crypto_x509_cert *trusted_roots,
						 size_t num_roots, int64_t now_unix);

/* Returns the current phase (TLS_HS_CONNECTED once complete). */
TlsHandshakePhase fun_tls_handshake_phase(const TlsHandshake *hs);

/* Returns the negotiated session keys (valid only once TLS_HS_CONNECTED). */
const TlsSessionKeys *fun_tls_handshake_keys(const TlsHandshake *hs);

/* Error descriptor after a failure. */
ErrorResult fun_tls_handshake_error(const TlsHandshake *hs);

/* Advance the handshake.  Returns one of TLS_HS_PENDING/DONE/FAILED. */
int fun_tls_handshake_step(TlsHandshake *hs, TlsSendFn send_fn,
						   TlsRecvFn recv_fn, void *ctx);

void fun_tls_handshake_destroy(TlsHandshake *hs);

#endif /* LIBRARY_TLS_H */