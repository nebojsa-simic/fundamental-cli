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
which also enforces the connect/read timeout.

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

The client follows 301/302/307/308 automatically, honours `Content-Length`
and `Transfer-Encoding: chunked`, sends a default `User-Agent`, and truncates
(and reports) when the body exceeds the buffer.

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

The HTTP client pulls in network + TLS + crypto + async + config + filesystem +
string + console + memory + random + timing. For the exact source list, copy:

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