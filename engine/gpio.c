#define _POSIX_C_SOURCE 200809L
#include "gpio.h"
#include "engine.h"
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <gpiod.h>

#define MAX_PINS     16
#define DEBOUNCE_US  5000   /* 5 ms — mechanical switch debounce */

typedef struct {
    unsigned int pin;
    char         bag_id[UUID_LEN];
    int64_t      last_fire_us; /* software debounce timestamp (v1 only) */
} PinBag;

static pthread_t    s_thread;
static volatile int s_running  = 0;
static PinBag       s_pins[MAX_PINS];
static int          s_pin_count = 0;

/* =========================================================
 * libgpiod v2 (Raspberry Pi OS bookworm / Debian 12+)
 * ========================================================= */
#if LIBGPIOD_V2

#define GPIO_CHIP_PATH    "/dev/gpiochip0"
#define POLL_TIMEOUT_NS   50000000LL  /* 50 ms */

static struct gpiod_chip         *s_chip    = NULL;
static struct gpiod_line_request *s_request = NULL;

static void rebuild_request(void) {
    if (s_request) { gpiod_line_request_release(s_request); s_request = NULL; }
    s_pin_count = 0;
    if (!s_chip) return;

    Project *p = g_engine.project;
    if (!p) return;

    unsigned int offsets[MAX_PINS];
    int n = 0;
    for (int i = 0; i < p->bag_count && n < MAX_PINS; i++) {
        Bag *b = &p->bags[i];
        if (b->trigger_type != TRIGGER_GPIO) continue;
        offsets[n]    = (unsigned int)b->gpio_pin;
        s_pins[n].pin = (unsigned int)b->gpio_pin;
        memcpy(s_pins[n].bag_id, b->id, UUID_LEN);
        n++;
    }
    s_pin_count = n;
    if (n == 0) return;

    struct gpiod_line_settings *settings = gpiod_line_settings_new();
    if (!settings) return;
    gpiod_line_settings_set_direction(settings, GPIOD_LINE_DIRECTION_INPUT);
    gpiod_line_settings_set_edge_detection(settings, GPIOD_LINE_EDGE_FALLING);
    gpiod_line_settings_set_bias(settings, GPIOD_LINE_BIAS_PULL_UP);
    gpiod_line_settings_set_debounce_period_us(settings, DEBOUNCE_US);

    struct gpiod_line_config *lc = gpiod_line_config_new();
    if (!lc) { gpiod_line_settings_free(settings); return; }
    gpiod_line_config_add_line_settings(lc, offsets, (size_t)n, settings);

    struct gpiod_request_config *rc = gpiod_request_config_new();
    if (rc) gpiod_request_config_set_consumer(rc, "mcqlab");

    s_request = gpiod_chip_request_lines(s_chip, rc, lc);
    if (!s_request)
        fprintf(stderr, "[gpio] failed to request %d lines\n", n);

    gpiod_request_config_free(rc);
    gpiod_line_config_free(lc);
    gpiod_line_settings_free(settings);
}

static void *gpio_loop(void *arg) {
    (void)arg;
    struct gpiod_edge_event_buffer *evbuf = gpiod_edge_event_buffer_new(16);

    while (s_running) {
        if (!s_request || s_pin_count == 0) {
            usleep(200000);
            rebuild_request();
            continue;
        }

        int ret = gpiod_line_request_wait_edge_events(s_request, POLL_TIMEOUT_NS);
        if (ret == 1) {
            int nevents = gpiod_line_request_read_edge_events(s_request, evbuf, 16);
            for (int i = 0; i < nevents; i++) {
                struct gpiod_edge_event *ev =
                    gpiod_edge_event_buffer_get_event(evbuf, (size_t)i);
                unsigned int offset = gpiod_edge_event_get_line_offset(ev);
                for (int j = 0; j < s_pin_count; j++) {
                    if (s_pins[j].pin == offset) {
                        RingCmd cmd = { .type = CMD_FIRE_BAG };
                        memcpy(cmd.bag_id, s_pins[j].bag_id, UUID_LEN);
                        ring_push(&g_engine.trigger_ring, &cmd);
                        break;
                    }
                }
            }
        }

        static int tick = 0;
        if (++tick > 40) { tick = 0; rebuild_request(); }
    }

    gpiod_edge_event_buffer_free(evbuf);
    return NULL;
}

int gpio_monitor_start(void) {
    s_chip = gpiod_chip_open(GPIO_CHIP_PATH);
    if (!s_chip) {
        fprintf(stderr, "[gpio] cannot open %s (non-Pi or no permission)\n", GPIO_CHIP_PATH);
        return 0;
    }
    s_running = 1;
    return pthread_create(&s_thread, NULL, gpio_loop, NULL);
}

void gpio_monitor_stop(void) {
    s_running = 0;
    if (s_chip) {
        pthread_join(s_thread, NULL);
        if (s_request) { gpiod_line_request_release(s_request); s_request = NULL; }
        gpiod_chip_close(s_chip);
        s_chip = NULL;
    }
}

/* =========================================================
 * libgpiod v1 (Debian 11 / older Raspberry Pi OS)
 * ========================================================= */
#else /* LIBGPIOD_V1 */

#define GPIO_CHIP "gpiochip0"

static struct gpiod_chip *s_chip = NULL;
static struct gpiod_line *s_lines[MAX_PINS];

static void rebuild_pin_list(void) {
    for (int i = 0; i < s_pin_count; i++) {
        if (s_lines[i]) { gpiod_line_release(s_lines[i]); s_lines[i] = NULL; }
    }
    s_pin_count = 0;
    if (!s_chip) return;

    Project *p = g_engine.project;
    if (!p) return;
    for (int i = 0; i < p->bag_count && s_pin_count < MAX_PINS; i++) {
        Bag *b = &p->bags[i];
        if (b->trigger_type != TRIGGER_GPIO) continue;
        struct gpiod_line *line = gpiod_chip_get_line(s_chip, (unsigned)b->gpio_pin);
        if (!line) continue;
        struct gpiod_line_request_config cfg = {
            .consumer     = "mcqlab",
            .request_type = GPIOD_LINE_REQUEST_EVENT_FALLING_EDGE,
            .flags        = GPIOD_LINE_REQUEST_FLAG_BIAS_PULL_UP,
        };
        if (gpiod_line_request(line, &cfg, 0) < 0) {
            gpiod_line_release(line);
            continue;
        }
        s_lines[s_pin_count]              = line;
        s_pins[s_pin_count].pin           = (unsigned)b->gpio_pin;
        s_pins[s_pin_count].last_fire_us  = 0;
        memcpy(s_pins[s_pin_count].bag_id, b->id, UUID_LEN);
        s_pin_count++;
    }
}

static void *gpio_loop(void *arg) {
    (void)arg;
    while (s_running) {
        if (s_pin_count == 0) { usleep(200000); rebuild_pin_list(); continue; }
        for (int i = 0; i < s_pin_count; i++) {
            struct timespec ts = { .tv_sec = 0, .tv_nsec = 50000000 };
            if (gpiod_line_event_wait(s_lines[i], &ts) == 1) {
                struct gpiod_line_event le;
                gpiod_line_event_read(s_lines[i], &le);
                struct timespec now;
                clock_gettime(CLOCK_MONOTONIC, &now);
                int64_t now_us = (int64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
                if (now_us - s_pins[i].last_fire_us < DEBOUNCE_US) continue;
                s_pins[i].last_fire_us = now_us;
                RingCmd cmd = { .type = CMD_FIRE_BAG };
                memcpy(cmd.bag_id, s_pins[i].bag_id, UUID_LEN);
                ring_push(&g_engine.trigger_ring, &cmd);
            }
        }
        static int tick = 0;
        if (++tick > 40) { tick = 0; rebuild_pin_list(); }
    }
    return NULL;
}

int gpio_monitor_start(void) {
    s_chip = gpiod_chip_open_by_name(GPIO_CHIP);
    if (!s_chip) {
        fprintf(stderr, "[gpio] cannot open %s (non-Pi or no permission)\n", GPIO_CHIP);
        return 0;
    }
    s_running = 1;
    return pthread_create(&s_thread, NULL, gpio_loop, NULL);
}

void gpio_monitor_stop(void) {
    s_running = 0;
    if (s_chip) {
        pthread_join(s_thread, NULL);
        for (int i = 0; i < s_pin_count; i++)
            if (s_lines[i]) gpiod_line_release(s_lines[i]);
        gpiod_chip_close(s_chip);
        s_chip = NULL;
    }
}

#endif /* LIBGPIOD_V2 */
