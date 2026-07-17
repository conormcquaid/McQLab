#include "engine.h"
#include "lookahead.h"
#include "osc.h"
#include <string.h>
#include <stdio.h>
#include <pthread.h>

EngineState g_engine;

static pthread_mutex_t s_project_mutex = PTHREAD_MUTEX_INITIALIZER;

void engine_init(void) {
    memset(&g_engine, 0, sizeof(g_engine));
    atomic_store(&g_engine.master_sample_counter, 0);
    atomic_store(&g_engine.bt_latency_samples, 150 * SAMPLE_RATE / 1000);
    atomic_store(&g_engine.go_cursor, 0);
    ring_init(&g_engine.trigger_ring);
    ring_init(&g_engine.notify_ring);
    ring_init(&g_engine.net_ring);
    for (int i = 0; i < MAX_ACTIVE_CUES; i++)
        atomic_store(&g_engine.cues[i].is_finished, true);
}

void engine_arm_project(Project *p) {
    pthread_mutex_lock(&s_project_mutex);
    Project *old = g_engine.project;
    g_engine.project = p;
    atomic_store(&g_engine.bt_latency_samples,
        p->bt_latency_ms * SAMPLE_RATE / 1000);
    /* clear all active cues */
    for (int i = 0; i < MAX_ACTIVE_CUES; i++) {
        atomic_store(&g_engine.cues[i].is_finished, true);
    }
    pthread_mutex_unlock(&s_project_mutex);
    if (old) project_free(old);
    atomic_store(&g_engine.go_cursor, 0);
}

void engine_stop_all(void) {
    for (int i = 0; i < MAX_ACTIVE_CUES; i++) {
        atomic_store(&g_engine.cues[i].is_finished, true);
    }
}

/* Find a free cue slot; called from audio callback or trigger handler. */
static ActiveCue *alloc_cue(void) {
    for (int i = 0; i < MAX_ACTIVE_CUES; i++) {
        ActiveCue *c = &g_engine.cues[i];
        if (atomic_load_explicit(&c->is_finished, memory_order_relaxed) &&
            !atomic_load_explicit(&c->is_playing, memory_order_relaxed) &&
            !atomic_load_explicit(&c->is_ready, memory_order_relaxed)) {
            return c;
        }
    }
    return NULL;
}

static void schedule_bag(const Bag *bag) {
    uint32_t now   = atomic_load(&g_engine.master_sample_counter);
    int      bt_off = atomic_load(&g_engine.bt_latency_samples);

    for (int ti = 0; ti < bag->trick_count; ti++) {
        const Trick *trick = &bag->tricks[ti];
        ActiveCue   *cue   = alloc_cue();
        if (!cue) {
            fprintf(stderr, "[engine] no free cue slot\n");
            continue;
        }

        memset(cue, 0, sizeof(*cue));
        memcpy(cue->trick_id, trick->id, UUID_LEN);
        memcpy(cue->bag_id,   bag->id,   UUID_LEN);
        cue->continue_mode = bag->continue_mode;

        /* delay samples, minus BT compensation */
        int32_t delay = (int32_t)(trick->t * SAMPLE_RATE) - bt_off;
        cue->target_sample = now + (uint32_t)(delay > 0 ? delay : 0);

        if (trick->type == TRICK_PLAY_AUDIO) {
            cue->kind               = CUE_AUDIO;
            cue->gain               = trick->gain > 0.0f ? trick->gain : 1.0f;
            cue->loop               = trick->loop;
            cue->audio_start_frames = (uint32_t)(trick->audio_start_ts * SAMPLE_RATE);
            cue->playhead           = cue->audio_start_frames;
            atomic_store(&cue->is_finished, false);
            atomic_store(&cue->is_ready,    false);
            atomic_store(&cue->is_playing,  false);
            snprintf(cue->audio_filename, sizeof(cue->audio_filename),
                     "%s", trick->audio_file);
            lookahead_notify();

        } else if (trick->type == TRICK_SEND_OSC) {
            cue->kind = CUE_OSC;
            snprintf(cue->osc_ip,       sizeof(cue->osc_ip),       "%s", trick->osc_ip);
            cue->osc_port = trick->osc_port;
            snprintf(cue->osc_endpoint, sizeof(cue->osc_endpoint), "%s", trick->osc_endpoint);
            cue->osc_value_type = trick->osc_value_type;
            if (trick->osc_value_type == OSC_FLOAT32) cue->osc_float32 = trick->osc_float32;
            else                                       cue->osc_int32   = trick->osc_int32;
            atomic_store(&cue->is_finished, false);
            atomic_store(&cue->is_ready,    true);

        } else if (trick->type == TRICK_PIXELBLAZE) {
            cue->kind = CUE_PIXELBLAZE;
            snprintf(cue->pb_ip,      sizeof(cue->pb_ip),      "%s", trick->pb_ip);
            snprintf(cue->pb_command, sizeof(cue->pb_command), "%s", trick->pb_command);
            atomic_store(&cue->is_finished, false);
            atomic_store(&cue->is_ready,    true);

        } else if (trick->type == TRICK_FADE) {
            cue->kind                  = CUE_FADE;
            cue->fade_target_gain      = trick->fade_target_gain;
            cue->fade_duration_samples = (uint32_t)(trick->fade_duration * SAMPLE_RATE);
            cue->fade_stop_when_done   = trick->fade_stop_when_done;
            memcpy(cue->fade_target_bag_id, trick->fade_bag_id, UUID_LEN);
            atomic_store(&cue->is_finished, false);
            atomic_store(&cue->is_ready,    true);
        }
    }
}

/* ---- Go / cursor ---- */

static void broadcast_cursor(int pos) {
    RingCmd nc = { .type = CMD_CURSOR_CHANGED };
    nc.cursor_pos = pos;
    ring_push(&g_engine.notify_ring, &nc);
}

/* Must be called with s_project_mutex held. */
static void do_go(void) {
    Project *p = g_engine.project;
    if (!p || p->bag_count == 0) return;

    int cursor = atomic_load(&g_engine.go_cursor);
    if (cursor < 0 || cursor >= p->bag_count) cursor = 0;

    /* Fire the auto-continue chain starting at cursor */
    while (cursor < p->bag_count) {
        const Bag *bag = &p->bags[cursor];
        schedule_bag(bag);
        cursor++;
        if (bag->continue_mode != CONTINUE_AUTO_CONTINUE) break;
    }
    if (cursor >= p->bag_count) cursor = 0;

    atomic_store(&g_engine.go_cursor, cursor);
    broadcast_cursor(cursor);
}

void engine_go(void) {
    pthread_mutex_lock(&s_project_mutex);
    do_go();
    pthread_mutex_unlock(&s_project_mutex);
}

void engine_go_to(int pos) {
    pthread_mutex_lock(&s_project_mutex);
    Project *p = g_engine.project;
    if (p && pos >= 0 && pos < p->bag_count)
        atomic_store(&g_engine.go_cursor, pos);
    do_go();
    pthread_mutex_unlock(&s_project_mutex);
}

void engine_pause_bag(const char *bag_id) {
    for (int i = 0; i < MAX_ACTIVE_CUES; i++) {
        ActiveCue *c = &g_engine.cues[i];
        if (atomic_load_explicit(&c->is_finished, memory_order_relaxed)) continue;
        if (c->kind == CUE_AUDIO && memcmp(c->bag_id, bag_id, UUID_LEN) == 0)
            c->is_paused = true;
    }
}

void engine_resume_bag(const char *bag_id) {
    for (int i = 0; i < MAX_ACTIVE_CUES; i++) {
        ActiveCue *c = &g_engine.cues[i];
        if (atomic_load_explicit(&c->is_finished, memory_order_relaxed)) continue;
        if (c->kind == CUE_AUDIO && memcmp(c->bag_id, bag_id, UUID_LEN) == 0)
            c->is_paused = false;
    }
}

void engine_fire_bag(const char *bag_id) {
    pthread_mutex_lock(&s_project_mutex);
    Project *p = g_engine.project;
    if (!p) { pthread_mutex_unlock(&s_project_mutex); return; }
    for (int i = 0; i < p->bag_count; i++) {
        if (strcmp(p->bags[i].id, bag_id) == 0) {
            schedule_bag(&p->bags[i]);
            break;
        }
    }
    pthread_mutex_unlock(&s_project_mutex);
}

/* Called at the top of every audio callback to drain trigger ring. */
void engine_process_triggers(void) {
    RingCmd cmd;
    while (ring_pop(&g_engine.trigger_ring, &cmd)) {
        switch (cmd.type) {
            case CMD_FIRE_BAG:
                engine_fire_bag(cmd.bag_id);
                break;
            case CMD_STOP_ALL:
                engine_stop_all();
                break;
            case CMD_LOAD_PROJECT: {
                Project *p = project_load(cmd.project_path);
                if (p) engine_arm_project(p);
                break;
            }
            case CMD_SET_BT_LATENCY:
                atomic_store(&g_engine.bt_latency_samples,
                    cmd.bt_latency_ms * SAMPLE_RATE / 1000);
                break;
            case CMD_GO:
                engine_go();
                break;
            case CMD_GO_TO:
                engine_go_to(cmd.cursor_pos);
                break;
            case CMD_PAUSE_BAG:
                engine_pause_bag(cmd.bag_id);
                break;
            case CMD_RESUME_BAG:
                engine_resume_bag(cmd.bag_id);
                break;
            case CMD_AUTO_FOLLOW:
                engine_go();
                break;
            default: break;
        }
    }
}
