#pragma once
#include <stdint.h>
#include <stdbool.h>

#define MAX_BAGS   64
#define MAX_TRICKS 32
#define MAX_PROJECTS 128
#define UUID_LEN 37

typedef enum {
    TRIGGER_OSC   = 0,
    TRIGGER_GPIO  = 1,
    TRIGGER_TIMER = 2,
    TRIGGER_UI    = 3,
    TRIGGER_NONE  = 4,
    TRIGGER_HID   = 5,
} TriggerType;

typedef enum {
    TRICK_PLAY_AUDIO   = 0,
    TRICK_SEND_OSC     = 1,
    TRICK_PIXELBLAZE   = 2,
    TRICK_FADE         = 3,
} TrickType;

typedef enum {
    CONTINUE_NONE          = 0,
    CONTINUE_AUTO_CONTINUE = 1,
    CONTINUE_AUTO_FOLLOW   = 2,
} ContinueMode;

typedef enum {
    OSC_INT32   = 0,
    OSC_FLOAT32 = 1,
} OscValueType;

typedef struct {
    char      id[UUID_LEN];
    TrickType type;
    float     t;            /* delay in seconds from bag trigger; 0 = immediate */

    /* TRICK_PLAY_AUDIO */
    char  audio_file[256];  /* filename relative to audio root */
    float audio_start_ts;   /* start offset in seconds */
    float gain;             /* playback volume: 0.0–2.0, default 1.0 */
    bool  loop;             /* loop when playhead reaches end */

    /* TRICK_SEND_OSC */
    char         osc_ip[64];
    uint16_t     osc_port;
    char         osc_endpoint[128];
    OscValueType osc_value_type;
    union {
        int32_t  osc_int32;
        float    osc_float32;
    };

    /* TRICK_PIXELBLAZE */
    char pb_ip[64];
    char pb_command[512];   /* raw JSON command string */

    /* TRICK_FADE */
    char  fade_bag_id[UUID_LEN]; /* target bag whose audio to fade */
    float fade_target_gain;      /* gain to ramp to */
    float fade_duration;         /* seconds */
    bool  fade_stop_when_done;   /* mark target audio finished when fade completes */
} Trick;

typedef struct {
    char        id[UUID_LEN];
    char        name[128];
    char        number[16];   /* cue number label, e.g. "1", "1.5" */
    char        notes[256];   /* operator notes */
    TriggerType trigger_type;
    ContinueMode continue_mode;

    /* TRIGGER_OSC */
    char     osc_endpoint[128];

    /* TRIGGER_GPIO */
    int      gpio_pin;

    /* TRIGGER_HID — Linux evdev keycode (e.g. KEY_A, BTN_TRIGGER) from a
     * USB HID button/switch device; see engine/hid.c */
    int      hid_code;

    /* TRIGGER_TIMER */
    float    timer_seconds;

    int      trick_count;
    Trick    tricks[MAX_TRICKS];
} Bag;

typedef struct {
    char  name[128];
    int   bt_latency_ms;  /* Bluetooth output latency to compensate */
    int   bag_count;
    Bag   bags[MAX_BAGS];
} Project;

/* project.c API */
Project *project_new(void);
void     project_free(Project *p);
Project *project_load(const char *path);
int      project_save(const Project *p, const char *path);

/* list .json project files in dir */
int      project_list(const char *dir, char names[][256], int max);

/* list all files in dir matching any of the given extensions (e.g. ".mp3,.wav,.ogg,.flac").
 * Pass NULL for ext to return all files. Returns count. */
int      list_dir(const char *dir, const char *exts, char names[][256], int max);

void     project_gen_uuid(char out[UUID_LEN]);
