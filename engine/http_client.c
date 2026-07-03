#include "http_client.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

int http_get(const char *host, int port, const char *path,
             char *body_out, size_t body_max) {
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct addrinfo *res = NULL;
    char port_str[8];
    snprintf(port_str, sizeof(port_str), "%d", port);
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) return -1;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { freeaddrinfo(res); return -1; }

    struct timeval tv = { .tv_sec = 3 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        freeaddrinfo(res); close(fd); return -1;
    }
    freeaddrinfo(res);

    char req[512];
    int rlen = snprintf(req, sizeof(req),
        "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
    if (send(fd, req, rlen, 0) != rlen) { close(fd); return -1; }

    /* Read full response */
    char resp[16384];
    int total = 0, n;
    while (total < (int)sizeof(resp) - 1 &&
           (n = recv(fd, resp + total, sizeof(resp) - 1 - total, 0)) > 0)
        total += n;
    close(fd);
    resp[total] = '\0';

    /* Find end of headers (\r\n\r\n) */
    char *body = strstr(resp, "\r\n\r\n");
    if (!body) return -1;
    body += 4;

    int blen = (int)(resp + total - body);
    if (blen <= 0) return -1;
    if ((size_t)blen >= body_max) blen = (int)body_max - 1;
    memcpy(body_out, body, blen);
    body_out[blen] = '\0';
    return blen;
}
