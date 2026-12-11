/* TLS 1.2 record layer — AES-128-GCM (RFC 5288 / RFC 5246 §6.2). */
#include <stdint.h>
#include <stddef.h>

#include "fundamental/tls/tls.h"
#include "fundamental/crypto/crypto.h"

/* Maximum record fragment we are willing to parse: 8-byte explicit nonce +
   16384 plaintext + 16 tag. */
#define TLS_MAX_FRAGMENT \
	(TLS_GCM_EXPLICIT_NONCE_LEN + TLS_MAX_PLAINTEXT + TLS_GCM_TAG_LEN)

static void write_u16_be(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)(v & 0xFF);
}

static void write_u64_be(uint8_t *p, uint64_t v)
{
	p[0] = (uint8_t)(v >> 56);
	p[1] = (uint8_t)(v >> 48);
	p[2] = (uint8_t)(v >> 40);
	p[3] = (uint8_t)(v >> 32);
	p[4] = (uint8_t)(v >> 24);
	p[5] = (uint8_t)(v >> 16);
	p[6] = (uint8_t)(v >> 8);
	p[7] = (uint8_t)(v & 0xFF);
}

static uint16_t read_u16_be(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

/* Build the 13-byte AEAD AAD:
   seq_num(8) || type(1) || version(2) || plaintext_length(2). */
static void build_aad(uint8_t aad[13], uint64_t seq, uint8_t content_type,
					  size_t plaintext_len)
{
	write_u64_be(aad, seq);
	aad[8] = content_type;
	aad[9] = TLS_VERSION_MAJOR;
	aad[10] = TLS_VERSION_MINOR;
	write_u16_be(aad + 11, (uint16_t)plaintext_len);
}

int fun_tls_record_encrypt(uint8_t content_type, const uint8_t write_key[16],
						   const uint8_t write_iv[4], uint64_t seq,
						   const uint8_t *plaintext, size_t plaintext_len,
						   uint8_t *out, size_t out_capacity, size_t *out_len)
{
	uint8_t nonce[12];
	uint8_t aad[13];
	size_t fragment_len;
	size_t record_len;

	if (!write_key || !write_iv || !out || !out_len)
		return TLS_RECORD_ERR_MALFORMED;
	if (plaintext_len > TLS_MAX_PLAINTEXT)
		return TLS_RECORD_ERR_MALFORMED;
	if (!plaintext && plaintext_len > 0)
		return TLS_RECORD_ERR_MALFORMED;

	fragment_len = TLS_GCM_EXPLICIT_NONCE_LEN + plaintext_len + TLS_GCM_TAG_LEN;
	record_len = TLS_RECORD_HEADER_LEN + fragment_len;
	if (out_capacity < record_len)
		return TLS_RECORD_ERR_BUFFER_TOO_SMALL;

	/* Nonce = implicit salt (4) || explicit nonce (8, == seq). */
	nonce[0] = write_iv[0];
	nonce[1] = write_iv[1];
	nonce[2] = write_iv[2];
	nonce[3] = write_iv[3];
	write_u64_be(nonce + 4, seq);

	build_aad(aad, seq, content_type, plaintext_len);

	out[0] = content_type;
	out[1] = TLS_VERSION_MAJOR;
	out[2] = TLS_VERSION_MINOR;
	write_u16_be(out + 3, (uint16_t)fragment_len);

	/* Explicit nonce carried in the record. */
	write_u64_be(out + TLS_RECORD_HEADER_LEN, seq);

	fun_crypto_aes128_gcm_encrypt(
		write_key, nonce, sizeof(nonce), aad, sizeof(aad), plaintext,
		plaintext_len, out + TLS_RECORD_HEADER_LEN + TLS_GCM_EXPLICIT_NONCE_LEN,
		out + TLS_RECORD_HEADER_LEN + TLS_GCM_EXPLICIT_NONCE_LEN +
			plaintext_len);

	*out_len = record_len;
	return TLS_RECORD_OK;
}

int fun_tls_record_decrypt(const uint8_t read_key[16], const uint8_t read_iv[4],
						   uint64_t seq, const uint8_t *record,
						   size_t record_len, uint8_t *out, size_t out_capacity,
						   uint8_t *out_content_type, size_t *out_len)
{
	uint8_t content_type;
	size_t length;
	uint8_t nonce[12];
	uint8_t aad[13];
	const uint8_t *payload;
	const uint8_t *explicit_nonce;
	const uint8_t *ciphertext;
	const uint8_t *tag;
	size_t ct_len;

	if (!read_key || !read_iv || !record || !out)
		return TLS_RECORD_ERR_MALFORMED;

	if (fun_tls_record_parse_header(record, &content_type, &length) !=
		TLS_RECORD_OK)
		return TLS_RECORD_ERR_MALFORMED;

	if (record_len < TLS_RECORD_HEADER_LEN + length)
		return TLS_RECORD_ERR_MALFORMED;
	if (length < TLS_GCM_EXPLICIT_NONCE_LEN + TLS_GCM_TAG_LEN)
		return TLS_RECORD_ERR_MALFORMED;

	payload = record + TLS_RECORD_HEADER_LEN;
	explicit_nonce = payload;
	ct_len = length - TLS_GCM_EXPLICIT_NONCE_LEN - TLS_GCM_TAG_LEN;
	ciphertext = payload + TLS_GCM_EXPLICIT_NONCE_LEN;
	tag = ciphertext + ct_len;

	if (ct_len > out_capacity)
		return TLS_RECORD_ERR_BUFFER_TOO_SMALL;

	/* Nonce = salt (4) || transmitted explicit nonce (8). */
	nonce[0] = read_iv[0];
	nonce[1] = read_iv[1];
	nonce[2] = read_iv[2];
	nonce[3] = read_iv[3];
	nonce[4] = explicit_nonce[0];
	nonce[5] = explicit_nonce[1];
	nonce[6] = explicit_nonce[2];
	nonce[7] = explicit_nonce[3];
	nonce[8] = explicit_nonce[4];
	nonce[9] = explicit_nonce[5];
	nonce[10] = explicit_nonce[6];
	nonce[11] = explicit_nonce[7];

	build_aad(aad, seq, content_type, ct_len);

	if (fun_crypto_aes128_gcm_decrypt(read_key, nonce, sizeof(nonce), aad,
									  sizeof(aad), ciphertext, ct_len, tag,
									  out) != 0)
		return TLS_RECORD_ERR_BAD_MAC;

	if (out_content_type)
		*out_content_type = content_type;
	*out_len = ct_len;
	return TLS_RECORD_OK;
}

int fun_tls_record_parse_header(const uint8_t header[TLS_RECORD_HEADER_LEN],
								uint8_t *content_type, size_t *length)
{
	uint8_t type;
	uint16_t len;

	if (!header)
		return TLS_RECORD_ERR_MALFORMED;

	type = header[0];
	if (type != TLS_CONTENT_CHANGE_CIPHER_SPEC && type != TLS_CONTENT_ALERT &&
		type != TLS_CONTENT_HANDSHAKE && type != TLS_CONTENT_APPLICATION_DATA)
		return TLS_RECORD_ERR_MALFORMED;

	if (header[1] != TLS_VERSION_MAJOR || header[2] != TLS_VERSION_MINOR)
		return TLS_RECORD_ERR_MALFORMED;

	len = read_u16_be(header + 3);
	if (len > TLS_MAX_FRAGMENT)
		return TLS_RECORD_ERR_MALFORMED;

	if (content_type)
		*content_type = type;
	if (length)
		*length = len;
	return TLS_RECORD_OK;
}