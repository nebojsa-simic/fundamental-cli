---
name: fundamental-http
description: HTTP/1.1 GET client with the Fundamental Library - async fun_http_get over HTTP/HTTPS, redirects, chunked/Content-Length, caller-buffer truncation
license: MIT
compatibility: Complements fundamental-expert, fundamental-network, fundamental-tls, fundamental-dns
metadata:
  author: fundamental-library
  version: "1.0"
  category: networking
  related: fundamental-tls, fundamental-dns, fundamental-network, fundamental-async, fundamental-string
---

# Fundamental Library - HTTP Client Skill

Copy-paste examples for the async HTTP/1.1 GET client (`http` module). It
performs GET over plain HTTP or HTTPS, into a caller-provided buffer.

## Quick Reference

| Task | Function | Returns |
|------|----------|---------|
| GET a URL (HTTP or HTTPS) | `fun_http_get(&req, body, cap, &resp)` | `AsyncResult` |
| Default User-Agent | `HTTP_DEFAULT_USER_AGENT` (`"fundamental-http/1.0"`) | macro |
| Max redirects | `HTTP_MAX_REDIRECTS` (10) | macro |

`fun_http_get` returns an `AsyncResult`; wait with `fun_async_await(&r, timeout_ms)`
which also enforces the connect/read timeout. Redirects (including cross-host
`https://` targets and HTTP -> HTTPS upgrades) are followed automatically; see
"Redirects and cross-host HTTPS" below.

## Key Types

```c
#include "fundamental/http/http.h"

typedef struct {
    NetworkAddress address;   /* resolved IP + port (use fun_dns_resolve)  */
    const char *host;         /* Host header + TLS SNI (e.g. "github.com") */
    const char *path;         /* request path, NULL => "/"                 */
    const char *user_agent;   /* NULL => HTTP_DEFAULT_USER_AGENT           */
    const char *extra_headers;/* NULL, or CRLF-terminated header lines     */
    int use_tls;              /* nonzero => HTTPS                          */
} HttpGet;

typedef struct {
    int status_code;          /* e.g. 200                                  */
    size_t body_length;       /* bytes written into your buffer            */
    size_t total_body_length; /* full size when known (Content-Length)     */
    int truncated;            /* 1 if the body exceeded the buffer         */
    int redirects_followed;
} HttpResponse;
```

The client follows 301/302/307/308 redirects carrying a `Location` header
automatically (up to `HTTP_MAX_REDIRECTS` = 10 hops), including cross-host
HTTPS targets and HTTP -> HTTPS upgrades. `300`/`303`/`304` responses (even
with a valid `Location`) and redirect statuses without `Location` are returned
as final responses. It honours `Content-Length` and
`Transfer-Encoding: chunked`, sends a default `User-Agent`, and truncates (and
reports) when the body exceeds the buffer.

## Task: HTTPS GET (DNS + TLS + HTTP end to end)

```c
#include "fundamental/dns/dns.h"
#include "fundamental/http/http.h"
#include "fundamental/console/console.h"
#include "fundamental/async/async.h"

int fetch_github(void)
{
    /* 1. Resolve hostname -> IP (DNS module) */
    NetworkAddressResult addr = fun_dns_resolve("github.com", 443);
    if (fun_error_is_error(addr.error)) {
        fun_console_error_line("DNS failed");
        return 1;
    }

    /* 2. Configure the request */
    char body[8192];
    HttpResponse resp;
    HttpGet req = {
        .address = addr.value,
        .host    = "github.com",
        .path    = "/",
        .user_agent = NULL,          /* default */
        .extra_headers = NULL,
        .use_tls = 1,                /* HTTPS */
    };

    /* 3. Perform it with a timeout */
    AsyncResult r = fun_http_get(&req, body, sizeof(body), &resp);
    fun_async_await(&r, 20000);
    if (r.status != ASYNC_COMPLETED) {
        fun_console_error_line("request failed");
        return 1;
    }

    /* 4. Use resp.status_code / resp.body_length / body[] */
    return 0;
}
```

## Task: Plain HTTP GET

```c
HttpGet req = {
    .address = some_ipv4_addr,   /* e.g. from fun_dns_resolve("example.com", 80) */
    .host    = "example.com",
    .path    = "/index.html",
    .use_tls = 0,                /* plain HTTP */
};
AsyncResult r = fun_http_get(&req, body, sizeof(body), &resp);
fun_async_await(&r, 10000);
```

## Task: Custom headers / User-Agent

```c
HttpGet req = {
    .address = addr.value,
    .host    = "api.github.com",
    .path    = "/repos/owner/repo/releases/latest",
    .user_agent = "fun-cli/1.0",
    .extra_headers = "Accept: application/vnd.github+json\r\n"
                     "X-GitHub-Api-Version: 2022-11-28\r\n",
    .use_tls = 1,
};
```

`extra_headers` are sent only while the request target stays on the original
host (case-insensitive) and scheme; the first redirect that changes host or
scheme drops them permanently (that hop and all later hops).

## Redirects and cross-host HTTPS

- **Path-only targets**: `/...` references (including `//...`, which is always
  a path, never a host change) and same-host same-scheme absolute URLs update
  only the path. An explicit port on a same-host absolute URL is syntax-checked
  but ignored, and no DNS lookup is performed.
- **Cross-host HTTPS / HTTP -> HTTPS**: an `https://` target that changes host,
  or upgrades plain HTTP to HTTPS (same or different host), copies the Location
  host as written (host/scheme comparison is case-insensitive), resolves it
  through `fun_dns_resolve(host, port)` on the effective port (explicit port,
  else 443), and uses that host for the new TLS handshake SNI/certificate
  validation and the `Host` header. IPv4 literals such as `127.0.0.1` are
  validated lexically and still go through `fun_dns_resolve` (no numeric-host
  bypass).
- **Host header**: includes `:port` only when the effective port differs from
  the scheme default (`80` for HTTP, `443` for HTTPS), so an explicit `:80` or
  `:443` is omitted.
- **Rejected redirects**: `https://` -> `http://` downgrades and cross-host
  `http://` redirects while already on plain HTTP fail with
  `ERROR_CODE_TLS_PROTOCOL_ERROR` before any DNS lookup or new connection.
  Malformed `Location` values (present but empty/OWS-only, `#` fragments,
  unsupported schemes, invalid host/port/path characters, host > 255 bytes,
  path > 2047 bytes) and exceeding the redirect limit (more than 10 hops) also
  fail with `ERROR_CODE_TLS_PROTOCOL_ERROR`; DNS failures propagate as
  `ERROR_CODE_DNS_RESOLVE_FAILED`, and an oversized response header block
  still fails with `ERROR_CODE_BUFFER_TOO_SMALL`.
- **Initial request validation**: `NULL` `req` or `out` fails immediately with
  `ERROR_CODE_NULL_POINTER`; a `NULL`, empty, or > 255-byte `req->host`, or an
  empty or >= 2048-byte `req->path`, fails immediately with
  `ERROR_CODE_INVALID_ARGUMENT` (never truncated). A `NULL` path defaults to
  `/`, and a zero `req->address.port` means the scheme default (80/443).

## Task: Handle truncation (large bodies)

```c
if (resp.truncated)
    /* body[] holds only resp.body_length bytes; resp.total_body_length is
       the full size when the server sent Content-Length. */
```

## Formatting output (MANDATORY)

Do **not** hand-roll number formatting — use the string module:

```c
char line[256];
StringTemplateParam p[] = {
    { "status",  { .intValue = resp.status_code } },
    { "bytes",   { .intValue = (int64_t)resp.body_length } },
    { "trunc",   { .intValue = resp.truncated } },
};
fun_string_template("HTTP #{status}  #{bytes} bytes  truncated=#{trunc}",
                    p, 3, line, sizeof(line));
fun_console_write_line(line);
```

## Build dependencies

The HTTP client pulls in network + DNS + TLS + crypto + async + config +
filesystem + string + console + memory + random + timing. Every build script
that compiles `src/http/http.c` must also compile `src/dns/dns.c` (redirect
targets are resolved through `fun_dns_resolve`) and `src/network/network.c`.
For the exact source list, copy:

- `demos/github-fetch/build-windows-amd64.bat`
- `demos/github-fetch/build-linux-amd64.sh`

Windows link flags: `-lws2_32 -lmswsock`.

## See Also

- `fundamental-dns.md` — `fun_dns_resolve`, `fun_dns_resolve_a`
- `fundamental-tls.md` — TLS connect/upgrade, root CA bundle
- `fundamental-network.md` — raw TCP/UDP
- `fundamental-async.md` — `fun_async_await`
- `fundamental-string.md` — `fun_string_template`
- `include/fundamental/http/http.h`