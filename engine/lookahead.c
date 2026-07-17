#define _POSIX_C_SOURCE 200809L
#include "../deps/miniaudio.h"
#include "lookahead.h"
#include "engine.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#define LOOKAHEAD_SAMPLES (5 * SAMPLE_RATE)  /* 5-second window */

static pthread_t       s_thread;
static volatile int    s_running = 0;
static char            s_audio_root[512];

static pthread_mutex_t s_cond_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_cond       = PTHREAD_COND_INITIALIZER;

void lookahead_notify(void) {
    pthread_mutex_lock(&s_cond_mutex);
    pthread_cond_signal(&s_cond);
    pthread_mutex_unlock(&s_cond_mutex);
}

static float *decode_audio(const char *filename, uint32_t *out_frames) {
    char path[768];
    snprintf(path, sizeof(path), "%s/%s", s_audio_root, filename);

    ma_decoder decoder;
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 1, SAMPLE_RATE);
    if (ma_decoder_init_file(path, &cfg, &decoder) != MA_SUCCESS) {
        fprintf(stderr, "[lookahead] cannot open %s\n", path);
        return NULL;
    }

    ma_uint64 frame_count = 0;
    ma_decoder_get_length_in_pcm_frames(&decoder, &frame_count);
    if (frame_count == 0) {
        /* streaming format — read up to 10 min */
        frame_count = (ma_uint64)SAMPLE_RATE * 600;
    }

    float *buf = malloc(frame_count * sizeof(float));
    if (!buf) { ma_decoder_uninit(&decoder); return NULL; }

    ma_uint64 read = 0;
    ma_decoder_read_pcm_frames(&decoder, buf, frame_count, &read);
    ma_decoder_uninit(&decoder);

    *out_frames = (uint32_t)read;
    return buf;
}

static void *lookahead_loop(void *arg) {
    (void)arg;
    while (s_running) {
        uint32_t now      = atomic_load(&g_engine.master_sample_counter);
        uint32_t boundary = now + LOOKAHEAD_SAMPLES;

        for (int i = 0; i < MAX_ACTIVE_CUES; i++) {
            ActiveCue *c = &g_engine.cues[i];
            if (c->kind != CUE_AUDIO) continue;
            if (atomic_load_explicit(&c->is_finished, memory_order_relaxed)) {
                /* free buffer if present */
                if (c->audio_buffer) {
                    free(c->audio_buffer);
                    c->audio_buffer = NULL;
                    atomic_store(&c->is_ready, false);
                }
                continue;
            }
            if (atomic_load_explicit(&c->is_ready, memory_order_relaxed)) continue;

            /* Cue is upcoming and not yet loaded */
            if (c->target_sample <= boundary) {
                uint32_t frames = 0;
                float *buf = decode_audio(c->audio_filename, &frames);
                if (buf) {
                    c->audio_buffer  = buf;
                    c->total_samples = frames;
                    atomic_store_explicit(&c->is_ready, true, memory_order_release);
                    printf("[lookahead] loaded %s (%u frames)\n", c->audio_filename, frames);
                } else {
                    atomic_store(&c->is_finished, true);
                }
            }
        }

        /* Wait up to 100ms, but wake immediately if lookahead_notify() is called */
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 100000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
        pthread_mutex_lock(&s_cond_mutex);
        pthread_cond_timedwait(&s_cond, &s_cond_mutex, &ts);
        pthread_mutex_unlock(&s_cond_mutex);
    }
    return NULL;
}

int lookahead_init(const char *audio_root) {
    snprintf(s_audio_root, sizeof(s_audio_root), "%s", audio_root);
    s_running = 1;
    return pthread_create(&s_thread, NULL, lookahead_loop, NULL);
}

void lookahead_shutdown(void) {
    s_running = 0;
    lookahead_notify(); /* unblock the condvar wait so the thread exits promptly */
    pthread_join(s_thread, NULL);
}
