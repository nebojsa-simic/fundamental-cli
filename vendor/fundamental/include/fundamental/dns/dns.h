#ifndef LIBRARY_DNS_H
#define LIBRARY_DNS_H

#include <stddef.h>
#include <stdint.h>

#include "../network/network.h"

/*
 * DNS module — minimal A-record resolver.
 *
 * Resolves a hostname to its first IPv4 address over UDP.  Uses a public
 * recursive resolver (1.1.1.1, falling back to 8.8.8.8) with a bounded
 * timeout.
 */

#define DNS_TIMEOUT_MS 3000
#define DNS_MAX_PACKET 512

/*
 * Resolve a hostname's A (IPv4) record.  On success returns 0 and fills
 * ipv4[4] with the first resolved address; returns non-zero on failure or
 * timeout.
 */
int fun_dns_resolve_a(const char *hostname, uint8_t ipv4[4]);

/*
 * Resolve a hostname and build a NetworkAddress (IPv4 + the given port).
 * Returns ERROR_CODE_DNS_RESOLVE_FAILED on failure.
 */
NetworkAddressResult fun_dns_resolve(const char *hostname, uint16_t port);

/* Exposed for testing: build a DNS A-query; returns length or 0 on error. */
size_t fun_dns_build_query(uint8_t *buf, size_t cap, const char *hostname,
						   uint16_t id);

/* Exposed for testing: parse a DNS response; returns 0 and fills ipv4[4]. */
int fun_dns_parse_response(const uint8_t *resp, size_t len, uint16_t id,
						   uint8_t ipv4[4]);

#endif /* LIBRARY_DNS_H */