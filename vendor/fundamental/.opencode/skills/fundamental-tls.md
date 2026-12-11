---
name: fundamental-tls
description: TLS 1.2 client with the Fundamental Library - fun_network_tls_connect/upgrade, server certificate validation, embedded root CA bundle, tls.ca_bundle override
license: MIT
compatibility: Complements fundamental-expert, fundamental-network, fundamental-http, fundamental-crypto
metadata:
  author: fundamental-library
  version: "1.0"
  category: networking
  related: fundamental-http, fundamental-network, fundamental-dns, fundamental-crypto
---

# Fundamental Library - TLS Skill

A zero-dependency TLS 1.2 client (cipher suite
`ECDHE_ECDSA_AES_128_GCM_SHA256`) integrated into the network module. Once a
connection is TLS-enabled, `fun_network_tcp_send` / `fun_network_tcp_receive_exact`
transparently encrypt/decrypt — you use the same network calls.

> For a full HTTPS request, use the `http` module (`fun_http_get`) which wraps
> this automatically. Use the network TLS API directly only when you need raw
> TLS sockets.

## Quick Reference

| Task | Function | Returns |
|------|----------|---------|
| Connect (TCP + TLS handshake) | `fun_network_tls_connect(addr, hostname, &conn)` | `AsyncResult` |
| Upgrade an existing TCP connection | `fun_network_tls_upgrade(conn, hostname)` | `AsyncResult` |
| Load trusted roots (config `tls.ca_bundle` else embedded) | `fun_tls_roots_load(roots, max)` | `size_t` |
| Load only the embedded roots | `fun_tls_default_roots(roots, max)` | `size_t` |
| Parse roots from a PEM string | `fun_tls_parse_pem_roots(pem, len, roots, max)` | `size_t` |

After completion, send/receive on the connection as usual — data is encrypted.

## Task: TLS connect, then send/receive

```c
#include "fundamental/network/network.h"
#include "fundamental/async/async.h"

int tls_roundtrip(NetworkAddress addr, const char *hostname)
{
    TcpNetworkConnection conn = NULL;

    AsyncResult r = fun_network_tls_connect(addr, hostname, &conn);
    fun_async_await(&r, 10000);
    if (r.status != ASYNC_COMPLETED) {
        /* r.error.code may be ERROR_CODE_TLS_CERTIFICATE_INVALID,
           ERROR_CODE_TLS_HOSTNAME_MISMATCH, ERROR_CODE_TLS_HANDSHAKE_FAILED,
           ERROR_CODE_TLS_BAD_RECORD_MAC, ... */
        return 1;
    }

    const char *req = "GET / HTTP/1.0\r\nHost: host\r\n\r\n";
    AsyncResult s = fun_network_tcp_send(conn, req, 28);   /* data + length */
    fun_async_await(&s, 5000);

    char buf[512];
    NetworkBuffer nb = { buf, 0 };
    AsyncResult rr = fun_network_tcp_receive_exact(conn, &nb, sizeof(buf));
    fun_async_await(&rr, 10000);

    fun_network_tcp_close(conn);
    return 0;
}
```

`hostname` is used both for SNI and for certificate hostname validation, so it
must match the certificate (pass the real hostname, not the IP).

## Task: Upgrade an existing TCP connection

```c
TcpNetworkConnection conn = NULL;
AsyncResult c = fun_network_tcp_connect(addr, &conn);
fun_async_await(&c, 5000);

AsyncResult u = fun_network_tls_upgrade(conn, "example.com");
fun_async_await(&u, 10000);
/* conn is now TLS-enabled */
```

## Root CA bundle

- An embedded bundle of common public roots is compiled in
  (`src/crypto/tls_root_certs.c`, generated from `certs/ca-bundle.pem`).
- Override at runtime with the `tls.ca_bundle` config key pointing at a PEM
  file of root certificates (the TLS/HTTP path loads it via `fun_tls_roots_load`).
- Regenerate the embedded store: `scripts/generate-root-certs.c`
  (`gcc -o gen scripts/generate-root-certs.c && ./gen certs/ca-bundle.pem src/crypto/tls_root_certs.c`).

## Supported algorithms (important limitation)

Certificate validation supports **P-256 ECDSA, P-384 ECDSA, and RSA
(PKCS#1 v1.5, SHA-256/384)** — see `fundamental-crypto.md`. Chains that use
other algorithms (e.g. Ed25519, P-521, SHA-1 signatures) are rejected.

## Build dependencies

TLS pulls in network + crypto + async + config + filesystem + string + console +
memory + random + timing. The canonical source list is in
`demos/github-fetch/build-windows-amd64.bat` (TLS + HTTP demo). Windows:
`-lws2_32 -lmswsock`.

## See Also

- `fundamental-http.md` — high-level HTTPS GET (recommended)
- `fundamental-crypto.md` — SHA-384, RSA/P-384 verify, X.509
- `fundamental-dns.md` — resolve the hostname first
- `include/fundamental/network/network.h` (TLS functions), `include/fundamental/tls/tls.h`