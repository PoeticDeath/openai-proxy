# openai-proxy

A small, dependency-free C proxy for OpenAI-compatible chat APIs. It sits between
a client and an upstream model server, relaying requests and responses while
pretty-printing every message to the console — ideal for inspecting exactly what
is sent to and returned from a local model.

```
client  ──►  openai-proxy (:8081)  ──►  upstream /v1/chat/completions (server.local:8080)
```

## Features

- **Zero dependencies** — plain C11, POSIX sockets, and a hand-written JSON parser. No curl, no OpenSSL, no external libraries.
- **Full request relay** — method, path, and headers (including `authorization` and `content-type`) pass through to upstream; `Host` and `Content-Length` are rebuilt.
- **Streaming (SSE) support** — requests with `"stream": true` are relayed chunk-by-chunk as they arrive, so responses stream live.
- **Verbose logging** — every client request, upstream request, and upstream response is printed as pretty JSON, with per-request timing.
- **Pass-through responses** — upstream status codes and headers are relayed back to the client; unreachable upstream returns `502 Bad Gateway`.

## Requirements

- Linux (or any POSIX system) with a C11 compiler (`cc`/`gcc`/`clang`)
- `make`

No third-party libraries are needed.

## Build

```sh
make
```

This produces the `openai-proxy` binary from `src/json.c`, `src/http.c`, and `src/main.c`.

## Run

```sh
./openai-proxy [proxy_port] [upstream_host] [upstream_port]
```

Defaults: `proxy_port = 8081`, `upstream_host = server.local`, `upstream_port = 8080`.

```sh
./openai-proxy 8081 server.local 8080   # explicit (same as defaults)
make run                                # shorthand for the above
```

## Use

Point any OpenAI-compatible client at the proxy:

```sh
curl http://localhost:8081/v1/chat/completions \
  -H "Content-Type: application/json" \
  -H "Authorization: Bearer <token>" \
  -d '{"model": "local-model", "messages": [{"role": "user", "content": "hello"}], "stream": false}'
```

The proxy prints the full exchange:

```
===== CLIENT REQUEST =====
POST /v1/chat/completions HTTP/1.1
Content-Type: application/json
Authorization: Bearer <token>
{
  "model": "local-model",
  "messages": [ ... ]
}

===== UPSTREAM REQUEST (bytes we send) =====
POST /v1/chat/completions HTTP/1.1
Host: server.local:8080
...

===== UPSTREAM RESPONSE =====
HTTP/1.1 200 OK
{ ... }

===== DONE @ 0.412s =====
```

Set `"stream": true` in the request body for SSE responses; chunks are printed and forwarded as they arrive.

## Project layout

```
openai-proxy/
├── Makefile
├── src/
│   ├── main.c    # proxy loop: accept, forward, relay, log
│   ├── http.c/h  # minimal HTTP reader/writer (server + client side)
│   └── json.c/h  # recursive JSON parser and pretty-printer
└── README.md
```

## Configuration notes

- **Body limit**: request/response bodies up to 8 MiB are parsed for pretty-printing; larger bodies pass through unformatted.
- **Header buffer**: request and response header blocks are capped at 8 KiB.
- **Keep-alive**: the proxy mirrors the client's `Connection` header when relaying responses.
- **Content-Encoding / Transfer-Encoding** headers are dropped on relayed responses (the body is relayed uncompressed).

## Limitations

- Single-threaded: requests are handled one at a time.
- HTTP only; no TLS termination on the proxy side (tokens pass through in cleartext to upstream).
- Not intended as a production gateway — it is a debugging/inspection tool.

