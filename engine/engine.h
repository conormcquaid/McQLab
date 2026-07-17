#pragma once
#include <stdint.h>
#include <stdatomic.h>
#include <stdbool.h>
#include "project.h"
#include "ring.h"

#define MAX_ACTIVE_CUES 256
#define SAMPLE_RATE     44100

typedef enum {
    CUE_AUDIO     = 0,
    CUE_OSC       = 1,
    CUE_PIXELBLAZE= 2,
    CUE_FADE      = 3,
} CueKind;

typedef struct {
    CueKind  kind;
    char     trick_id[UUID_LEN];
    char     bag_id[UUID_LEN];    /* which bag spawned this cue */
    ContinueMode continue_mode;   /* copy from bag, for auto-follow detection */
    uint32_t target_sample;       /* when to fire (in master_sample_counter space) */

    /* CUE_AUDIO */
    _Atomic bool  is_ready;     /* lookahead thread sets true when PCM loaded */
    _Atomic bool  is_playing;
    _Atomic bool  is_finished;
    float        *audio_buffer; /* raw float32 PCM; NULL until is_ready */
    uint32_t      total_samples;
    uint32_t      playhead;
    char          audio_filename[256]; /* relative filename for lookahead */
    float         gain;              /* current playback volume; default 1.0 */
    bool          loop;              /* restart at audio_start_frames when done */
    uint32_t      audio_start_frames;/* loop restart point (from trick->audio_start_ts) */
    bool          is_paused;
    bool          is_fading;
    float         fade_start_gain;
    float         fade_target_gain;
    uint32_t      fade_start_sample;
    uint32_t      fade_end_sample;
    bool          fade_stop_when_done;

    /* CUE_OSC */
    char     osc_ip[64];
    uint16_t osc_port;
    char     osc_endpoint[128];
    OscValueType osc_value_type;
    union { int32_t osc_int32; float osc_float32; };

    /* CUE_PIXELBLAZE */
    char pb_ip[64];
    char pb_command[512];

    /* CUE_FADE */
    char     fade_target_bag_id[UUID_LEN];
    uint32_t fade_duration_samples;
    /* fade_target_gain and fade_stop_when_done are shared with CUE_AUDIO fade state */
} ActiveCue;

typedef struct {
    ActiveCue         cues[MAX_ACTIVE_CUES];
    _Atomic uint32_t      master_sample_counter;

    /* Armed project (written by web thread, read by engine + lookahead) */
    Project          *project;   /* heap-alloc, swapped atomically via mutex */
    _Atomic int       bt_latency_samples; /* compensated latency */
    _Atomic int       go_cursor;          /* index of next bag to fire on GO */

    /* Ring from all trigger threads → engine */
    Ring              trigger_ring;

    /* Ring from engine → web/WS notification thread */
    Ring              notify_ring;

    /* Ring from engine → network worker thread (OSC + Pixelblaze sends) */
    Ring              net_ring;
} EngineState;

extern EngineState g_engine;

void engine_init(void);
void engine_arm_project(Project *p); /* takes ownership */
void engine_fire_bag(const char *bag_id);
void engine_stop_all(void);
void engine_go(void);                     /* fire next bag(s), advance cursor */
void engine_go_to(int pos);              /* jump cursor then fire */
void engine_pause_bag(const char *bag_id);
void engine_resume_bag(const char *bag_id);
void engine_process_triggers(void); /* called from audio callback */
