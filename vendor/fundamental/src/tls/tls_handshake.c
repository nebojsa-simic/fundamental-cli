/*
 * TLS 1.2 client handshake (RFC 5246 / RFC 5288 / RFC 6066).
 *
 * Single cipher suite: TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256.
 *
 * The handshake is a resumable state machine driven by fun_tls_handshake_step.
 * Incoming bytes are read through recv_fn; outgoing records are flushed through
 * send_fn.  Both callbacks follow the network arch-layer convention:
 *   > 0  bytes transferred
 *     1  would block
 *    -1  error
 */
#include <stdint.h>
#include <stddef.h>

#include "fundamental/tls/tls.h"
#include "fundamental/crypto/crypto.h"
#include "fundamental/random/random.h"
#include "fundamental/memory/memory.h"

#define TLS_HS_TRANSCRIPT_MAX 32768
#define TLS_HS_IN_MAX 24576
#define TLS_HS_OUT_MAX 32768
#define TLS_HS_RECBUF_MAX (TLS_RECORD_HEADER_LEN + TLS_MAX_PLAINTEXT + 64)
#define TLS_HS_MAX_CERTS 8
#define TLS_HOSTNAME_MAX 255

#define HS_PROGRESS 1
#define HS_WOULDBLOCK 0
#define HS_ERR (-1)

#define TLS_SIG_ECDSA 3
#define TLS_HASH_SHA256 4

struct TlsHandshake {
	int64_t now_unix;
	char hostname[TLS_HOSTNAME_MAX + 1];
	size_t hostname_len;
	const fun_crypto_x509_cert *roots;
	size_t num_roots;

	TlsHandshakePhase phase;
	ErrorResult error;

	uint8_t client_random[32];
	uint8_t server_random[32];
	uint8_t master_secret[48];

	uint8_t client_priv[32];
	fun_crypto_ec_point client_pub;
	int have_client_key;

	fun_crypto_ec_point server_cert_pub;
	int have_server_cert;
	fun_crypto_ec_point server_eph_pub;
	int have_server_eph;

	TlsSessionKeys keys;
	int keys_ready;

	size_t transcript_len;
	size_t hs_in_len;
	size_t recv_len;
	size_t out_len;
	size_t out_off;

	int client_cipher_active;
	int server_cipher_active;

	uint8_t transcript[TLS_HS_TRANSCRIPT_MAX];
	uint8_t hs_in[TLS_HS_IN_MAX];
	uint8_t recvbuf[TLS_HS_RECBUF_MAX];
	uint8_t outbuf[TLS_HS_OUT_MAX];
};

/* ------------------------------------------------------------------
 * Small fixed-buffer writer
 * ------------------------------------------------------------------ */
typedef struct {
	uint8_t *buf;
	size_t cap;
	size_t pos;
	int ok;
} Writer;

static void w_u8(Writer *w, uint8_t v)
{
	if (!w->ok || w->pos + 1 > w->cap) {
		w->ok = 0;
		return;
	}
	w->buf[w->pos++] = v;
}
static void w_u16(Writer *w, uint16_t v)
{
	w_u8(w, (uint8_t)(v >> 8));
	w_u8(w, (uint8_t)(v & 0xFF));
}
static void w_u24(Writer *w, uint32_t v)
{
	w_u8(w, (uint8_t)(v >> 16));
	w_u8(w, (uint8_t)(v >> 8));
	w_u8(w, (uint8_t)(v & 0xFF));
}
static void w_bytes(Writer *w, const uint8_t *b, size_t n)
{
	if (!w->ok || w->pos + n > w->cap) {
		w->ok = 0;
		return;
	}
	for (size_t i = 0; i < n; i++)
		w->buf[w->pos++] = b[i];
}

/* ------------------------------------------------------------------
 * Helpers
 * ------------------------------------------------------------------ */
static size_t hs_strlen(const char *s)
{
	size_t n = 0;
	while (s[n] != '\0')
		n++;
	return n;
}
static uint16_t rd_u16(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static uint32_t rd_u24(const uint8_t *p)
{
	return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
}

static int fail(TlsHandshake *hs, ErrorResult err)
{
	hs->phase = TLS_HS_ERROR;
	hs->error = err;
	return HS_ERR;
}

static int transcript_append(TlsHandshake *hs, const uint8_t *data, size_t len)
{
	if (hs->transcript_len + len > TLS_HS_TRANSCRIPT_MAX)
		return -1;
	for (size_t i = 0; i < len; i++)
		hs->transcript[hs->transcript_len + i] = data[i];
	hs->transcript_len += len;
	return 0;
}
static void transcript_hash(const TlsHandshake *hs, uint8_t out[32])
{
	fun_crypto_sha256(hs->transcript, hs->transcript_len, out);
}

/* ------------------------------------------------------------------
 * Output: queue + flush
 * ------------------------------------------------------------------ */
static int queue_record(TlsHandshake *hs, uint8_t content_type,
						const uint8_t *payload, size_t len, int encrypt)
{
	size_t rlen = 0;

	if (encrypt) {
		int rc = fun_tls_record_encrypt(content_type, hs->keys.client_write_key,
										hs->keys.client_write_iv,
										hs->keys.client_seq, payload, len,
										hs->outbuf + hs->out_len,
										TLS_HS_OUT_MAX - hs->out_len, &rlen);
		if (rc != TLS_RECORD_OK)
			return -1;
		hs->keys.client_seq++;
	} else {
		rlen = TLS_RECORD_HEADER_LEN + len;
		if (hs->out_len + rlen > TLS_HS_OUT_MAX)
			return -1;
		hs->outbuf[hs->out_len + 0] = content_type;
		hs->outbuf[hs->out_len + 1] = TLS_VERSION_MAJOR;
		hs->outbuf[hs->out_len + 2] = TLS_VERSION_MINOR;
		hs->outbuf[hs->out_len + 3] = (uint8_t)(len >> 8);
		hs->outbuf[hs->out_len + 4] = (uint8_t)(len & 0xFF);
		for (size_t i = 0; i < len; i++)
			hs->outbuf[hs->out_len + TLS_RECORD_HEADER_LEN + i] = payload[i];
	}
	hs->out_len += rlen;
	return 0;
}

static int flush_output(TlsHandshake *hs, TlsSendFn send_fn, void *ctx)
{
	while (hs->out_off < hs->out_len) {
		int n =
			send_fn(ctx, hs->outbuf + hs->out_off, hs->out_len - hs->out_off);
		if (n > 0)
			hs->out_off += (size_t)n;
		else
			return (n == 0 || n == 1) ? HS_WOULDBLOCK : HS_ERR;
	}
	hs->out_len = 0;
	hs->out_off = 0;
	return HS_PROGRESS;
}

/* ------------------------------------------------------------------
 * DER ECDSA-Sig-Value parser (SEQUENCE { INTEGER r, INTEGER s })
 * ------------------------------------------------------------------ */
static int der_int_to_fixed(const uint8_t **p, const uint8_t *end,
							uint8_t out[32])
{
	size_t len;
	const uint8_t *b;

	if (*p + 2 > end || (*p)[0] != 0x02)
		return -1;
	len = (*p)[1];
	b = *p + 2;
	if (b + len > end || len == 0 || len > 33)
		return -1;
	for (int i = 0; i < 32; i++)
		out[i] = 0;
	if (len == 33 && b[0] == 0) {
		b++;
		len--;
	}
	while (len > 32 && b[0] == 0) {
		b++;
		len--;
	}
	if (len > 32)
		return -1;
	for (size_t i = 0; i < len; i++)
		out[32 - len + i] = b[i];
	*p = b + len;
	return 0;
}

static int parse_ecdsa_signature(const uint8_t *der, size_t len, uint8_t r[32],
								 uint8_t s[32])
{
	const uint8_t *p = der;
	const uint8_t *end = der + len;
	size_t seqlen;

	if (len < 2 || p[0] != 0x30)
		return -1;
	seqlen = p[1];
	p += 2;
	if (seqlen & 0x80) {
		size_t nb = seqlen & 0x7F;
		if (nb == 0 || nb > 2 || p + nb > end)
			return -1;
		seqlen = 0;
		for (size_t i = 0; i < nb; i++)
			seqlen = (seqlen << 8) | p[i];
		p += nb;
	}
	if (p + seqlen > end)
		return -1;
	if (der_int_to_fixed(&p, end, r) != 0)
		return -1;
	if (der_int_to_fixed(&p, end, s) != 0)
		return -1;
	return 0;
}

/* ------------------------------------------------------------------
 * Outgoing message construction
 * ------------------------------------------------------------------ */
static int build_client_hello(TlsHandshake *hs, uint8_t *msg, size_t cap,
							  size_t *out_len)
{
	Writer w = { msg, cap, 0, 1 };
	uint8_t ext[512];
	Writer ew = { ext, sizeof(ext), 0, 1 };
	uint8_t rand28[28];
	size_t body_len;

	hs->client_random[0] = (uint8_t)(hs->now_unix >> 24);
	hs->client_random[1] = (uint8_t)(hs->now_unix >> 16);
	hs->client_random[2] = (uint8_t)(hs->now_unix >> 8);
	hs->client_random[3] = (uint8_t)(hs->now_unix);
	if (fun_random_bytes(rand28, sizeof(rand28)) != 0)
		return -1;
	for (size_t i = 0; i < 28; i++)
		hs->client_random[4 + i] = rand28[i];

	/* SNI */
	w_u16(&ew, 0x0000);
	w_u16(&ew, (uint16_t)(2 + 1 + 2 + hs->hostname_len));
	w_u16(&ew, (uint16_t)(1 + 2 + hs->hostname_len));
	w_u8(&ew, 0);
	w_u16(&ew, (uint16_t)hs->hostname_len);
	w_bytes(&ew, (const uint8_t *)hs->hostname, hs->hostname_len);
	/* supported_groups: secp256r1 */
	w_u16(&ew, 0x000A);
	w_u16(&ew, 4);
	w_u16(&ew, 2);
	w_u16(&ew, 0x0017);
	/* ec_point_formats: uncompressed */
	w_u16(&ew, 0x000B);
	w_u16(&ew, 2);
	w_u8(&ew, 1);
	w_u8(&ew, 0);
	/* signature_algorithms: ecdsa_secp256r1_sha256 */
	w_u16(&ew, 0x000D);
	w_u16(&ew, 4);
	w_u16(&ew, 2);
	w_u16(&ew, 0x0403);
	if (!ew.ok)
		return -1;

	body_len = 2 + 32 + 1 + 2 + 2 + 1 + 1 + 2 + ew.pos;
	w_u8(&w, TLS_HANDSHAKE_CLIENT_HELLO);
	w_u24(&w, (uint32_t)body_len);
	w_u16(&w, TLS_VERSION);
	w_bytes(&w, hs->client_random, 32);
	w_u8(&w, 0); /* session id length */
	w_u16(&w, 2); /* cipher suites length */
	w_u16(&w, TLS_CIPHER_ECDHE_ECDSA_AES128_GCM_SHA256);
	w_u8(&w, 1); /* compression methods length */
	w_u8(&w, 0);
	w_u16(&w, (uint16_t)ew.pos);
	w_bytes(&w, ext, ew.pos);
	if (!w.ok)
		return -1;
	*out_len = w.pos;
	return 0;
}

static int generate_client_key(TlsHandshake *hs)
{
	for (int attempt = 0; attempt < 16; attempt++) {
		if (fun_random_bytes(hs->client_priv, 32) != 0)
			return -1;
		if (fun_crypto_ec_p256_public_key(hs->client_priv, &hs->client_pub) ==
			0) {
			hs->have_client_key = 1;
			return 0;
		}
	}
	return -1;
}

/* Append to transcript, queue as a record, and flush. */
static int emit(TlsHandshake *hs, const uint8_t *msg, size_t len, int encrypt,
				TlsSendFn send_fn, void *ctx)
{
	if (transcript_append(hs, msg, len) != 0)
		return -1;
	if (queue_record(hs, TLS_CONTENT_HANDSHAKE, msg, len, encrypt) != 0)
		return -1;
	return flush_output(hs, send_fn, ctx);
}

/* ------------------------------------------------------------------
 * Incoming record handling
 * ------------------------------------------------------------------ */
static int process_handshake_bytes(TlsHandshake *hs);

static int read_record(TlsHandshake *hs, TlsRecvFn recv_fn, void *ctx)
{
	size_t need = 0;
	uint8_t content_type = 0;
	size_t length = 0;

	for (;;) {
		if (hs->recv_len >= TLS_RECORD_HEADER_LEN) {
			if (fun_tls_record_parse_header(hs->recvbuf, &content_type,
											&length) != TLS_RECORD_OK)
				return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
			need = TLS_RECORD_HEADER_LEN + length;
			if (hs->recv_len >= need)
				break;
		}
		{
			size_t got = 0;
			int n = recv_fn(ctx, hs->recvbuf + hs->recv_len,
							TLS_HS_RECBUF_MAX - hs->recv_len, &got);
			if (n == 1)
				return HS_WOULDBLOCK;
			if (n < 0)
				return fail(hs, ERROR_RESULT_NETWORK_RECEIVE_FAILED);
			if (n == 0 && got == 0)
				return fail(hs, ERROR_RESULT_NETWORK_CLOSED);
			hs->recv_len += (got > 0) ? got : (size_t)n;
		}
	}

	if (content_type == TLS_CONTENT_CHANGE_CIPHER_SPEC) {
		const uint8_t *payload = hs->recvbuf + TLS_RECORD_HEADER_LEN;
		if (length != 1 || payload[0] != 1)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (hs->phase != TLS_HS_WAIT_CHANGE_CIPHER_SPEC)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		hs->server_cipher_active = 1;
		hs->keys.server_seq = 0;
		hs->phase = TLS_HS_WAIT_FINISHED;
	} else if (content_type == TLS_CONTENT_ALERT) {
		return fail(hs, ERROR_RESULT_TLS_HANDSHAKE_FAILED);
	} else if (content_type == TLS_CONTENT_HANDSHAKE) {
		if (hs->server_cipher_active) {
			uint8_t flash[TLS_MAX_PLAINTEXT];
			size_t plen = 0;
			uint8_t pct = 0;
			int rc = fun_tls_record_decrypt(hs->keys.server_write_key,
											hs->keys.server_write_iv,
											hs->keys.server_seq, hs->recvbuf,
											need, flash, sizeof(flash), &pct,
											&plen);
			hs->keys.server_seq++;
			if (rc == TLS_RECORD_ERR_BAD_MAC)
				return fail(hs, ERROR_RESULT_TLS_BAD_RECORD_MAC);
			if (rc != TLS_RECORD_OK || pct != TLS_CONTENT_HANDSHAKE)
				return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
			if (hs->hs_in_len + plen > TLS_HS_IN_MAX)
				return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
			for (size_t i = 0; i < plen; i++)
				hs->hs_in[hs->hs_in_len + i] = flash[i];
			hs->hs_in_len += plen;
		} else {
			if (hs->hs_in_len + length > TLS_HS_IN_MAX)
				return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
			for (size_t i = 0; i < length; i++)
				hs->hs_in[hs->hs_in_len + i] =
					hs->recvbuf[TLS_RECORD_HEADER_LEN + i];
			hs->hs_in_len += length;
		}
	} else {
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	}

	{
		size_t rem = hs->recv_len - need;
		for (size_t i = 0; i < rem; i++)
			hs->recvbuf[i] = hs->recvbuf[need + i];
		hs->recv_len = rem;
	}
	return HS_PROGRESS;
}

static void hs_consume(TlsHandshake *hs, size_t n)
{
	size_t rem = hs->hs_in_len - n;
	for (size_t i = 0; i < rem; i++)
		hs->hs_in[i] = hs->hs_in[n + i];
	hs->hs_in_len = rem;
}

/* ------------------------------------------------------------------
 * Message processors
 * ------------------------------------------------------------------ */
static int parse_certificate(TlsHandshake *hs, const uint8_t *body,
							 size_t body_len)
{
	fun_crypto_x509_cert certs[TLS_HS_MAX_CERTS];
	uint32_t list_len;
	const uint8_t *p;
	const uint8_t *end;
	size_t n = 0;
	int vr;

	if (body_len < 3)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	list_len = rd_u24(body);
	if ((size_t)list_len + 3 != body_len)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	p = body + 3;
	end = p + list_len;

	while (p < end && n < TLS_HS_MAX_CERTS) {
		uint32_t clen;
		if (p + 3 > end)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		clen = rd_u24(p);
		p += 3;
		if (p + clen > end)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (fun_crypto_x509_parse(p, clen, &certs[n]) != 0)
			return fail(hs, ERROR_RESULT_TLS_CERTIFICATE_INVALID);
		n++;
		p += clen;
	}
	if (n == 0)
		return fail(hs, ERROR_RESULT_TLS_CERTIFICATE_INVALID);

	vr = fun_crypto_x509_validate_chain_at(certs, n, hs->roots, hs->num_roots,
										   hs->hostname, hs->now_unix);
	if (vr == ERROR_CODE_TLS_CERTIFICATE_EXPIRED)
		return fail(hs, ERROR_RESULT_TLS_CERTIFICATE_EXPIRED);
	if (vr == ERROR_CODE_TLS_HOSTNAME_MISMATCH)
		return fail(hs, ERROR_RESULT_TLS_HOSTNAME_MISMATCH);
	if (vr != 0)
		return fail(hs, ERROR_RESULT_TLS_CERTIFICATE_INVALID);

	if (!certs[0].public_key_valid)
		return fail(hs, ERROR_RESULT_TLS_CERTIFICATE_INVALID);
	hs->server_cert_pub = certs[0].public_key;
	hs->have_server_cert = 1;
	return 0;
}

static int process_server_hello(TlsHandshake *hs, const uint8_t *body,
								size_t len)
{
	size_t pos = 0;
	uint16_t version, cipher;
	uint8_t sid_len;

	if (len < 2 + 32 + 1)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	version = rd_u16(body + pos);
	pos += 2;
	if (version != TLS_VERSION)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	for (int i = 0; i < 32; i++)
		hs->server_random[i] = body[pos + i];
	pos += 32;
	sid_len = body[pos++];
	if (pos + sid_len + 3 > len)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	pos += sid_len;
	cipher = rd_u16(body + pos);
	pos += 2;
	if (cipher != TLS_CIPHER_ECDHE_ECDSA_AES128_GCM_SHA256)
		return fail(hs, ERROR_RESULT_TLS_UNSUPPORTED_CIPHER);
	pos += 1; /* compression method */
	hs->phase = TLS_HS_WAIT_CERTIFICATE;
	return 0;
}

static int process_server_key_exchange(TlsHandshake *hs, const uint8_t *body,
									   size_t len)
{
	size_t pos = 0;
	uint8_t curve_type, pub_len;
	size_t params_len;
	uint8_t signed_hash[32];
	uint8_t signed_msg[32 + 32 + 256];
	size_t smlen = 0;
	uint8_t rh[32], sh[32];

	if (len < 4)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	curve_type = body[pos++];
	if (curve_type != 3)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	if (rd_u16(body + pos) != 0x0017)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	pos += 2;
	pub_len = body[pos++];
	if (pub_len != 65 || pos + pub_len > len)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	if (body[pos] != 0x04)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	for (int i = 0; i < 32; i++)
		hs->server_eph_pub.x[i] = body[pos + 1 + i];
	for (int i = 0; i < 32; i++)
		hs->server_eph_pub.y[i] = body[pos + 1 + 32 + i];
	hs->have_server_eph = 1;
	params_len = pos + pub_len;
	pos += pub_len;

	if (pos + 4 > len)
		return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
	{
		uint8_t hash_alg = body[pos];
		uint8_t sig_alg = body[pos + 1];
		uint16_t sig_len = rd_u16(body + pos + 2);
		pos += 4;
		if (hash_alg != TLS_HASH_SHA256 || sig_alg != TLS_SIG_ECDSA)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (pos + sig_len > len)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);

		for (int i = 0; i < 32; i++)
			signed_msg[smlen++] = hs->client_random[i];
		for (int i = 0; i < 32; i++)
			signed_msg[smlen++] = hs->server_random[i];
		for (size_t i = 0; i < params_len; i++)
			signed_msg[smlen++] = body[i];
		fun_crypto_sha256(signed_msg, smlen, signed_hash);

		if (parse_ecdsa_signature(body + pos, sig_len, rh, sh) != 0)
			return fail(hs, ERROR_RESULT_CRYPTO_BAD_SIGNATURE);
		if (!hs->have_server_cert)
			return fail(hs, ERROR_RESULT_TLS_CERTIFICATE_INVALID);
		if (fun_crypto_ecdsa_verify(signed_hash, &hs->server_cert_pub, rh,
									sh) != 0)
			return fail(hs, ERROR_RESULT_CRYPTO_VERIFY_FAILED);
	}
	hs->phase = TLS_HS_WAIT_SERVER_HELLO_DONE;
	return 0;
}

static int process_handshake_bytes(TlsHandshake *hs)
{
	uint8_t type;
	uint32_t mlen;
	const uint8_t *body;
	size_t total;

	if (hs->hs_in_len < 4)
		return HS_WOULDBLOCK;
	type = hs->hs_in[0];
	mlen = rd_u24(hs->hs_in + 1);
	total = 4 + mlen;
	if (hs->hs_in_len < total)
		return HS_WOULDBLOCK;
	body = hs->hs_in + 4;

	switch (hs->phase) {
	case TLS_HS_WAIT_SERVER_HELLO:
		if (type != TLS_HANDSHAKE_SERVER_HELLO)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (transcript_append(hs, hs->hs_in, total) != 0)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (process_server_hello(hs, body, mlen) != 0)
			return HS_ERR;
		hs_consume(hs, total);
		return HS_PROGRESS;
	case TLS_HS_WAIT_CERTIFICATE:
		if (type != TLS_HANDSHAKE_CERTIFICATE)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (transcript_append(hs, hs->hs_in, total) != 0)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (parse_certificate(hs, body, mlen) != 0)
			return HS_ERR;
		hs->phase = TLS_HS_WAIT_SERVER_KEY_EXCHANGE;
		hs_consume(hs, total);
		return HS_PROGRESS;
	case TLS_HS_WAIT_SERVER_KEY_EXCHANGE:
		if (type != TLS_HANDSHAKE_SERVER_KEY_EXCHANGE)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (transcript_append(hs, hs->hs_in, total) != 0)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (process_server_key_exchange(hs, body, mlen) != 0)
			return HS_ERR;
		hs_consume(hs, total);
		return HS_PROGRESS;
	case TLS_HS_WAIT_SERVER_HELLO_DONE:
		if (type != TLS_HANDSHAKE_SERVER_HELLO_DONE)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (transcript_append(hs, hs->hs_in, total) != 0)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		hs->phase = TLS_HS_SEND_CLIENT_KEY_EXCHANGE;
		hs_consume(hs, total);
		return HS_PROGRESS;
	case TLS_HS_WAIT_FINISHED: {
		uint8_t th[32], expected[12];
		if (type != TLS_HANDSHAKE_FINISHED)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		if (mlen != 12)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		transcript_hash(hs, th);
		if (fun_tls_prf_label(hs->master_secret, 48, "server finished", th, 32,
							  expected, 12) != 0)
			return fail(hs, ERROR_RESULT_TLS_HANDSHAKE_FAILED);
		for (int i = 0; i < 12; i++)
			if (body[i] != expected[i])
				return fail(hs, ERROR_RESULT_TLS_HANDSHAKE_FAILED);
		if (transcript_append(hs, hs->hs_in, total) != 0)
			return fail(hs, ERROR_RESULT_TLS_PROTOCOL_ERROR);
		hs->phase = TLS_HS_CONNECTED;
		hs_consume(hs, total);
		return HS_PROGRESS;
	}
	default:
		return HS_WOULDBLOCK;
	}
}

/* ------------------------------------------------------------------
 * Step construction for send phases
 * ------------------------------------------------------------------ */
static int build_client_key_exchange(TlsHandshake *hs, uint8_t *full,
									 size_t *full_len)
{
	uint8_t shared[32];
	uint8_t seed[64];
	size_t blen = 1 + 1 + 32 + 32;

	if (!hs->have_server_eph)
		return -1;
	if (!hs->have_client_key && generate_client_key(hs) != 0)
		return -1;
	if (fun_crypto_ecdh_p256(hs->client_priv, &hs->server_eph_pub, shared) != 0)
		return -1;

	full[0] = TLS_HANDSHAKE_CLIENT_KEY_EXCHANGE;
	full[1] = 0;
	full[2] = 0;
	full[3] = (uint8_t)blen;
	full[4] = 65;
	full[5] = 0x04;
	for (int i = 0; i < 32; i++)
		full[6 + i] = hs->client_pub.x[i];
	for (int i = 0; i < 32; i++)
		full[6 + 32 + i] = hs->client_pub.y[i];

	for (int i = 0; i < 32; i++)
		seed[i] = hs->client_random[i];
	for (int i = 0; i < 32; i++)
		seed[32 + i] = hs->server_random[i];
	if (fun_tls_prf_label(shared, 32, "master secret", seed, 64,
						  hs->master_secret, 48) != 0)
		return -1;
	fun_tls_derive_keys(hs->master_secret, hs->client_random, hs->server_random,
						&hs->keys);
	hs->keys_ready = 1;

	*full_len = 4 + blen;
	return 0;
}

/* ------------------------------------------------------------------
 * Public API
 * ------------------------------------------------------------------ */
TlsHandshake *
fun_tls_handshake_create(const char *hostname,
						 const fun_crypto_x509_cert *trusted_roots,
						 size_t num_roots, int64_t now_unix)
{
	MemoryResult mr = fun_memory_allocate(sizeof(TlsHandshake));
	TlsHandshake *hs;
	uint8_t *p;

	if (fun_error_is_error(mr.error))
		return (TlsHandshake *)0;
	hs = (TlsHandshake *)mr.value;
	p = (uint8_t *)hs;
	for (size_t i = 0; i < sizeof(TlsHandshake); i++)
		p[i] = 0;

	hs->now_unix = now_unix;
	hs->roots = trusted_roots;
	hs->num_roots = num_roots;
	hs->phase = TLS_HS_SEND_CLIENT_HELLO;
	hs->error = ERROR_RESULT_NO_ERROR;
	if (hostname) {
		size_t n = hs_strlen(hostname);
		if (n > TLS_HOSTNAME_MAX)
			n = TLS_HOSTNAME_MAX;
		for (size_t i = 0; i < n; i++)
			hs->hostname[i] = hostname[i];
		hs->hostname[n] = '\0';
		hs->hostname_len = n;
	}
	return hs;
}

TlsHandshakePhase fun_tls_handshake_phase(const TlsHandshake *hs)
{
	return hs ? hs->phase : TLS_HS_ERROR;
}

const TlsSessionKeys *fun_tls_handshake_keys(const TlsHandshake *hs)
{
	if (!hs || !hs->keys_ready)
		return (const TlsSessionKeys *)0;
	return &hs->keys;
}

ErrorResult fun_tls_handshake_error(const TlsHandshake *hs)
{
	return hs ? hs->error : ERROR_RESULT_TLS_HANDSHAKE_FAILED;
}

void fun_tls_handshake_destroy(TlsHandshake *hs)
{
	Memory m;
	if (!hs)
		return;
	m = (Memory)hs;
	fun_memory_free(&m);
}

int fun_tls_handshake_step(TlsHandshake *hs, TlsSendFn send_fn,
						   TlsRecvFn recv_fn, void *ctx)
{
	if (!hs)
		return TLS_HS_FAILED;
	if (hs->phase == TLS_HS_CONNECTED)
		return TLS_HS_DONE;
	if (hs->phase == TLS_HS_ERROR)
		return TLS_HS_FAILED;

	for (;;) {
		int r = flush_output(hs, send_fn, ctx);
		if (r == HS_WOULDBLOCK)
			return TLS_HS_PENDING;
		if (r == HS_ERR)
			return TLS_HS_FAILED;

		switch (hs->phase) {
		case TLS_HS_SEND_CLIENT_HELLO: {
			uint8_t msg[1024];
			size_t n = 0;
			if (build_client_hello(hs, msg, sizeof(msg), &n) != 0)
				return fail(hs, ERROR_RESULT_TLS_HANDSHAKE_FAILED),
					   TLS_HS_FAILED;
			emit(hs, msg, n, 0, send_fn, ctx);
			hs->phase = TLS_HS_WAIT_SERVER_HELLO;
			break;
		}
		case TLS_HS_SEND_CLIENT_KEY_EXCHANGE: {
			uint8_t full[4 + 1 + 1 + 32 + 32];
			size_t flen = 0;
			if (build_client_key_exchange(hs, full, &flen) != 0)
				return fail(hs, ERROR_RESULT_TLS_HANDSHAKE_FAILED),
					   TLS_HS_FAILED;
			emit(hs, full, flen, 0, send_fn, ctx);
			hs->phase = TLS_HS_SEND_CHANGE_CIPHER_SPEC;
			break;
		}
		case TLS_HS_SEND_CHANGE_CIPHER_SPEC: {
			uint8_t ccs = 1;
			if (queue_record(hs, TLS_CONTENT_CHANGE_CIPHER_SPEC, &ccs, 1, 0) !=
				0)
				return fail(hs, ERROR_RESULT_TLS_HANDSHAKE_FAILED),
					   TLS_HS_FAILED;
			hs->client_cipher_active = 1;
			hs->keys.client_seq = 0;
			hs->phase = TLS_HS_SEND_FINISHED;
			break;
		}
		case TLS_HS_SEND_FINISHED: {
			uint8_t th[32], verify[12];
			uint8_t full[4 + 12];
			transcript_hash(hs, th);
			if (fun_tls_prf_label(hs->master_secret, 48, "client finished", th,
								  32, verify, 12) != 0)
				return fail(hs, ERROR_RESULT_TLS_HANDSHAKE_FAILED),
					   TLS_HS_FAILED;
			full[0] = TLS_HANDSHAKE_FINISHED;
			full[1] = 0;
			full[2] = 0;
			full[3] = 12;
			for (int i = 0; i < 12; i++)
				full[4 + i] = verify[i];
			emit(hs, full, sizeof(full), 1, send_fn, ctx);
			hs->phase = TLS_HS_WAIT_CHANGE_CIPHER_SPEC;
			break;
		}
		default: {
			int pr = process_handshake_bytes(hs);
			if (pr == HS_ERR)
				return TLS_HS_FAILED;
			if (pr == HS_PROGRESS)
				break;
			{
				int rr = read_record(hs, recv_fn, ctx);
				if (rr == HS_WOULDBLOCK)
					return TLS_HS_PENDING;
				if (rr == HS_ERR)
					return TLS_HS_FAILED;
			}
			break;
		}
		}
	}
}