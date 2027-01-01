#ifndef LIBRARY_HTTP_H
#define LIBRARY_HTTP_H

#include <stddef.h>
#include <stdint.h>

#include "../async/async.h"
#include "../error/error.h"
#include "../network/network.h"

/*
 * HTTP module — HTTP/1.1 GET client.
 *
 * Performs a GET request over plain HTTP or HTTPS (TLS), writing the response
 * body into a caller-provided buffer.
 *
 * Initial request target: the caller resolves the initial target and passes a
 * NetworkAddress plus the host string; the host is copied as written and used
 * for the Host header and TLS SNI/certificate validation. The initial target
 * is validated before state allocation or any connection:
 *   - NULL req or out -> immediate ASYNC_ERROR with
 *     ERROR_CODE_NULL_POINTER.
 *   - NULL, empty, or longer-than-255-byte req->host -> immediate ASYNC_ERROR
 *     with ERROR_CODE_INVALID_ARGUMENT (never truncated).
 *   - req->path that is empty ("") or 2048 bytes or more -> immediate
 *     ASYNC_ERROR with ERROR_CODE_INVALID_ARGUMENT (never truncated).
 *   - NULL req->path defaults to "/"; a non-empty path of 1..2047 bytes is
 *     sent unmodified.
 *   - A zero req->address.port means the scheme default (80 for HTTP, 443 for
 *     HTTPS).
 *
 * Redirects: only 301, 302, 307, and 308 responses carrying a Location
 * header are followed, up to HTTP_MAX_REDIRECTS hops; a further redirect
 * response carrying Location fails with ERROR_CODE_TLS_PROTOCOL_ERROR.
 * Location parsing/validation runs only for those four statuses, and header
 * presence is tested independently of its length: a present-but-empty or
 * OWS-only Location is a malformed error, while an absent Location is not a
 * redirect. Responses with 300, 303, or 304 (even with an empty or malformed
 * Location) and redirect-status responses without Location are returned as
 * final responses at any hop, including at the redirect limit.
 *
 * Redirect targets:
 *   - "/" -relative references (including "//...", which is always a path,
 *     never a host switch) update only the path on the current host, port,
 *     and scheme.
 *   - Same-host same-scheme absolute references (host and scheme compared
 *     case-insensitively, e.g. "http://..." while already on plain HTTP, or
 *     "https://SAME.example/..." while on HTTPS) also update only the path;
 *     an explicit port is syntax-validated but ignored, and no DNS lookup is
 *     performed.
 *   - Absolute https:// targets that are cross-host or upgrade HTTP to HTTPS
 *     (same or different host) copy the Location host as written, resolve it
 *     with fun_dns_resolve() on the effective port (explicit port, else 443),
 *     and use that host for TLS SNI/certificate validation and the Host
 *     header. Build scripts linking src/http/http.c must also link
 *     src/dns/dns.c (and src/network/network.c); DNS failure propagates as
 *     ERROR_CODE_DNS_RESOLVE_FAILED.
 *   - https:// to http:// downgrades and cross-host http:// redirects while
 *     the current scheme is plain HTTP are rejected with
 *     ERROR_CODE_TLS_PROTOCOL_ERROR before any DNS lookup or connection.
 *
 * Location validation and limits (all rejections fail with
 * ERROR_CODE_TLS_PROTOCOL_ERROR before DNS or a new connection):
 *   - Any '#' anywhere is rejected (fragments unsupported).
 *   - Scheme matching is case-insensitive ("HTTPS://", "HTTP://" accepted);
 *     any form that is neither '/'-relative nor http(s):// is malformed.
 *   - Host is 1..255 bytes of [A-Za-z0-9.-]; empty hosts, '@' userinfo, and
 *     '['/']' bracketed IPv6 literals are rejected in the authority. '@',
 *     '[', and ']' are allowed in the path and query.
 *   - Optional port is ':' followed by 1..5 decimal digits forming 1..65535.
 *   - Path/query bytes must be visible ASCII 0x21..0x7E on both absolute and
 *     '/'-relative values (space, control bytes, DEL, and non-ASCII bytes are
 *     rejected); an empty path after the authority becomes "/", a leading '?'
 *     after the authority becomes "/?...", query strings are preserved, and
 *     the path fits in 2048 bytes including the terminating NUL (at most
 *     2047 bytes).
 *   - A response header block exceeding HTTP_MAX_HEADER_BYTES still fails in
 *     header parsing with ERROR_CODE_BUFFER_TOO_SMALL, before Location
 *     validation.
 *
 * The Host header includes ":port" only when the effective port differs from
 * the scheme default (443 for HTTPS, 80 for HTTP). Caller extra_headers are
 * sent only while the request target stays on the original host (compared
 * case-insensitively) and scheme; the first redirect that changes host or
 * scheme clears them permanently, so they are omitted from that request and
 * from all later hops.
 */

#define HTTP_DEFAULT_USER_AGENT "fundamental-http/1.0"
#define HTTP_MAX_REDIRECTS 10
#define HTTP_MAX_HEADER_BYTES 8192

typedef struct {
	NetworkAddress address; /* caller-resolved initial IP + port (0 => 80/443) */
	const char *host; /* initial Host header + SNI (e.g. "example.com") */
	const char *path; /* initial request path; NULL => "/" */
	const char *user_agent; /* NULL => HTTP_DEFAULT_USER_AGENT */
	const char *extra_headers; /* NULL, or CRLF-terminated header lines; omitted
								* after a redirect changes host or scheme */
	int use_tls; /* nonzero => HTTPS */
} HttpGet;

typedef struct {
	int status_code;
	size_t body_length; /* bytes written into the caller buffer */
	size_t total_body_length; /* full body size when known */
	int truncated; /* 1 if the body exceeded the caller buffer */
	int redirects_followed;
} HttpResponse;

/*
 * Begin an async HTTP GET.  On ASYNC_COMPLETED, *out is populated.  The body
 * buffer must remain valid until the result reaches a terminal state.
 * Redirect targets may be re-resolved through DNS and relocated to HTTPS with
 * new-host TLS SNI/certificate validation and Host header as documented
 * above; see the module comment for the full redirect contract, limits, and
 * error codes.  Use fun_async_await(&result, timeout_ms) to enforce
 * connect/read timeouts.
 */
AsyncResult fun_http_get(const HttpGet *req, void *body, size_t body_capacity,
						 HttpResponse *out);

#endif /* LIBRARY_HTTP_H */
