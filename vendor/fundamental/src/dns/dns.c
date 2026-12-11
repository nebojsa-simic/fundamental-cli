/*
 * DNS module — A-record resolver.
 *
 * Builds a DNS query, sends it over UDP to a recursive resolver, and parses
 * the response.  Platform UDP I/O is delegated to the network arch layer.
 */
#include <stddef.h>
#include <stdint.h>

#include "fundamental/dns/dns.h"
#include "fundamental/network/network.h"

/* Provided by arch/network/<platform>/network.c. */
extern int fun_network_arch_udp_send_recv(NetworkAddress addr, const void *data,
										  size_t len, void *resp,
										  size_t resp_cap, size_t *resp_len,
										  int timeout_ms);

static uint16_t g_dns_id = 1;

size_t fun_dns_build_query(uint8_t *buf, size_t cap, const char *hostname,
						   uint16_t id)
{
	size_t pos = 0;
	const char *p;

	if (cap < 12 + 4)
		return 0;

	/* Header */
	buf[pos++] = (uint8_t)(id >> 8);
	buf[pos++] = (uint8_t)(id & 0xFF);
	buf[pos++] = 0x01; /* RD=1 */
	buf[pos++] = 0x00;
	buf[pos++] = 0x00;
	buf[pos++] = 0x01; /* QDCOUNT = 1 */
	buf[pos++] = 0x00;
	buf[pos++] = 0x00; /* ANCOUNT = 0 */
	buf[pos++] = 0x00;
	buf[pos++] = 0x00; /* NSCOUNT = 0 */
	buf[pos++] = 0x00;
	buf[pos++] = 0x00; /* ARCOUNT = 0 */

	/* QNAME: length-prefixed labels */
	p = hostname;
	while (*p) {
		const char *dot = p;
		size_t len;
		while (*dot && *dot != '.')
			dot++;
		len = (size_t)(dot - p);
		if (len == 0 || len > 63 || pos + 1 + len > cap)
			return 0;
		buf[pos++] = (uint8_t)len;
		while (p < dot)
			buf[pos++] = (uint8_t)*p++;
		if (*p == '.')
			p++;
	}
	if (pos + 1 > cap)
		return 0;
	buf[pos++] = 0x00; /* root label */

	/* QTYPE = A (1), QCLASS = IN (1) */
	buf[pos++] = 0x00;
	buf[pos++] = 0x01;
	buf[pos++] = 0x00;
	buf[pos++] = 0x01;

	return pos;
}

/* Skip a (possibly compressed) domain name; returns new offset or 0. */
static size_t skip_name(const uint8_t *resp, size_t len, size_t pos)
{
	while (pos < len) {
		uint8_t b = resp[pos];
		if (b == 0)
			return pos + 1;
		if ((b & 0xC0) == 0xC0)
			return pos + 2; /* compression pointer */
		if (b > 63)
			return 0; /* invalid label length */
		pos += 1 + (size_t)b;
		if (pos > len)
			return 0;
	}
	return 0;
}

int fun_dns_parse_response(const uint8_t *resp, size_t len, uint16_t id,
						   uint8_t ipv4[4])
{
	uint16_t rid, flags, qdcount, ancount;
	size_t pos;
	int i;

	if (len < 12)
		return -1;
	rid = (uint16_t)((resp[0] << 8) | resp[1]);
	if (rid != id)
		return -1;
	flags = (uint16_t)((resp[2] << 8) | resp[3]);
	if ((flags & 0x8000) == 0)
		return -1; /* not a response */
	if ((flags & 0x000F) != 0)
		return -1; /* non-zero RCODE */
	qdcount = (uint16_t)((resp[4] << 8) | resp[5]);
	ancount = (uint16_t)((resp[6] << 8) | resp[7]);

	pos = 12;
	for (i = 0; i < qdcount; i++) {
		pos = skip_name(resp, len, pos);
		if (pos == 0 || pos + 4 > len)
			return -1;
		pos += 4; /* QTYPE + QCLASS */
	}

	for (i = 0; i < ancount; i++) {
		uint16_t type, rdlength;
		pos = skip_name(resp, len, pos);
		if (pos == 0 || pos + 10 > len)
			return -1;
		type = (uint16_t)((resp[pos] << 8) | resp[pos + 1]);
		rdlength = (uint16_t)((resp[pos + 8] << 8) | resp[pos + 9]);
		pos += 10;
		if (pos + rdlength > len)
			return -1;
		if (type == 1 && rdlength == 4) { /* A record */
			ipv4[0] = resp[pos];
			ipv4[1] = resp[pos + 1];
			ipv4[2] = resp[pos + 2];
			ipv4[3] = resp[pos + 3];
			return 0;
		}
		pos += rdlength;
	}

	return -1; /* no A record found */
}

static int resolve_via(uint8_t server_a, uint8_t server_b, uint8_t server_c,
					   uint8_t server_d, const uint8_t *query, size_t qlen,
					   uint16_t id, uint8_t ipv4[4])
{
	uint8_t resp[DNS_MAX_PACKET];
	size_t rlen;
	NetworkAddress server;
	int rc;

	server.family = NETWORK_ADDRESS_IPV4;
	server.bytes[0] = server_a;
	server.bytes[1] = server_b;
	server.bytes[2] = server_c;
	server.bytes[3] = server_d;
	server.port = 53;

	rc = fun_network_arch_udp_send_recv(server, query, qlen, resp, sizeof(resp),
										&rlen, DNS_TIMEOUT_MS);
	if (rc != 0)
		return -1;
	return fun_dns_parse_response(resp, rlen, id, ipv4);
}

int fun_dns_resolve_a(const char *hostname, uint8_t ipv4[4])
{
	uint8_t query[DNS_MAX_PACKET];
	size_t qlen;
	uint16_t id;

	if (!hostname || !ipv4 || hostname[0] == '\0')
		return -1;

	id = g_dns_id++;
	qlen = fun_dns_build_query(query, sizeof(query), hostname, id);
	if (qlen == 0)
		return -1;

	/* Try Cloudflare first, then Google public DNS as a fallback. */
	if (resolve_via(1, 1, 1, 1, query, qlen, id, ipv4) == 0)
		return 0;
	if (resolve_via(8, 8, 8, 8, query, qlen, id, ipv4) == 0)
		return 0;
	return -1;
}

NetworkAddressResult fun_dns_resolve(const char *hostname, uint16_t port)
{
	NetworkAddressResult result;
	uint8_t ipv4[4];

	result.error = ERROR_RESULT_NO_ERROR;
	if (fun_dns_resolve_a(hostname, ipv4) != 0) {
		result.error = ERROR_RESULT_DNS_RESOLVE_FAILED;
		return result;
	}

	result.value.family = NETWORK_ADDRESS_IPV4;
	for (size_t i = 0; i < NETWORK_ADDRESS_MAX_BYTES; i++)
		result.value.bytes[i] = 0;
	result.value.bytes[0] = ipv4[0];
	result.value.bytes[1] = ipv4[1];
	result.value.bytes[2] = ipv4[2];
	result.value.bytes[3] = ipv4[3];
	result.value.port = port;
	return result;
}