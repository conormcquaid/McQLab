#define _POSIX_C_SOURCE 200809L
#include "hid.h"
#include "engine.h"
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <poll.h>
#include <dirent.h>
#include <fcntl.h>
#include <libevdev/libevdev.h>

#define MAX_CODES       16
#define MAX_DEVICES     8
#define DEBOUNCE_US     5000    /* 5 ms — mechanical switch debounce */
#define POLL_TIMEOUT_MS 50
#define REBUILD_TICKS   40      /* ~2s at 50ms poll — rediscover bags + devices */

typedef struct {
    int     code;
    char    bag_id[UUID_LEN];
    int64_t last_fire_us;
} CodeBag;

typedef struct {
    int               fd;
    struct libevdev  *dev;
} InputDev;

static pthread_t    s_thread;
static volatile int s_running = 0;

static CodeBag       s_codes[MAX_CODES];
static int           s_code_count = 0;

static InputDev       s_devs[MAX_DEVICES];
static int             s_dev_count = 0;

static pthread_mutex_t s_learn_mutex  = PTHREAD_MUTEX_INITIALIZER;
static int              s_learn_armed = 0;
static char             s_learn_bag_id[UUID_LEN];

static int64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void close_devices(void) {
    for (int i = 0; i < s_dev_count; i++) {
        if (s_devs[i].dev) libevdev_free(s_devs[i].dev);
        if (s_devs[i].fd >= 0) close(s_devs[i].fd);
    }
    s_dev_count = 0;
}

/* Open every /dev/input/eventN that reports EV_KEY and isn't a mouse
 * (EV_REL) — covers keyboards, joysticks/gamepads, and generic HID button
 * boxes uniformly, no device allowlist needed. Non-fatal if none found
 * (e.g. no HID box plugged in, or a Pi build with no desktop peripherals):
 * the poll loop just idles until the next rebuild. */
static void open_devices(void) {
    close_devices();
    DIR *d = opendir("/dev/input");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) && s_dev_count < MAX_DEVICES) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char path[300];
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        struct libevdev *dev = NULL;
        if (libevdev_new_from_fd(fd, &dev) < 0) { close(fd); continue; }
        if (!libevdev_has_event_type(dev, EV_KEY) || libevdev_has_event_type(dev, EV_REL)) {
            libevdev_free(dev);
            close(fd);
            continue;
        }
        s_devs[s_dev_count].fd  = fd;
        s_devs[s_dev_count].dev = dev;
        s_dev_count++;
    }
    closedir(d);
}

static void rebuild_codes(void) {
    s_code_count = 0;
    Project *p = g_engine.project;
    if (!p) return;
    for (int i = 0; i < p->bag_count && s_code_count < MAX_CODES; i++) {
        Bag *b = &p->bags[i];
        if (b->trigger_type != TRIGGER_HID) continue;
        s_codes[s_code_count].code         = b->hid_code;
        s_codes[s_code_count].last_fire_us = 0;
        memcpy(s_codes[s_code_count].bag_id, b->id, UUID_LEN);
        s_code_count++;
    }
}

static void handle_press(int code) {
    /* Learn mode takes priority over normal matching: capture this press
     * and report it back to the browser instead of firing a bag. */
    pthread_mutex_lock(&s_learn_mutex);
    if (s_learn_armed) {
        RingCmd cmd = { .type = CMD_HID_LEARNED };
        memcpy(cmd.hid_learned.bag_id, s_learn_bag_id, UUID_LEN);
        cmd.hid_learned.code = code;
        ring_push(&g_engine.notify_ring, &cmd);
        s_learn_armed = 0;
        pthread_mutex_unlock(&s_learn_mutex);
        return;
    }
    pthread_mutex_unlock(&s_learn_mutex);

    int64_t t = now_us();
    for (int i = 0; i < s_code_count; i++) {
        if (s_codes[i].code != code) continue;
        if (t - s_codes[i].last_fire_us < DEBOUNCE_US) continue;
        s_codes[i].last_fire_us = t;
        RingCmd cmd = { .type = CMD_FIRE_BAG };
        memcpy(cmd.bag_id, s_codes[i].bag_id, UUID_LEN);
        ring_push(&g_engine.trigger_ring, &cmd);
    }
}

static void *hid_loop(void *arg) {
    (void)arg;
    open_devices();
    rebuild_codes();

    int tick = 0;
    while (s_running) {
        if (s_dev_count == 0) {
            usleep(POLL_TIMEOUT_MS * 1000);
            if (++tick > REBUILD_TICKS) { tick = 0; open_devices(); rebuild_codes(); }
            continue;
        }

        struct pollfd fds[MAX_DEVICES];
        for (int i = 0; i < s_dev_count; i++) {
            fds[i].fd     = s_devs[i].fd;
            fds[i].events = POLLIN;
        }
        int ret = poll(fds, (nfds_t)s_dev_count, POLL_TIMEOUT_MS);
        if (ret > 0) {
            for (int i = 0; i < s_dev_count; i++) {
                if (!(fds[i].revents & POLLIN)) continue;
                struct input_event ev;
                int rc;
                while ((rc = libevdev_next_event(s_devs[i].dev,
                            LIBEVDEV_READ_FLAG_NORMAL, &ev)) == LIBEVDEV_READ_STATUS_SUCCESS) {
                    if (ev.type == EV_KEY && ev.value == 1)
                        handle_press(ev.code);
                }
            }
        }

        if (++tick > REBUILD_TICKS) { tick = 0; open_devices(); rebuild_codes(); }
    }

    close_devices();
    return NULL;
}

int hid_monitor_start(void) {
    s_running = 1;
    return pthread_create(&s_thread, NULL, hid_loop, NULL);
}

void hid_monitor_stop(void) {
    s_running = 0;
    pthread_join(s_thread, NULL);
}

void hid_start_learn(const char *bag_id) {
    pthread_mutex_lock(&s_learn_mutex);
    snprintf(s_learn_bag_id, UUID_LEN, "%s", bag_id);
    s_learn_armed = 1;
    pthread_mutex_unlock(&s_learn_mutex);
}
