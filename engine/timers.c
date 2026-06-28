#define _POSIX_C_SOURCE 200809L
#include "timers.h"
#include "engine.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <pthread.h>
#include <unistd.h>
#include <time.h>

static pthread_t    s_thread;
static volatile int s_running = 0;

#define MAX_TIMER_BAGS 64

typedef struct {
    char   bag_id[UUID_LEN];
    double fire_at;   /* monotonic seconds */
    int    fired;
} TimerEntry;

static TimerEntry s_entries[MAX_TIMER_BAGS];
static int        s_entry_count = 0;
static pthread_mutex_t s_mutex = PTHREAD_MUTEX_INITIALIZER;

static double mono_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

void timers_reset(void) {
    pthread_mutex_lock(&s_mutex);
    s_entry_count = 0;
    Project *p = g_engine.project;
    if (p) {
        double now = mono_now();
        for (int i = 0; i < p->bag_count && s_entry_count < MAX_TIMER_BAGS; i++) {
            Bag *b = &p->bags[i];
            if (b->trigger_type != TRIGGER_TIMER) continue;
            TimerEntry *e = &s_entries[s_entry_count++];
            memcpy(e->bag_id, b->id, UUID_LEN);
            e->fire_at = now + b->timer_seconds;
            e->fired   = 0;
        }
    }
    pthread_mutex_unlock(&s_mutex);
}

static void *timer_loop(void *arg) {
    (void)arg;
    while (s_running) {
        double now = mono_now();
        pthread_mutex_lock(&s_mutex);
        for (int i = 0; i < s_entry_count; i++) {
            TimerEntry *e = &s_entries[i];
            if (!e->fired && now >= e->fire_at) {
                e->fired = 1;
                RingCmd cmd = { .type = CMD_FIRE_BAG };
                memcpy(cmd.bag_id, e->bag_id, UUID_LEN);
                ring_push(&g_engine.trigger_ring, &cmd);
            }
        }
        pthread_mutex_unlock(&s_mutex);
        usleep(10000); /* 10ms resolution */
    }
    return NULL;
}

int timers_start(void) {
    s_running = 1;
    return pthread_create(&s_thread, NULL, timer_loop, NULL);
}

void timers_stop(void) {
    s_running = 0;
    pthread_join(s_thread, NULL);
}
