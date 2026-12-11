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
 * body into a caller-provided buffer.  DNS is out of scope: the caller passes
 * a resolved NetworkAddress and the hostname separately.
 */

#define HTTP_DEFAULT_USER_AGENT "fundamental-http/1.0"
#define HTTP_MAX_REDIRECTS 10
#define HTTP_MAX_HEADER_BYTES 8192

typedef struct {
	NetworkAddress address; /* resolved IP + port (0 => default 80/443) */
	const char *host; /* Host header value + SNI (e.g. "example.com") */
	const char *path; /* request path; NULL => "/" */
	const char *user_agent; /* NULL => HTTP_DEFAULT_USER_AGENT */
	const char *extra_headers; /* NULL, or CRLF-terminated header lines */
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
 * Use fun_async_await(&result, timeout_ms) to enforce connect/read timeouts.
 */
AsyncResult fun_http_get(const HttpGet *req, void *body, size_t body_capacity,
						 HttpResponse *out);

#endif /* LIBRARY_HTTP_H */