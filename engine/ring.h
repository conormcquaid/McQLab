#pragma once
#include <stdint.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>

/* Lock-free single-producer single-consumer ring buffer.
 * SIZE must be a power of two. */
#define RING_SIZE 256

typedef enum {
    CMD_FIRE_BAG = 1,
    CMD_LOAD_PROJECT,
    CMD_STOP_ALL,
    CMD_SET_BT_LATENCY,
    CMD_FIRE_NOW_WS,        /* notify WS clients of a trick firing */
    CMD_SEND_OSC,           /* network thread: send OSC UDP packet */
    CMD_SEND_PIXELBLAZE,    /* network thread: send Pixelblaze WS command */
    CMD_GO,                 /* fire next bag(s) and advance go_cursor */
    CMD_GO_TO,              /* set go_cursor to cursor_pos then fire */
    CMD_PAUSE_BAG,          /* pause all active cues for bag_id */
    CMD_RESUME_BAG,         /* resume paused cues for bag_id */
    CMD_AUTO_FOLLOW,        /* bag finished — fire next bag if auto_follow */
    CMD_CURSOR_CHANGED,     /* notify_ring: broadcast new cursor position */
    CMD_HID_LEARNED,        /* notify_ring: HID "learn" capture completed */
} CmdType;

typedef struct {
    CmdType type;
    union {
        char bag_id[37];          /* CMD_FIRE_BAG, CMD_PAUSE_BAG, CMD_RESUME_BAG, CMD_AUTO_FOLLOW */
        char project_path[256];   /* CMD_LOAD_PROJECT */
        int  bt_latency_ms;       /* CMD_SET_BT_LATENCY */
        int  cursor_pos;          /* CMD_GO_TO, CMD_CURSOR_CHANGED */
        char trick_id[37];        /* CMD_FIRE_NOW_WS */
        struct {                  /* CMD_SEND_OSC */
            char     ip[64];
            uint16_t port;
            char     endpoint[128];
            int      vtype;       /* OscValueType cast to int */
            int32_t  ival;
            float    fval;
            char     trick_id[37];
        } net_osc;
        struct {                  /* CMD_SEND_PIXELBLAZE */
            char ip[64];
            char command[512];
            char trick_id[37];
        } net_pb;
        struct {                  /* CMD_HID_LEARNED */
            char bag_id[37];
            int  code;
        } hid_learned;
    };
} RingCmd;

typedef struct {
    RingCmd   buf[RING_SIZE];
    atomic_uint head; /* producer writes here */
    atomic_uint tail; /* consumer reads here  */
} Ring;

static inline void ring_init(Ring *r) {
    atomic_store(&r->head, 0);
    atomic_store(&r->tail, 0);
}

/* Returns false if full (drops command). */
static inline bool ring_push(Ring *r, const RingCmd *cmd) {
    unsigned head = atomic_load_explicit(&r->head, memory_order_relaxed);
    unsigned next = (head + 1) & (RING_SIZE - 1);
    if (next == atomic_load_explicit(&r->tail, memory_order_acquire))
        return false; /* full */
    memcpy(&r->buf[head], cmd, sizeof(*cmd));
    atomic_store_explicit(&r->head, next, memory_order_release);
    return true;
}

/* Returns false if empty. */
static inline bool ring_pop(Ring *r, RingCmd *out) {
    unsigned tail = atomic_load_explicit(&r->tail, memory_order_relaxed);
    if (tail == atomic_load_explicit(&r->head, memory_order_acquire))
        return false; /* empty */
    memcpy(out, &r->buf[tail], sizeof(*out));
    atomic_store_explicit(&r->tail, (tail + 1) & (RING_SIZE - 1), memory_order_release);
    return true;
}
