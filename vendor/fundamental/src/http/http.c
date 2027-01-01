/*
 * HTTP/1.1 GET client.
 *
 * Resumable async state machine over the network module's TCP/TLS transport.
 * Freestanding: no C standard library functions.
 */
#include <stdint.h>
#include <stddef.h>

#include "fundamental/http/http.h"
#include "fundamental/dns/dns.h"
#include "fundamental/network/network.h"
#include "fundamental/memory/memory.h"

#define HTTP_PH_CONNECT 0
#define HTTP_PH_SEND 1
#define HTTP_PH_STATUS 2
#define HTTP_PH_HEADERS 3
#define HTTP_PH_BODY 4

#define HTTP_BODY_LENGTH 1
#define HTTP_BODY_CHUNKED 2
#define HTTP_BODY_CLOSE 3

#define HTTP_CHUNK_SIZE 0
#define HTTP_CHUNK_DATA 1
#define HTTP_CHUNK_CRLF 2

typedef struct {
	const HttpGet *req;
	void *body;
	size_t body_capacity;
	size_t body_written;
	int truncated;
	HttpResponse *out;

	char host[256];
	NetworkAddress address;
	uint16_t port;
	int use_tls;
	char path[2048];
	TcpNetworkConnection conn;
	int conn_open;

	int phase;
	int sub_started;
	AsyncResult sub;
	NetworkBuffer nb;
	uint8_t b1[1];

	uint8_t reqbuf[4096];
	size_t reqlen;

	uint8_t hdrbuf[HTTP_MAX_HEADER_BYTES];
	size_t hdrlen;
	int status_code;

	int body_mode;
	size_t body_remaining;
	size_t content_length;

	int chunk_state;
	size_t chunk_size;
	size_t chunk_done;
	int chunk_crlf;
	uint8_t chunk_line[64];
	size_t chunk_line_len;

	int redirects;
	int extra_headers_allowed;
} HttpState;

static size_t hs_len(const char *s)
{
	size_t n = 0;
	if (!s)
		return 0;
	while (s[n] != '\0')
		n++;
	return n;
}

static void buf_append(uint8_t *dst, size_t *pos, const char *s, size_t len)
{
	for (size_t i = 0; i < len; i++)
		dst[(*pos)++] = (uint8_t)s[i];
}

static int eq_ci(const uint8_t *a, size_t alen, const char *b, size_t blen)
{
	size_t i;
	if (alen != blen)
		return 0;
	for (i = 0; i < alen; i++) {
		uint8_t ca = a[i];
		uint8_t cb = (uint8_t)b[i];
		if (ca >= 'A' && ca <= 'Z')
			ca = (uint8_t)(ca - 'A' + 'a');
		if (cb >= 'A' && cb <= 'Z')
			cb = (uint8_t)(cb - 'A' + 'a');
		if (ca != cb)
			return 0;
	}
	return 1;
}

static int parse_decimal(const uint8_t *s, size_t len, size_t *out)
{
	size_t v = 0;
	if (len == 0)
		return -1;
	for (size_t i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9')
			return -1;
		v = v * 10 + (size_t)(s[i] - '0');
	}
	*out = v;
	return 0;
}

static int parse_hex(const uint8_t *s, size_t len, size_t *out)
{
	size_t v = 0;
	if (len == 0)
		return -1;
	for (size_t i = 0; i < len; i++) {
		uint8_t c = s[i];
		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= (size_t)(c - '0');
		else if (c >= 'a' && c <= 'f')
			v |= (size_t)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			v |= (size_t)(c - 'A' + 10);
		else
			return -1;
	}
	*out = v;
	return 0;
}

static int parse_status_line(const uint8_t *line, size_t len)
{
	size_t sp = 0;
	size_t code;
	while (sp < len && line[sp] != ' ')
		sp++;
	sp++;
	if (sp + 3 > len)
		return -1;
	if (parse_decimal(line + sp, 3, &code) != 0)
		return -1;
	return (int)code;
}

static int find_colon(const uint8_t *line, size_t len)
{
	for (size_t i = 0; i < len; i++)
		if (line[i] == ':')
			return (int)i;
	return -1;
}

static size_t skip_spaces(const uint8_t *s, size_t len)
{
	size_t i = 0;
	while (i < len && (s[i] == ' ' || s[i] == '\t'))
		i++;
	return i;
}

static AsyncStatus run_sub(AsyncResult *sub)
{
	if (sub->status == ASYNC_PENDING)
		sub->poll(sub);
	return sub->status;
}

static void close_conn(HttpState *st)
{
	if (st->conn_open) {
		voidResult cr = fun_network_tcp_close(st->conn);
		(void)cr;
		st->conn_open = 0;
	}
}

static void free_state(AsyncResult *result, HttpState *st)
{
	Memory m = (Memory)st;
	fun_memory_free(&m);
	result->state = (void *)0;
}

static void http_fail(AsyncResult *result, HttpState *st, ErrorResult err)
{
	close_conn(st);
	free_state(result, st);
	result->status = ASYNC_ERROR;
	result->error = err;
}

static void http_finish(AsyncResult *result, HttpState *st)
{
	close_conn(st);
	st->out->status_code = st->status_code;
	st->out->body_length = st->body_written;
	st->out->total_body_length = (st->body_mode == HTTP_BODY_LENGTH) ?
									 st->content_length :
									 st->body_written;
	st->out->truncated = st->truncated;
	st->out->redirects_followed = st->redirects;
	free_state(result, st);
	result->status = ASYNC_COMPLETED;
	result->error = ERROR_RESULT_NO_ERROR;
}

static void body_byte(HttpState *st, uint8_t b)
{
	if (st->body_written < st->body_capacity) {
		((uint8_t *)st->body)[st->body_written] = b;
		st->body_written++;
	} else {
		st->truncated = 1;
	}
}

static int build_request(HttpState *st)
{
	const HttpGet *r = st->req;
	const char *ua = r->user_agent ? r->user_agent : HTTP_DEFAULT_USER_AGENT;
	size_t pos = 0;
	uint16_t port = st->port;
	int has_port =
		!((st->use_tls && port == 443) || (!st->use_tls && port == 80));

	buf_append(st->reqbuf, &pos, "GET ", 4);
	buf_append(st->reqbuf, &pos, st->path, hs_len(st->path));
	buf_append(st->reqbuf, &pos, " HTTP/1.1\r\n", 11);

	buf_append(st->reqbuf, &pos, "Host: ", 6);
	buf_append(st->reqbuf, &pos, st->host, hs_len(st->host));
	if (has_port) {
		char tmp[8];
		size_t t = 0;
		uint16_t p = port;
		char rev[8];
		size_t rn = 0;
		st->reqbuf[pos++] = ':';
		if (p == 0)
			tmp[t++] = '0';
		else {
			while (p > 0) {
				rev[rn++] = (char)('0' + (p % 10));
				p /= 10;
			}
			while (rn > 0)
				tmp[t++] = rev[--rn];
		}
		buf_append(st->reqbuf, &pos, tmp, t);
	}
	buf_append(st->reqbuf, &pos, "\r\n", 2);

	buf_append(st->reqbuf, &pos, "User-Agent: ", 12);
	buf_append(st->reqbuf, &pos, ua, hs_len(ua));
	buf_append(st->reqbuf, &pos, "\r\n", 2);
	buf_append(st->reqbuf, &pos, "Accept: */*\r\n", 13);
	buf_append(st->reqbuf, &pos, "Connection: close\r\n", 19);

	if (st->extra_headers_allowed && r->extra_headers) {
		size_t elen = hs_len(r->extra_headers);
		if (pos + elen + 2 <= sizeof(st->reqbuf)) {
			buf_append(st->reqbuf, &pos, r->extra_headers, elen);
			if (pos < 2 || st->reqbuf[pos - 2] != '\r' ||
				st->reqbuf[pos - 1] != '\n')
				buf_append(st->reqbuf, &pos, "\r\n", 2);
		}
	}
	buf_append(st->reqbuf, &pos, "\r\n", 2);
	st->reqlen = pos;
	return 0;
}

static int parse_headers(HttpState *st, const char **location, size_t *loclen)
{
	size_t pos = 0;
	const uint8_t *h = st->hdrbuf;
	size_t len = st->hdrlen;

	st->body_mode = HTTP_BODY_CLOSE;
	st->body_remaining = 0;
	st->content_length = 0;
	*location = (const char *)0;
	*loclen = 0;

	while (pos < len) {
		size_t eol = pos;
		size_t vstart, vend;
		int colon;
		while (eol < len && h[eol] != '\r')
			eol++;
		if (eol + 1 >= len || h[eol + 1] != '\n')
			return -1;
		if (eol == pos)
			break;

		colon = find_colon(h + pos, eol - pos);
		if (colon > 0) {
			vstart = pos + (size_t)colon + 1;
			vstart += skip_spaces(h + vstart, eol - vstart);
			vend = eol;
			while (vend > vstart && (h[vend - 1] == ' ' || h[vend - 1] == '\t'))
				vend--;

			if (eq_ci(h + pos, (size_t)colon, "content-length", 14)) {
				if (parse_decimal(h + vstart, vend - vstart,
								  &st->body_remaining) == 0) {
					st->body_mode = HTTP_BODY_LENGTH;
					st->content_length = st->body_remaining;
				}
			} else if (eq_ci(h + pos, (size_t)colon, "transfer-encoding", 17)) {
				if (eq_ci(h + vstart, vend - vstart, "chunked", 7))
					st->body_mode = HTTP_BODY_CHUNKED;
			} else if (eq_ci(h + pos, (size_t)colon, "location", 8)) {
				*location = (const char *)(h + vstart);
				*loclen = vend - vstart;
			}
		}
		pos = eol + 2;
	}
	return 0;
}

static int valid_visible_ascii(const char *s, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		uint8_t c = (uint8_t)s[i];
		if (c < 0x21 || c > 0x7E)
			return 0;
	}
	return 1;
}

static int valid_host_char(uint8_t c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		   (c >= '0' && c <= '9') || c == '.' || c == '-';
}

static void copy_cstr(char *dst, const char *src, size_t len)
{
	for (size_t i = 0; i < len; i++)
		dst[i] = src[i];
	dst[len] = '\0';
}

/*
 * Validate and apply a Location value. Returns ERROR_RESULT_NO_ERROR or the
 * error that fails the operation (malformed/rejected target or DNS error).
 * All validation completes before any mutation that leads to DNS/connect.
 */
static ErrorResult apply_redirect(HttpState *st, const char *loc, size_t loclen)
{
	char new_host[256];
	char new_path[2048];
	size_t new_path_len = 0;
	size_t new_host_len = 0;
	int target_https = 0;
	int has_port = 0;
	size_t parsed_port = 0;
	int same_host;

	if (loclen == 0)
		return ERROR_RESULT_TLS_PROTOCOL_ERROR;
	for (size_t i = 0; i < loclen; i++) {
		if (loc[i] == '#')
			return ERROR_RESULT_TLS_PROTOCOL_ERROR;
	}

	if (loc[0] == '/') {
		if (loclen >= sizeof(new_path))
			return ERROR_RESULT_TLS_PROTOCOL_ERROR;
		if (!valid_visible_ascii(loc, loclen))
			return ERROR_RESULT_TLS_PROTOCOL_ERROR;
		copy_cstr(st->path, loc, loclen);
		return ERROR_RESULT_NO_ERROR;
	}

	if (loclen >= 8 && eq_ci((const uint8_t *)loc, 8, "https://", 8)) {
		target_https = 1;
	} else if (loclen >= 7 && eq_ci((const uint8_t *)loc, 7, "http://", 7)) {
		target_https = 0;
	} else {
		return ERROR_RESULT_TLS_PROTOCOL_ERROR;
	}

	{
		size_t host_start = target_https ? 8 : 7;
		size_t host_end = host_start;
		size_t colon;
		size_t host_len;

		while (host_end < loclen && loc[host_end] != '/' &&
			   loc[host_end] != '?')
			host_end++;
		if (host_end == host_start)
			return ERROR_RESULT_TLS_PROTOCOL_ERROR;

		colon = host_end;
		for (size_t i = host_start; i < host_end; i++) {
			char c = loc[i];
			if (c == '@' || c == '[' || c == ']')
				return ERROR_RESULT_TLS_PROTOCOL_ERROR;
			if (c == ':' && colon == host_end)
				colon = i;
		}
		host_len = colon - host_start;
		if (host_len < 1 || host_len > 255)
			return ERROR_RESULT_TLS_PROTOCOL_ERROR;
		for (size_t i = host_start; i < colon; i++) {
			if (!valid_host_char((uint8_t)loc[i]))
				return ERROR_RESULT_TLS_PROTOCOL_ERROR;
		}
		if (colon < host_end) {
			size_t pstart = colon + 1;
			size_t plen = host_end - pstart;
			if (plen < 1 || plen > 5)
				return ERROR_RESULT_TLS_PROTOCOL_ERROR;
			for (size_t i = pstart; i < host_end; i++) {
				uint8_t c = (uint8_t)loc[i];
				if (c < '0' || c > '9')
					return ERROR_RESULT_TLS_PROTOCOL_ERROR;
				parsed_port = parsed_port * 10 + (size_t)(c - '0');
			}
			if (parsed_port < 1 || parsed_port > 65535)
				return ERROR_RESULT_TLS_PROTOCOL_ERROR;
			has_port = 1;
		}
		copy_cstr(new_host, loc + host_start, host_len);
		new_host_len = host_len;

		if (host_end == loclen) {
			new_path[0] = '/';
			new_path[1] = '\0';
			new_path_len = 1;
		} else if (loc[host_end] == '?') {
			size_t rest = loclen - host_end;
			if (1 + rest >= sizeof(new_path))
				return ERROR_RESULT_TLS_PROTOCOL_ERROR;
			if (!valid_visible_ascii(loc + host_end, rest))
				return ERROR_RESULT_TLS_PROTOCOL_ERROR;
			new_path[0] = '/';
			copy_cstr(new_path + 1, loc + host_end, rest);
			new_path_len = 1 + rest;
		} else {
			size_t rest = loclen - host_end;
			if (rest == 0 || rest >= sizeof(new_path))
				return ERROR_RESULT_TLS_PROTOCOL_ERROR;
			if (!valid_visible_ascii(loc + host_end, rest))
				return ERROR_RESULT_TLS_PROTOCOL_ERROR;
			copy_cstr(new_path, loc + host_end, rest);
			new_path_len = rest;
		}
	}

	same_host = eq_ci((const uint8_t *)new_host, new_host_len, st->host,
					  hs_len(st->host));

	if (target_https) {
		if (!st->use_tls || !same_host) {
			uint16_t port = has_port ? (uint16_t)parsed_port : 443;
			NetworkAddressResult na;

			copy_cstr(st->host, new_host, new_host_len);
			copy_cstr(st->path, new_path, new_path_len);
			st->use_tls = 1;
			st->port = port;
			st->extra_headers_allowed = 0;
			na = fun_dns_resolve(st->host, port);
			if (fun_error_is_error(na.error))
				return na.error;
			st->address = na.value;
			return ERROR_RESULT_NO_ERROR;
		}
		copy_cstr(st->path, new_path, new_path_len);
		return ERROR_RESULT_NO_ERROR;
	}

	/* http:// target */
	if (st->use_tls)
		return ERROR_RESULT_TLS_PROTOCOL_ERROR; /* downgrade */
	if (!same_host)
		return ERROR_RESULT_TLS_PROTOCOL_ERROR; /* cross-host plain HTTP */
	copy_cstr(st->path, new_path, new_path_len);
	return ERROR_RESULT_NO_ERROR;
}

static AsyncStatus read_byte(HttpState *st, uint8_t *out, int *got)
{
	if (!st->sub_started) {
		st->nb.data = st->b1;
		st->nb.length = 0;
		st->sub = fun_network_tcp_receive_exact(st->conn, &st->nb, 1);
		st->sub_started = 1;
	}
	{
		AsyncStatus s = run_sub(&st->sub);
		if (s == ASYNC_PENDING)
			return ASYNC_PENDING;
		if (s == ASYNC_ERROR)
			return ASYNC_ERROR;
	}
	*out = st->b1[0];
	*got = 1;
	st->sub_started = 0;
	return ASYNC_COMPLETED;
}

static AsyncStatus http_poll(AsyncResult *result)
{
	HttpState *st = (HttpState *)result->state;

	if (!st) {
		result->status = ASYNC_ERROR;
		result->error = ERROR_RESULT_NETWORK_INVALID_STATE;
		return ASYNC_ERROR;
	}
	if (result->error.code == ERROR_CODE_ASYNC_TIMEOUT) {
		/* Cancellation: forward the marker to a pending sub-op (during
		 * connect the sub-op owns the connection slot), then release
		 * what this state owns. */
		if (st->sub_started && st->sub.status == ASYNC_PENDING) {
			st->sub.error = ERROR_RESULT_ASYNC_TIMEOUT;
			st->sub.poll(&st->sub);
		}
		close_conn(st);
		free_state(result, st);
		result->status = ASYNC_ERROR;
		result->error = ERROR_RESULT_ASYNC_TIMEOUT;
		return ASYNC_ERROR;
	}

	for (;;) {
		switch (st->phase) {
		case HTTP_PH_CONNECT: {
			if (!st->sub_started) {
				if (st->use_tls)
					st->sub = fun_network_tls_connect(st->address, st->host,
													  &st->conn);
				else
					st->sub = fun_network_tcp_connect(st->address, &st->conn);
				st->sub_started = 1;
			}
			{
				AsyncStatus s = run_sub(&st->sub);
				if (s == ASYNC_PENDING)
					return ASYNC_PENDING;
				if (s == ASYNC_ERROR) {
					ErrorResult e = st->sub.error;
					free_state(result, st);
					result->status = ASYNC_ERROR;
					result->error = e;
					return ASYNC_ERROR;
				}
			}
			st->conn_open = 1;
			st->phase = HTTP_PH_SEND;
			st->sub_started = 0;
			break;
		}
		case HTTP_PH_SEND: {
			if (!st->sub_started) {
				build_request(st);
				st->sub =
					fun_network_tcp_send(st->conn, st->reqbuf, st->reqlen);
				st->sub_started = 1;
			}
			{
				AsyncStatus s = run_sub(&st->sub);
				if (s == ASYNC_PENDING)
					return ASYNC_PENDING;
				if (s == ASYNC_ERROR) {
					http_fail(result, st, st->sub.error);
					return ASYNC_ERROR;
				}
			}
			st->hdrlen = 0;
			st->phase = HTTP_PH_STATUS;
			st->sub_started = 0;
			break;
		}
		case HTTP_PH_STATUS: {
			uint8_t b;
			int got = 0;
			AsyncStatus s = read_byte(st, &b, &got);
			if (s == ASYNC_PENDING)
				return ASYNC_PENDING;
			if (s == ASYNC_ERROR) {
				http_fail(result, st, st->sub.error);
				return ASYNC_ERROR;
			}
			if (st->hdrlen < HTTP_MAX_HEADER_BYTES)
				st->hdrbuf[st->hdrlen++] = b;
			if (b == '\n') {
				st->status_code = parse_status_line(st->hdrbuf, st->hdrlen);
				if (st->status_code < 100) {
					http_fail(result, st, ERROR_RESULT_TLS_PROTOCOL_ERROR);
					return ASYNC_ERROR;
				}
				st->hdrlen = 0;
				st->phase = HTTP_PH_HEADERS;
			}
			break;
		}
		case HTTP_PH_HEADERS: {
			uint8_t b;
			int got = 0;
			AsyncStatus s = read_byte(st, &b, &got);
			if (s == ASYNC_PENDING)
				return ASYNC_PENDING;
			if (s == ASYNC_ERROR) {
				http_fail(result, st, st->sub.error);
				return ASYNC_ERROR;
			}
			if (st->hdrlen < HTTP_MAX_HEADER_BYTES)
				st->hdrbuf[st->hdrlen++] = b;
			else {
				http_fail(result, st, ERROR_RESULT_BUFFER_TOO_SMALL);
				return ASYNC_ERROR;
			}
			if ((st->hdrlen >= 4 && st->hdrbuf[st->hdrlen - 4] == '\r' &&
				 st->hdrbuf[st->hdrlen - 3] == '\n' &&
				 st->hdrbuf[st->hdrlen - 2] == '\r' &&
				 st->hdrbuf[st->hdrlen - 1] == '\n') ||
				/* The status line's CRLF was already consumed by the
				 * status phase, so a leading blank line (just CRLF)
				 * means the response head ends with zero headers. */
				(st->hdrlen == 2 && st->hdrbuf[0] == '\r' &&
				 st->hdrbuf[1] == '\n')) {
				const char *loc = (const char *)0;
				size_t loclen = 0;
				if (parse_headers(st, &loc, &loclen) != 0) {
					http_fail(result, st, ERROR_RESULT_TLS_PROTOCOL_ERROR);
					return ASYNC_ERROR;
				}
				if ((st->status_code == 301 || st->status_code == 302 ||
					 st->status_code == 307 || st->status_code == 308) &&
					loc != NULL) {
					ErrorResult re;
					if (st->redirects >= HTTP_MAX_REDIRECTS) {
						http_fail(result, st, ERROR_RESULT_TLS_PROTOCOL_ERROR);
						return ASYNC_ERROR;
					}
					re = apply_redirect(st, loc, loclen);
					if (fun_error_is_error(re)) {
						http_fail(result, st, re);
						return ASYNC_ERROR;
					}
					close_conn(st);
					st->redirects++;
					st->hdrlen = 0;
					st->sub_started = 0;
					st->sub.poll = (AsyncPollFn)0;
					st->sub.state = (void *)0;
					st->sub.status = ASYNC_PENDING;
					st->sub.error = ERROR_RESULT_NO_ERROR;
					st->body_mode = 0;
					st->body_remaining = 0;
					st->content_length = 0;
					st->chunk_state = HTTP_CHUNK_SIZE;
					st->chunk_size = 0;
					st->chunk_done = 0;
					st->chunk_crlf = 0;
					st->chunk_line_len = 0;
					st->phase = HTTP_PH_CONNECT;
					break;
				}
				st->chunk_state = HTTP_CHUNK_SIZE;
				st->chunk_line_len = 0;
				st->phase = HTTP_PH_BODY;
			}
			break;
		}
		case HTTP_PH_BODY: {
			uint8_t b;
			int got = 0;
			AsyncStatus s;
			/* Decide how to read next byte. */
			if (st->body_mode == HTTP_BODY_LENGTH) {
				if (st->body_remaining == 0) {
					http_finish(result, st);
					return ASYNC_COMPLETED;
				}
				s = read_byte(st, &b, &got);
				if (s == ASYNC_PENDING)
					return ASYNC_PENDING;
				if (s == ASYNC_ERROR) {
					http_fail(result, st, st->sub.error);
					return ASYNC_ERROR;
				}
				body_byte(st, b);
				st->body_remaining--;
				break;
			}
			if (st->body_mode == HTTP_BODY_CHUNKED) {
				if (st->chunk_state == HTTP_CHUNK_SIZE) {
					s = read_byte(st, &b, &got);
					if (s == ASYNC_PENDING)
						return ASYNC_PENDING;
					if (s == ASYNC_ERROR) {
						http_fail(result, st, st->sub.error);
						return ASYNC_ERROR;
					}
					if (st->chunk_line_len + 1 >= sizeof(st->chunk_line)) {
						http_fail(result, st, ERROR_RESULT_TLS_PROTOCOL_ERROR);
						return ASYNC_ERROR;
					}
					st->chunk_line[st->chunk_line_len++] = b;
					if (b == '\n') {
						size_t clen = st->chunk_line_len;
						size_t csize = 0;
						if (clen >= 2 && st->chunk_line[clen - 2] == '\r')
							clen -= 2;
						if (parse_hex(st->chunk_line, clen, &csize) != 0) {
							http_fail(result, st,
									  ERROR_RESULT_TLS_PROTOCOL_ERROR);
							return ASYNC_ERROR;
						}
						if (csize == 0) {
							http_finish(result, st);
							return ASYNC_COMPLETED;
						}
						st->chunk_size = csize;
						st->chunk_done = 0;
						st->chunk_state = HTTP_CHUNK_DATA;
					}
					break;
				}
				if (st->chunk_state == HTTP_CHUNK_DATA) {
					s = read_byte(st, &b, &got);
					if (s == ASYNC_PENDING)
						return ASYNC_PENDING;
					if (s == ASYNC_ERROR) {
						http_fail(result, st, st->sub.error);
						return ASYNC_ERROR;
					}
					body_byte(st, b);
					st->chunk_done++;
					if (st->chunk_done >= st->chunk_size) {
						st->chunk_state = HTTP_CHUNK_CRLF;
						st->chunk_crlf = 0;
					}
					break;
				}
				/* HTTP_CHUNK_CRLF: consume trailing CRLF */
				s = read_byte(st, &b, &got);
				if (s == ASYNC_PENDING)
					return ASYNC_PENDING;
				if (s == ASYNC_ERROR) {
					http_fail(result, st, st->sub.error);
					return ASYNC_ERROR;
				}
				st->chunk_crlf++;
				if (st->chunk_crlf >= 2) {
					st->chunk_state = HTTP_CHUNK_SIZE;
					st->chunk_line_len = 0;
				}
				break;
			}
			/* HTTP_BODY_CLOSE / unknown: read until the peer closes. */
			s = read_byte(st, &b, &got);
			if (s == ASYNC_PENDING)
				return ASYNC_PENDING;
			if (s == ASYNC_ERROR) {
				if (st->sub.error.code == ERROR_CODE_NETWORK_CLOSED) {
					/* Closed by peer: normal end of a close-delimited
					 * body. A TLS alert is treated the same way. */
					http_finish(result, st);
					return ASYNC_COMPLETED;
				}
				http_fail(result, st, st->sub.error);
				return ASYNC_ERROR;
			}
			body_byte(st, b);
			break;
		}
		}
	}
}

AsyncResult fun_http_get(const HttpGet *req, void *body, size_t body_capacity,
						 HttpResponse *out)
{
	AsyncResult result;
	MemoryResult mr;
	HttpState *st;
	uint8_t *p;
	const char *path;
	size_t host_len;
	size_t path_len;

	result.poll = http_poll;
	result.state = (void *)0;
	result.error = ERROR_RESULT_NO_ERROR;

	if (!req || !out) {
		result.status = ASYNC_ERROR;
		result.error = ERROR_RESULT_NULL_POINTER;
		return result;
	}
	if (!req->host) {
		result.status = ASYNC_ERROR;
		result.error = ERROR_RESULT_INVALID_ARGUMENT;
		return result;
	}
	host_len = hs_len(req->host);
	if (host_len == 0 || host_len > 255) {
		result.status = ASYNC_ERROR;
		result.error = ERROR_RESULT_INVALID_ARGUMENT;
		return result;
	}
	if (!req->path) {
		path = "/";
		path_len = 1;
	} else {
		path = req->path;
		path_len = hs_len(path);
		if (path_len == 0 || path_len >= sizeof(((HttpState *)0)->path)) {
			result.status = ASYNC_ERROR;
			result.error = ERROR_RESULT_INVALID_ARGUMENT;
			return result;
		}
	}

	mr = fun_memory_allocate(sizeof(HttpState));
	if (fun_error_is_error(mr.error)) {
		result.status = ASYNC_ERROR;
		result.error = ERROR_RESULT_NETWORK_CONNECT_FAILED;
		return result;
	}
	st = (HttpState *)mr.value;
	p = (uint8_t *)st;
	for (size_t i = 0; i < sizeof(HttpState); i++)
		p[i] = 0;

	st->req = req;
	st->body = body;
	st->body_capacity = body_capacity;
	st->out = out;
	copy_cstr(st->host, req->host, host_len);
	st->use_tls = req->use_tls ? 1 : 0;
	st->address = req->address;
	st->port = req->address.port;
	if (st->port == 0)
		st->port = st->use_tls ? 443 : 80;
	st->address.port = st->port;
	copy_cstr(st->path, path, path_len);
	st->extra_headers_allowed = 1;
	st->phase = HTTP_PH_CONNECT;

	result.state = (void *)st;
	result.status = ASYNC_PENDING;
	return result;
}