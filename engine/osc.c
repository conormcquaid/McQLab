#define _POSIX_C_SOURCE 200809L
#include "osc.h"
#include "engine.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <pthread.h>

/* ---- OSC packet builder ---- */

/* Round up to next multiple of 4 */
static int pad4(int n) { return (n + 3) & ~3; }

/* Write a null-terminated padded OSC string into buf; return bytes written */
static int write_osc_string(uint8_t *buf, const char *str) {
    int len = (int)strlen(str) + 1;
    memcpy(buf, str, len);
    int padded = pad4(len);
    memset(buf + len, 0, padded - len);
    return padded;
}

static int build_osc_packet(uint8_t *buf, int buflen,
                            const char *endpoint,
                            OscValueType vtype, float fval, int32_t ival) {
    int pos = 0;
    pos += write_osc_string(buf + pos, endpoint);

    const char *tag = (vtype == OSC_FLOAT32) ? ",f" : ",i";
    pos += write_osc_string(buf + pos, tag);

    /* Write value big-endian */
    uint32_t raw;
    if (vtype == OSC_FLOAT32) {
        memcpy(&raw, &fval, 4);
    } else {
        raw = (uint32_t)ival;
    }
    uint32_t be = htonl(raw);
    memcpy(buf + pos, &be, 4);
    pos += 4;

    (void)buflen;
    return pos;
}

/* ---- send ---- */
void osc_send(const char *ip, uint16_t port, const char *endpoint,
              OscValueType vtype, float fval, int32_t ival) {
    uint8_t buf[512];
    int len = build_osc_packet(buf, sizeof(buf), endpoint, vtype, fval, ival);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return;

    struct sockaddr_in addr = {0};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(port);
    addr.sin_addr.s_addr = inet_addr(ip);

    sendto(fd, buf, len, 0, (struct sockaddr *)&addr, sizeof(addr));
    close(fd);
}

/* ---- listen thread ---- */

static pthread_t s_listen_thread;
static volatile int s_listen_running = 0;
static int s_listen_fd = -1;

static void *listen_loop(void *arg) {
    (void)arg;
    uint8_t buf[1024];
    while (s_listen_running) {
        struct sockaddr_in src;
        socklen_t srclen = sizeof(src);
        ssize_t n = recvfrom(s_listen_fd, buf, sizeof(buf) - 1, 0,
                             (struct sockaddr *)&src, &srclen);
        if (n <= 0) break;

        /* Minimal OSC parse: extract endpoint string */
        buf[n] = '\0';
        const char *endpoint = (const char *)buf;

        /* Check against all bags in armed project */
        /* We check the project directly (read-only, safe from listen thread) */
        Project *p = g_engine.project;
        if (!p) continue;
        for (int i = 0; i < p->bag_count; i++) {
            Bag *b = &p->bags[i];
            if (b->trigger_type == TRIGGER_OSC &&
                strcmp(b->osc_endpoint, endpoint) == 0) {
                RingCmd cmd = { .type = CMD_FIRE_BAG };
                memcpy(cmd.bag_id, b->id, UUID_LEN);
                ring_push(&g_engine.trigger_ring, &cmd);
            }
        }
    }
    return NULL;
}

int osc_listen_start(uint16_t port) {
    s_listen_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (s_listen_fd < 0) return -1;

    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
    setsockopt(s_listen_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr = {0};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(s_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(s_listen_fd);
        return -1;
    }

    s_listen_running = 1;
    return pthread_create(&s_listen_thread, NULL, listen_loop, NULL);
}

void osc_listen_stop(void) {
    s_listen_running = 0;
    close(s_listen_fd);
    pthread_join(s_listen_thread, NULL);
}
