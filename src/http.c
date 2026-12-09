#include "http.h"
#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */

static int read_line(int fd, char *line, size_t cap) {
    size_t i = 0;
    while (i < cap - 1) {
        char c;
        ssize_t r = recv(fd, &c, 1, 0);
        if (r <= 0) return -1; /* closed or error */
        if (c == '\n') break;
        if (c != '\r') line[i++] = c;
    }
    line[i] = '\0';
    return (int)i;
}

static int send_all(int fd, const void *buf, size_t len) {
    const char *p = buf;
    while (len > 0) {
        ssize_t w = send(fd, p, len, MSG_NOSIGNAL);
        if (w <= 0) return -1;
        p += w;
        len -= (size_t)w;
    }
    return 0;
}

/* ------------------------------------------------------------------ */

int http_listen(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = INADDR_ANY;
    sa.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) { close(fd); return -1; }
    if (listen(fd, 16) < 0) { close(fd); return -1; }
    return fd;
}

int http_accept(int listen_fd) {
    struct sockaddr_in sa;
    socklen_t sl = sizeof(sa);
    return accept(listen_fd, (struct sockaddr *)&sa, &sl);
}

int http_connect(const char *host, int port) {
    char portstr[8];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints = {0}, *res = NULL;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portstr, &hints, &res) != 0) return -1;
    int fd = -1;
    for (struct addrinfo *r = res; r; r = r->ai_next) {
        fd = socket(r->ai_family, r->ai_socktype, r->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv = { .tv_sec = 120, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        if (connect(fd, r->ai_addr, r->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

/* ------------------------------------------------------------------ */

void http_msg_free(http_msg *m) {
    if (!m) return;
    free(m->name);
    free(m->path);
    for (size_t i = 0; i < m->n_headers; i++) {
        free(m->keys[i]);
        free(m->vals[i]);
    }
    free(m->keys);
    free(m->vals);
    free(m->body);
    free(m);
}

/* Parse one HTTP message from socket fd. is_request: first line is "METHOD path ver". */
static http_msg *read_message(int fd, int is_request) {
    char line[4096];
    if (read_line(fd, line, sizeof(line)) < 0) return NULL;

    http_msg *m = calloc(1, sizeof(http_msg));
    if (!m) return NULL;

    /* split first line on spaces */
    char *tok = strtok(line, " \t");
    if (!tok) { http_msg_free(m); return NULL; }

    if (!is_request) {
        /* response status line: "HTTP/<ver> <code> [reason]" — the version is
         * token 0, so shift tokens before storing. */
        char *second = strtok(NULL, " \t");
        if (!second) { http_msg_free(m); return NULL; }
        m->name = strdup(second);          /* status code, e.g. "200" */
        tok = strtok(NULL, " \t");         /* reason phrase, may be absent */
        m->path = strdup(tok ? tok : "");
    } else {
        m->name = strdup(tok);             /* method, e.g. "GET" */
        tok = strtok(NULL, " \t");
        if (tok) m->path = strdup(tok);
        if (!m->path) m->path = strdup("");
    }

    /* headers */
    size_t cap = 8;
    m->keys = malloc(cap * sizeof(char *));
    m->vals = malloc(cap * sizeof(char *));
    long content_length = -1;
    int chunked = 0;
    while (read_line(fd, line, sizeof(line)) > 0) {
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = '\0';
        char *val = colon + 1;
        while (*val == ' ') val++;
        if (m->n_headers == cap) {
            cap *= 2;
            m->keys = realloc(m->keys, cap * sizeof(char *));
            m->vals = realloc(m->vals, cap * sizeof(char *));
        }
        m->keys[m->n_headers] = strdup(line);
        m->vals[m->n_headers] = strdup(val);
        if (strcasecmp(line, "Content-Length") == 0)
            content_length = atol(val);
        if (strcasecmp(line, "Transfer-Encoding") == 0 && strcasecmp(val, "chunked") == 0)
            chunked = 1;
        m->n_headers++;
    }

    /* body */
    if (chunked) {
        size_t cap_b = 4096, len = 0;
        char *body = malloc(cap_b);
        for (;;) {
            if (read_line(fd, line, sizeof(line)) < 0) break;
            long n = strtol(line, NULL, 16);
            if (n <= 0) break;
            if (len + (size_t)n + 1 > cap_b) {
                cap_b = len + (size_t)n + 1;
                body = realloc(body, cap_b);
            }
            size_t got = 0;
            while (got < (size_t)n) {
                ssize_t r = recv(fd, body + len + got, (size_t)n - got, 0);
                if (r <= 0) { got = (size_t)n; break; } /* bail */
                got += (size_t)r;
            }
            len += got;
            read_line(fd, line, sizeof(line)); /* trailing CRLF */
        }
        body[len] = '\0';
        m->body = body;
        m->body_len = len;
    } else if (content_length > 0) {
        char *body = malloc((size_t)content_length + 1);
        size_t got = 0;
        while (got < (size_t)content_length) {
            ssize_t r = recv(fd, body + got, (size_t)content_length - got, 0);
            if (r <= 0) break;
            got += (size_t)r;
        }
        body[got] = '\0';
        m->body = body;
        m->body_len = got;
    } else if (!is_request) {
        /* HTTP/1.0 response with no Content-Length: the body is everything the
         * server sends before it closes the connection. */
        size_t cap_b = 4096, len = 0;
        char *body = malloc(cap_b);
        for (;;) {
            if (len + 1 > cap_b) {
                cap_b = len * 2;
                body = realloc(body, cap_b);
            }
            ssize_t r = recv(fd, body + len, cap_b - len - 1, 0);
            if (r <= 0) break; /* connection closed */
            len += (size_t)r;
        }
        body[len] = '\0';
        m->body = body;
        m->body_len = len;
    } else {
        m->body = strdup("");
        m->body_len = 0;
    }

    if (is_request && !m->name) { http_msg_free(m); return NULL; }
    return m;
}

http_msg *http_read_request(int fd) { return read_message(fd, 1); }

http_msg *http_read_response(int fd) { return read_message(fd, 0); }

/* ------------------------------------------------------------------ */

void http_write_response(int fd, int status, const char *reason,
                         const char *content_type, const char *body, size_t body_len) {
    char hdr[512];
    int n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        status, reason, content_type, body_len);
    if (send_all(fd, hdr, (size_t)n) == 0)
        send_all(fd, body, body_len);
}

/* ------------------------------------------------------------------ */

http_msg *http_post_json(int fd, const char *path, const char *body) {
    char hdr[512];
    int n = snprintf(hdr, sizeof(hdr),
        "POST %s HTTP/1.1\r\n"
        "Host: server.local:8080\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        path, strlen(body));
    if (send_all(fd, hdr, (size_t)n) != 0) return NULL;
    if (send_all(fd, body, strlen(body)) != 0) return NULL;
    return read_message(fd, 0);
}
