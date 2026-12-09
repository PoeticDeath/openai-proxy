/*
 * openai-proxy: a from-scratch C proxy for OpenAI-compatible chat APIs.
 *
 *   client  ->  this proxy (listens on PROXY_PORT, default 8081)
 *   proxy   ->  upstream local model at server.local:8080 (/v1/chat/completions)
 *
 * Every request and response is printed to stdout/stderr as pretty JSON.
 * Build:  make     Run:  ./openai-proxy [proxy_port] [upstream_host] [upstream_port]
 */

#include "http.h"
#include "json.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_BODY (8u * 1024 * 1024)

static long long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static void banner(const char *label) {
    printf("\n===== %s =====\n", label);
    fflush(stdout);
}

static void send_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    while (len > 0) {
        ssize_t w = send(fd, p, len, MSG_NOSIGNAL);
        if (w <= 0) return;
        p += w;
        len -= (size_t)w;
    }
}

/* Print the request line + headers we read from the client. */
static void print_request_head(const http_msg *req) {
    printf("%s %s HTTP/1.1\n", req->name ? req->name : "GET",
           req->path && *req->path ? req->path : "/");
    for (size_t i = 0; i < req->n_headers; i++)
        printf("%s: %s\n", req->keys[i], req->vals[i]);
    fflush(stdout);
}

/* True when the client request asks for a streamed (SSE) response.
 * "stream" is a JSON bool, so check the value type, not a string. */
static int wants_stream(const http_msg *req) {
    if (!req->body || req->body_len == 0) return 0;
    jval *bj = jparse(req->body, req->body_len);
    if (!bj) return 0;
    const jval *sv = jobj_get(bj, "stream");
    int s = sv && sv->type == J_BOOL && sv->num != 0;
    jfree(bj);
    return s;
}

/* Relay a streamed upstream response: read the status line and header block,
 * then forward each SSE chunk to the client as it arrives, printing chunks. */
static void relay_stream(int upfd, int cfd) {
    char hdr[8192];
    int n = 0;

    /* status line + header block from upstream, verbatim, up to \r\n\r\n */
    for (;;) {
        char c;
        ssize_t r = recv(upfd, &c, 1, 0);
        if (r <= 0) return;
        hdr[n++] = c;
        if (n >= 4 && hdr[n-4] == '\r' && hdr[n-3] == '\n' &&
            hdr[n-2] == '\r' && hdr[n-1] == '\n') break;
    }

    banner("UPSTREAM RESPONSE");
    fwrite(hdr, 1, (size_t)n, stdout);
    fflush(stdout);
    send_all(cfd, hdr, (size_t)n);

    /* stream the body until upstream closes */
    char buf[4096];
    for (;;) {
        ssize_t r = recv(upfd, buf, sizeof(buf), 0);
        if (r <= 0) break;
        fwrite(buf, 1, (size_t)r, stdout);
        fflush(stdout);
        send_all(cfd, buf, (size_t)r);
    }
}

/* Build the exact request bytes we send upstream, print them, forward.
 * Returns the parsed response for non-streamed requests; for streamed ones,
 * relays SSE chunks to cfd live and returns NULL after closing upfd. */
static http_msg *forward(http_msg *req, const char *uphost, int upport, int cfd) {
    int fd = http_connect(uphost, upport);
    if (fd < 0) {
        fprintf(stderr, "[proxy] cannot connect to %s:%d: %s\n",
                uphost, upport, strerror(errno));
        return NULL;
    }

    /* Forward the client's method, path and headers (authorization, content-type,
     * ...) to upstream. Host is rebuilt; everything else passes through,
     * including the API token in `authorization`. Content-Length is only sent
     * when there is a body; Connection stays as the client sent it. */
    char hdr[8192];
    int n = snprintf(hdr, sizeof(hdr),
        "%s %s HTTP/1.1\r\n"
        "Host: %s:%d\r\n",
        req->name && *req->name ? req->name : "POST",
        req->path && *req->path ? req->path : "/v1/chat/completions",
        uphost, upport);
    for (size_t i = 0; i < req->n_headers; i++) {
        const char *k = req->keys[i];
        if (!strcasecmp(k, "Host") || !strcasecmp(k, "Content-Length"))
            continue;
        n += snprintf(hdr + n, sizeof(hdr) - (size_t)n, "%s: %s\r\n", k, req->vals[i]);
    }
    if (req->body_len > 0)
        n += snprintf(hdr + n, sizeof(hdr) - (size_t)n,
            "Content-Length: %zu\r\n", req->body_len);
    n += snprintf(hdr + n, sizeof(hdr) - (size_t)n, "\r\n");

    banner("UPSTREAM REQUEST (bytes we send)");
    fputs(hdr, stdout);
    jval *bj = (req->body_len < MAX_BODY) ? jparse(req->body, req->body_len) : NULL;
    if (bj) { jprint(bj); jfree(bj); }
    else printf("%s\n", req->body ? req->body : "");

    char *msg = malloc((size_t)n + req->body_len);
    if (!msg) { close(fd); return NULL; }
    memcpy(msg, hdr, (size_t)n);
    memcpy(msg + n, req->body, req->body_len);
    send_all(fd, msg, (size_t)n + req->body_len);
    free(msg);

    if (wants_stream(req)) {
        relay_stream(fd, cfd); /* relays SSE to the client as chunks arrive */
        close(fd);
        return NULL;
    }

    http_msg *resp = http_read_response(fd); /* response uses same reader */
    close(fd);
    return resp;
}

int main(int argc, char **argv) {
    int proxy_port     = argc > 1 ? atoi(argv[1]) : 8081;
    const char *uphost = argc > 2 ? argv[2] : "server.local";
    int upport         = argc > 3 ? atoi(argv[3]) : 8080;

    int lfd = http_listen(proxy_port);
    if (lfd < 0) {
        fprintf(stderr, "[proxy] cannot listen on port %d: %s\n", proxy_port, strerror(errno));
        return 1;
    }
    printf("[proxy] listening on :%d, forwarding to %s:%d\n", proxy_port, uphost, upport);
    fflush(stdout);

    for (;;) {
        int cfd = http_accept(lfd);
        if (cfd < 0) continue;

        long long t0 = now_ms();
        http_msg *req = http_read_request(cfd);
        if (!req) { close(cfd); continue; }

        banner("CLIENT REQUEST");
        print_request_head(req);
        jval *body = (req->body_len < MAX_BODY) ? jparse(req->body, req->body_len) : NULL;
        if (body) jprint(body);
        else printf("%s\n", req->body ? req->body : "");

        int streamed = wants_stream(req);
        http_msg *resp = forward(req, uphost, upport, cfd);

        if (streamed) {
            /* relay_stream already printed and forwarded the SSE response */
            printf("\n===== DONE @ %.3fs =====\n", (double)(now_ms() - t0) / 1000.0);
            fflush(stdout);
            jfree(body);
            http_msg_free(req);
            close(cfd);
            continue;
        }

        banner("UPSTREAM RESPONSE");
        fflush(stdout);
        if (!resp) {
            const char *err = "{\"error\":\"proxy: upstream unreachable\"}";
            printf("%s\n", err);
            fflush(stdout);
            http_write_response(cfd, 502, "Bad Gateway", "application/json", err, strlen(err));
        } else {
            printf("HTTP/1.1 %s %s\n", resp->name, resp->path);
            jval *rb = resp->body_len < MAX_BODY ? jparse(resp->body, resp->body_len) : NULL;
            if (rb) { jprint(rb); jfree(rb); }
            else printf("%s\n", resp->body ? resp->body : "");
            fflush(stdout);

            /* relay upstream response back to the client: status code with a
             * valid reason phrase, pass-through headers, body. Content-Encoding
             * is dropped (the proxy relays the body uncompressed) and Connection
             * mirrors what the client asked for. */
            int status = atoi(resp->name);
            const char *reason = (resp->path && *resp->path) ? resp->path : "OK";
            int keep_alive = 0;
            for (size_t i = 0; i < req->n_headers; i++)
                if (!strcasecmp(req->keys[i], "Connection") &&
                    strcasecmp(req->vals[i], "close") != 0)
                    keep_alive = 1;
            char rhdr[8192];
            int rn = snprintf(rhdr, sizeof(rhdr),
                "HTTP/1.1 %d %s\r\n", status, reason);
            for (size_t i = 0; i < resp->n_headers; i++) {
                const char *k = resp->keys[i];
                if (!strcasecmp(k, "Content-Length") || !strcasecmp(k, "Connection") ||
                    !strcasecmp(k, "Content-Encoding") || !strcasecmp(k, "Transfer-Encoding"))
                    continue;
                rn += snprintf(rhdr + rn, sizeof(rhdr) - (size_t)rn,
                               "%s: %s\r\n", k, resp->vals[i]);
            }
            rn += snprintf(rhdr + rn, sizeof(rhdr) - (size_t)rn,
                "Content-Length: %zu\r\n"
                "Connection: %s\r\n\r\n",
                resp->body_len, keep_alive ? "keep-alive" : "close");
            send_all(cfd, rhdr, (size_t)rn);
            send_all(cfd, resp->body, resp->body_len);
        }

        printf("\n===== DONE @ %.3fs =====\n", (double)(now_ms() - t0) / 1000.0);
        fflush(stdout);
        jfree(body);
        http_msg_free(req);
        http_msg_free(resp);
        close(cfd);
    }
    return 0;
}
