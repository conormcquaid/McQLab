#define MINIAUDIO_IMPLEMENTATION
#include "../deps/miniaudio.h"
#include "audio.h"
#include "engine.h"
#include <string.h>
#include <stdio.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <unistd.h>

static ma_context       s_context;
static ma_device        s_device;
static ma_device_config s_device_config;

static atomic_bool      s_running     = ATOMIC_VAR_INIT(false);
static pthread_t        s_retry_thread;
static volatile int     s_retry_stop  = 0;

bool audio_is_running(void) {
    return atomic_load_explicit(&s_running, memory_order_acquire);
}

static void audio_callback(ma_device *device, void *output, const void *input, ma_uint32 frame_count) {
    (void)device; (void)input;

    /* Elevate this thread to SCHED_FIFO on first call */
    static int rt_set = 0;
    if (!rt_set) {
        rt_set = 1;
        struct sched_param sp = { .sched_priority = sched_get_priority_max(SCHED_FIFO) };
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    }

    float *out = (float *)output;
    memset(out, 0, frame_count * 2 * sizeof(float)); /* stereo */

    /* Drain trigger commands first */
    engine_process_triggers();

    uint32_t block_start = atomic_load_explicit(
        &g_engine.master_sample_counter, memory_order_relaxed);
    uint32_t block_end   = block_start + frame_count;

    for (int i = 0; i < MAX_ACTIVE_CUES; i++) {
        ActiveCue *c = &g_engine.cues[i];
        if (atomic_load_explicit(&c->is_finished, memory_order_relaxed)) continue;

        bool ready   = atomic_load_explicit(&c->is_ready,   memory_order_acquire);
        bool playing = atomic_load_explicit(&c->is_playing,  memory_order_relaxed);

        /* Fire if target falls within or before this block */
        if (!playing && c->target_sample < block_end) {
            if (c->kind == CUE_AUDIO && !ready) {
                if (block_start > c->target_sample + 2 * SAMPLE_RATE) {
                    fprintf(stderr, "[audio] timeout waiting for %s\n", c->audio_filename);
                    atomic_store(&c->is_finished, true);
                }
                continue;
            }
            atomic_store_explicit(&c->is_playing, true, memory_order_relaxed);

            if (c->kind == CUE_OSC) {
                RingCmd nc = { .type = CMD_SEND_OSC };
                memcpy(nc.net_osc.ip, c->osc_ip, sizeof(nc.net_osc.ip));
                nc.net_osc.port  = c->osc_port;
                memcpy(nc.net_osc.endpoint, c->osc_endpoint, sizeof(nc.net_osc.endpoint));
                nc.net_osc.vtype = (int)c->osc_value_type;
                nc.net_osc.ival  = c->osc_int32;
                nc.net_osc.fval  = c->osc_float32;
                memcpy(nc.net_osc.trick_id, c->trick_id, UUID_LEN);
                ring_push(&g_engine.net_ring, &nc);
                atomic_store(&c->is_finished, true);
                RingCmd wsc = { .type = CMD_FIRE_NOW_WS };
                memcpy(wsc.trick_id, c->trick_id, UUID_LEN);
                ring_push(&g_engine.notify_ring, &wsc);
                continue;
            } else if (c->kind == CUE_PIXELBLAZE) {
                RingCmd nc = { .type = CMD_SEND_PIXELBLAZE };
                memcpy(nc.net_pb.ip, c->pb_ip, sizeof(nc.net_pb.ip));
                memcpy(nc.net_pb.command, c->pb_command, sizeof(nc.net_pb.command));
                memcpy(nc.net_pb.trick_id, c->trick_id, UUID_LEN);
                ring_push(&g_engine.net_ring, &nc);
                atomic_store(&c->is_finished, true);
                RingCmd wsc = { .type = CMD_FIRE_NOW_WS };
                memcpy(wsc.trick_id, c->trick_id, UUID_LEN);
                ring_push(&g_engine.notify_ring, &wsc);
                continue;
            } else if (c->kind == CUE_FADE) {
                /* Apply fade to all playing audio cues for the target bag */
                for (int j = 0; j < MAX_ACTIVE_CUES; j++) {
                    ActiveCue *t = &g_engine.cues[j];
                    if (t->kind != CUE_AUDIO) continue;
                    if (atomic_load_explicit(&t->is_finished, memory_order_relaxed)) continue;
                    if (memcmp(t->bag_id, c->fade_target_bag_id, UUID_LEN) != 0) continue;
                    t->fade_start_gain     = t->gain;
                    t->fade_target_gain    = c->fade_target_gain;
                    t->fade_start_sample   = block_start;
                    t->fade_end_sample     = block_start + c->fade_duration_samples;
                    t->fade_stop_when_done = c->fade_stop_when_done;
                    t->is_fading           = true;
                }
                atomic_store(&c->is_finished, true);
                continue;
            }
            /* CUE_AUDIO: fall through to mix loop */
        }

        if (c->kind != CUE_AUDIO) continue;
        if (!atomic_load_explicit(&c->is_playing, memory_order_relaxed)) continue;
        if (!ready) continue;
        if (c->is_paused) continue;

        /* Update gain for ongoing fade (per-block interpolation) */
        if (c->is_fading) {
            uint32_t elapsed = (block_start >= c->fade_start_sample)
                             ? block_start - c->fade_start_sample : 0;
            uint32_t dur = c->fade_end_sample - c->fade_start_sample;
            float t = (dur > 0) ? (float)elapsed / (float)dur : 1.0f;
            if (t >= 1.0f) {
                c->gain      = c->fade_target_gain;
                c->is_fading = false;
                if (c->fade_stop_when_done) {
                    atomic_store(&c->is_playing,  false);
                    atomic_store(&c->is_finished, true);
                    RingCmd wsc = { .type = CMD_FIRE_NOW_WS };
                    memcpy(wsc.trick_id, c->trick_id, UUID_LEN);
                    ring_push(&g_engine.notify_ring, &wsc);
                    goto check_follow;
                }
            } else {
                c->gain = c->fade_start_gain + t * (c->fade_target_gain - c->fade_start_gain);
            }
        }

        /* Mix audio into stereo output buffer */
        for (uint32_t s = 0; s < frame_count; s++) {
            uint64_t global = block_start + s;
            if (global < c->target_sample) continue;
            if (c->playhead >= c->total_samples) {
                if (c->loop) {
                    c->playhead = c->audio_start_frames;
                    continue;
                }
                atomic_store(&c->is_playing,  false);
                atomic_store(&c->is_finished, true);
                RingCmd wsc = { .type = CMD_FIRE_NOW_WS };
                memcpy(wsc.trick_id, c->trick_id, UUID_LEN);
                ring_push(&g_engine.notify_ring, &wsc);
                goto check_follow;
            }
            float sample = c->audio_buffer[c->playhead++] * c->gain;
            out[s * 2]     += sample;
            out[s * 2 + 1] += sample;
            if (out[s*2]   >  1.0f) out[s*2]   =  1.0f;
            if (out[s*2]   < -1.0f) out[s*2]   = -1.0f;
            if (out[s*2+1] >  1.0f) out[s*2+1] =  1.0f;
            if (out[s*2+1] < -1.0f) out[s*2+1] = -1.0f;
        }
        continue;

    check_follow:
        /* If this was the last cue for its bag and bag has auto-follow, trigger next */
        if (c->continue_mode == CONTINUE_AUTO_FOLLOW) {
            bool others = false;
            for (int j = 0; j < MAX_ACTIVE_CUES && !others; j++) {
                if (j == i) continue;
                ActiveCue *o = &g_engine.cues[j];
                if (!atomic_load_explicit(&o->is_finished, memory_order_relaxed) &&
                    memcmp(o->bag_id, c->bag_id, UUID_LEN) == 0)
                    others = true;
            }
            if (!others) {
                RingCmd fc = { .type = CMD_AUTO_FOLLOW };
                memcpy(fc.bag_id, c->bag_id, UUID_LEN);
                ring_push(&g_engine.trigger_ring, &fc);
            }
        }
    }

    atomic_fetch_add_explicit(&g_engine.master_sample_counter,
        frame_count, memory_order_relaxed);
}

int audio_init(void) {
    if (audio_is_running()) return 0;

    ma_backend backends[] = { ma_backend_pulseaudio, ma_backend_alsa };
    if (ma_context_init(backends, 2, NULL, &s_context) != MA_SUCCESS)
        return -1;

    s_device_config = ma_device_config_init(ma_device_type_playback);
    s_device_config.playback.format    = ma_format_f32;
    s_device_config.playback.channels  = 2;
    s_device_config.sampleRate         = SAMPLE_RATE;
    s_device_config.dataCallback       = audio_callback;
    s_device_config.periodSizeInFrames = 2048;
    s_device_config.periods            = 4;

    if (ma_device_init(&s_context, &s_device_config, &s_device) != MA_SUCCESS) {
        ma_context_uninit(&s_context);
        return -1;
    }

    /* Set flag before device_start so the main loop stops calling
       engine_process_triggers() before the audio callback takes over. */
    atomic_store_explicit(&s_running, true, memory_order_release);

    if (ma_device_start(&s_device) != MA_SUCCESS) {
        atomic_store_explicit(&s_running, false, memory_order_release);
        ma_device_uninit(&s_device);
        ma_context_uninit(&s_context);
        return -1;
    }

    printf("[audio] device: %s @ %u Hz\n",
        s_device.playback.name, s_device.sampleRate);
    return 0;
}

void audio_shutdown(void) {
    atomic_store_explicit(&s_running, false, memory_order_release);
    ma_device_uninit(&s_device);
    ma_context_uninit(&s_context);
}

static void *audio_retry_loop(void *arg) {
    (void)arg;
    while (!s_retry_stop) {
        for (int i = 0; i < 20 && !s_retry_stop; i++)
            usleep(100000); /* 20 × 100ms = 2s between attempts */
        if (s_retry_stop || audio_is_running()) continue;
        if (audio_init() == 0)
            printf("[audio] device recovered\n");
    }
    return NULL;
}

void audio_retry_start(void) {
    s_retry_stop = 0;
    pthread_create(&s_retry_thread, NULL, audio_retry_loop, NULL);
}

void audio_retry_stop(void) {
    s_retry_stop = 1;
    pthread_join(s_retry_thread, NULL);
}
