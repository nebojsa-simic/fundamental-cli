---
name: fundamental-dns
description: DNS resolution with the Fundamental Library - resolve hostnames to IPv4 (A-record) over UDP via fun_dns_resolve / fun_dns_resolve_a
license: MIT
compatibility: Complements fundamental-expert, fundamental-network, fundamental-http
metadata:
  author: fundamental-library
  version: "1.0"
  category: networking
  related: fundamental-http, fundamental-network
---

# Fundamental Library - DNS Skill

Minimal A-record (IPv4) resolver built on the network module. Resolves a
hostname over UDP against a public resolver: `1.1.1.1` first, `8.8.8.8` as a
fallback, with a bounded timeout.

## Quick Reference

| Task | Function | Returns |
|------|----------|---------|
| Resolve hostname to IPv4 bytes | `fun_dns_resolve_a(host, ip[4])` | `int` (0 = ok) |
| Resolve hostname to a `NetworkAddress` (IPv4 + port) | `fun_dns_resolve(host, port)` | `NetworkAddressResult` |
| Timeout constant | `DNS_TIMEOUT_MS` (3000) | macro |
| Build/parse (testing) | `fun_dns_build_query`, `fun_dns_parse_response` | — |

Resolution is a short, blocking operation (UDP request/response with a timeout);
it is intended to be called before an async connect, e.g. before `fun_http_get`.

## Task: Resolve hostname → NetworkAddress

```c
#include "fundamental/dns/dns.h"
#include "fundamental/console/console.h"

int resolve_example(void)
{
    NetworkAddressResult addr = fun_dns_resolve("github.com", 443);
    if (fun_error_is_error(addr.error)) {
        /* addr.error.code == ERROR_CODE_DNS_RESOLVE_FAILED */
        fun_console_error_line("DNS resolution failed");
        return 1;
    }
    /* addr.value.family == NETWORK_ADDRESS_IPV4
       addr.value.bytes[0..3] = IP, addr.value.port = 443
       Use it with fun_network_tcp_connect / fun_network_tls_connect  */
    return 0;
}
```

## Task: Resolve hostname → raw IPv4 bytes

```c
uint8_t ip[4];
if (fun_dns_resolve_a("example.com", ip) == 0) {
    /* ip == { 93, 184, 216, 34 } (for example) */
}
```

## Notes

- Only **A records (IPv4)** are resolved; there is no AAAA/IPv6 lookup yet.
- No DNS caching; each call performs a fresh query. Cache the resulting
  `NetworkAddress` yourself if you resolve repeatedly.
- Uses the public resolvers `1.1.1.1` then `8.8.8.8`. No system resolver config
  is read.

## Build dependencies

Only needs the DNS module plus the network arch layer:

```
src/dns/dns.c
arch/network/<platform>/network.c
```

(Windows: `-lws2_32`.) If you also use the console/string modules (as tests do),
add their sources — see `tests/dns/build-windows-amd64.bat`.

## See Also

- `fundamental-http.md` — typical consumer of DNS resolution
- `fundamental-network.md` — raw TCP/UDP and `NetworkAddress`
- `include/fundamental/dns/dns.h`