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
    CMD_FIRE_NOW_WS,    /* notify WS clients of a trick firing */
} CmdType;

typedef struct {
    CmdType type;
    union {
        char bag_id[37];          /* CMD_FIRE_BAG: UUID string */
        char project_path[256];   /* CMD_LOAD_PROJECT */
        int  bt_latency_ms;       /* CMD_SET_BT_LATENCY */
        char trick_id[37];        /* CMD_FIRE_NOW_WS */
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
