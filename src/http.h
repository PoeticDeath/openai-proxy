#ifndef HTTP_H
#define HTTP_H

#include <stddef.h>

/* One parsed HTTP message (request or response), headers + body. */

typedef struct {
    char *name;   /* request: "GET"  response: status code string "200" */
    char *path;   /* request: path   response: reason phrase            */
    char **keys;
    char **vals;
    size_t n_headers;
    char *body;   /* NUL-terminated body text */
    size_t body_len;
} http_msg;

/* ---- server side (the proxy listens) ---- */

/* Accept one connection on the listening socket (fd from http_listen). */
int http_accept(int listen_fd);

/* Start a TCP listener on the given port, SO_REUSEADDR. Returns fd or -1. */
int http_listen(int port);

/* Read one request from a connected socket. Returns malloc'd http_msg or NULL. */
http_msg *http_read_request(int fd);

/* Read one response (status line + headers + body) from a connected socket. */
http_msg *http_read_response(int fd);

/* Write a response back to the client. */
void http_write_response(int fd, int status, const char *reason,
                         const char *content_type, const char *body, size_t body_len);

/* ---- client side (the proxy forwards upstream) ---- */

/* Connect to host:port. Returns fd or -1. */
int http_connect(const char *host, int port);

/* Send a POST with JSON body; returns parsed response or NULL. */
http_msg *http_post_json(int fd, const char *path, const char *body);

void http_msg_free(http_msg *m);

#endif
