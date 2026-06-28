#include "pixelblaze.h"
#include "../deps/mongoose.h"
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#define PB_PORT 81

typedef struct {
    bool done;
    bool sent;
    const char *cmd;
} PbCtx;

static void pb_handler(struct mg_connection *c, int ev, void *ev_data) {
    PbCtx *ctx = (PbCtx *)c->fn_data;
    if (ev == MG_EV_WS_OPEN) {
        mg_ws_send(c, ctx->cmd, strlen(ctx->cmd), WEBSOCKET_OP_TEXT);
        ctx->sent = true;
    } else if (ev == MG_EV_WS_MSG) {
        ctx->done = true;
    } else if (ev == MG_EV_ERROR || ev == MG_EV_CLOSE) {
        ctx->done = true;
    } else if (ev == MG_EV_POLL && ctx->sent) {
        /* Give 500ms then close */
        ctx->done = true;
    }
}

void pixelblaze_send(const char *ip, const char *json_cmd) {
    char url[128];
    snprintf(url, sizeof(url), "ws://%s:%d/", ip, PB_PORT);

    struct mg_mgr mgr;
    mg_mgr_init(&mgr);

    PbCtx ctx = { .done = false, .sent = false, .cmd = json_cmd };
    mg_ws_connect(&mgr, url, pb_handler, &ctx, NULL);

    /* Poll until done or 1 second timeout */
    for (int i = 0; i < 100 && !ctx.done; i++) {
        mg_mgr_poll(&mgr, 10);
    }
    mg_mgr_free(&mgr);
}
