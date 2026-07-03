#define MINIAUDIO_IMPLEMENTATION
#include "../deps/miniaudio.h"
#include "audio.h"
#include "engine.h"
#include "osc.h"
#include "pixelblaze.h"
#include <string.h>
#include <stdio.h>
#include <pthread.h>
#include <sched.h>

static ma_context       s_context;
static ma_device        s_device;
static ma_device_config s_device_config;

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

    uint64_t block_start = atomic_load_explicit(
        &g_engine.master_sample_counter, memory_order_relaxed);
    uint64_t block_end   = block_start + frame_count;

    for (int i = 0; i < MAX_ACTIVE_CUES; i++) {
        ActiveCue *c = &g_engine.cues[i];
        if (atomic_load_explicit(&c->is_finished, memory_order_relaxed)) continue;

        bool ready   = atomic_load_explicit(&c->is_ready,   memory_order_acquire);
        bool playing = atomic_load_explicit(&c->is_playing,  memory_order_relaxed);

        /* Check if this cue should start in this block */
        if (!playing && c->target_sample >= block_start && c->target_sample < block_end) {
            if (!ready) {
                /* Lookahead missed the window — drop */
                fprintf(stderr, "[audio] underrun on cue %s\n", c->trick_id);
                atomic_store(&c->is_finished, true);
                continue;
            }
            atomic_store_explicit(&c->is_playing, true, memory_order_relaxed);

            if (c->kind == CUE_OSC) {
                osc_send(c->osc_ip, c->osc_port, c->osc_endpoint,
                         c->osc_value_type, c->osc_float32, c->osc_int32);
                atomic_store(&c->is_finished, true);
                /* notify web layer */
                RingCmd nc = { .type = CMD_FIRE_NOW_WS };
                memcpy(nc.trick_id, c->trick_id, UUID_LEN);
                ring_push(&g_engine.notify_ring, &nc);
                continue;
            } else if (c->kind == CUE_PIXELBLAZE) {
                pixelblaze_send(c->pb_ip, c->pb_command);
                atomic_store(&c->is_finished, true);
                RingCmd nc = { .type = CMD_FIRE_NOW_WS };
                memcpy(nc.trick_id, c->trick_id, UUID_LEN);
                ring_push(&g_engine.notify_ring, &nc);
                continue;
            }
            /* CUE_AUDIO: fall through to mix loop */
        }

        if (c->kind != CUE_AUDIO) continue;
        if (!atomic_load_explicit(&c->is_playing, memory_order_relaxed)) continue;
        if (!ready) continue;

        /* Mix audio into stereo output buffer (duplicate mono to both channels) */
        for (uint32_t s = 0; s < frame_count; s++) {
            uint64_t global = block_start + s;
            if (global < c->target_sample) continue;
            if (c->playhead >= c->total_samples) {
                atomic_store(&c->is_playing,  false);
                atomic_store(&c->is_finished, true);
                RingCmd nc = { .type = CMD_FIRE_NOW_WS };
                memcpy(nc.trick_id, c->trick_id, UUID_LEN);
                ring_push(&g_engine.notify_ring, &nc);
                break;
            }
            float sample = c->audio_buffer[c->playhead++];
            out[s * 2]     += sample;
            out[s * 2 + 1] += sample;
            /* Soft clip */
            if (out[s*2]   >  1.0f) out[s*2]   =  1.0f;
            if (out[s*2]   < -1.0f) out[s*2]   = -1.0f;
            if (out[s*2+1] >  1.0f) out[s*2+1] =  1.0f;
            if (out[s*2+1] < -1.0f) out[s*2+1] = -1.0f;
        }
    }

    atomic_fetch_add_explicit(&g_engine.master_sample_counter,
        frame_count, memory_order_relaxed);
}

int audio_init(void) {
    /* Prefer PulseAudio so BT A2DP sinks are visible; fall back to ALSA. */
    ma_backend backends[] = { ma_backend_pulseaudio, ma_backend_alsa };
    if (ma_context_init(backends, 2, NULL, &s_context) != MA_SUCCESS) {
        fprintf(stderr, "[audio] failed to init audio context\n");
        return -1;
    }

    s_device_config = ma_device_config_init(ma_device_type_playback);
    s_device_config.playback.format    = ma_format_f32;
    s_device_config.playback.channels  = 2;   /* A2DP is stereo */
    s_device_config.sampleRate         = SAMPLE_RATE;
    s_device_config.dataCallback       = audio_callback;
    s_device_config.periodSizeInFrames = 2048;  /* 42ms — reduces PulseAudio wakeups ~8x vs 256 */
    s_device_config.periods            = 4;     /* buffer 4 periods ahead for BT latency headroom */

    if (ma_device_init(&s_context, &s_device_config, &s_device) != MA_SUCCESS) {
        fprintf(stderr, "[audio] failed to open audio device\n");
        ma_context_uninit(&s_context);
        return -1;
    }

    if (ma_device_start(&s_device) != MA_SUCCESS) {
        fprintf(stderr, "[audio] failed to start audio device\n");
        ma_device_uninit(&s_device);
        ma_context_uninit(&s_context);
        return -1;
    }

    printf("[audio] device: %s @ %u Hz\n",
        s_device.playback.name, s_device.sampleRate);
    return 0;
}

void audio_shutdown(void) {
    ma_device_uninit(&s_device);
    ma_context_uninit(&s_context);
}
