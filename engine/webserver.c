#include "webserver.h"
#include "engine.h"
#include "project.h"
#include "settings.h"
#include "http_client.h"
#include "timers.h"
#include "hid.h"
#include "../deps/mongoose.h"
#include "../deps/cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <pthread.h>
#include <unistd.h>

static struct mg_mgr s_mgr;
static char s_projects_dir[512];
static char s_audio_root[512];
static char s_web_root[512];
static char s_settings_path[640];
static pthread_mutex_t s_mg_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Build a JSON representation of the armed project (for status broadcast) */
static char *project_to_json(const Project *p) {
    if (!p) return strdup("{\"project\":null,\"go_cursor\":0}");
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "go_cursor", atomic_load(&g_engine.go_cursor));
    cJSON *proj = cJSON_AddObjectToObject(root, "project");
    cJSON_AddStringToObject(proj, "name", p->name);
    cJSON_AddNumberToObject(proj, "bt_latency_ms", p->bt_latency_ms);
    cJSON *bags = cJSON_AddArrayToObject(proj, "bags");
    for (int bi = 0; bi < p->bag_count; bi++) {
        const Bag *b = &p->bags[bi];
        cJSON *bj = cJSON_CreateObject();
        cJSON_AddStringToObject(bj, "id", b->id);
        cJSON_AddStringToObject(bj, "name", b->name);
        cJSON_AddStringToObject(bj, "number", b->number);
        cJSON_AddStringToObject(bj, "notes", b->notes);
        const char *ttypes[] = {"osc","gpio","timer","ui_now","none","hid"};
        cJSON_AddStringToObject(bj, "trigger_type", ttypes[b->trigger_type]);
        const char *cmodes[] = {"none","auto_continue","auto_follow"};
        cJSON_AddStringToObject(bj, "continue_mode", cmodes[b->continue_mode]);
        cJSON_AddStringToObject(bj, "osc_endpoint", b->osc_endpoint);
        cJSON_AddNumberToObject(bj, "gpio_pin", b->gpio_pin);
        cJSON_AddNumberToObject(bj, "hid_code", b->hid_code);
        cJSON_AddNumberToObject(bj, "timer_seconds", b->timer_seconds);
        cJSON *tricks = cJSON_AddArrayToObject(bj, "tricks");
        for (int ti = 0; ti < b->trick_count; ti++) {
            const Trick *t = &b->tricks[ti];
            cJSON *tj = cJSON_CreateObject();
            cJSON_AddStringToObject(tj, "id", t->id);
            cJSON_AddNumberToObject(tj, "t", t->t);
            switch (t->type) {
                case TRICK_PLAY_AUDIO:
                    cJSON_AddStringToObject(tj, "type", "play_audio");
                    cJSON_AddStringToObject(tj, "file", t->audio_file);
                    cJSON_AddNumberToObject(tj, "start_ts", t->audio_start_ts);
                    cJSON_AddNumberToObject(tj, "gain", t->gain);
                    cJSON_AddBoolToObject(tj,   "loop", t->loop);
                    break;
                case TRICK_SEND_OSC:
                    cJSON_AddStringToObject(tj, "type", "send_osc");
                    cJSON_AddStringToObject(tj, "osc_ip", t->osc_ip);
                    cJSON_AddNumberToObject(tj, "osc_port", t->osc_port);
                    cJSON_AddStringToObject(tj, "osc_endpoint", t->osc_endpoint);
                    cJSON_AddStringToObject(tj, "osc_value_type",
                        t->osc_value_type == OSC_FLOAT32 ? "float32" : "int32");
                    if (t->osc_value_type == OSC_FLOAT32)
                        cJSON_AddNumberToObject(tj, "value", t->osc_float32);
                    else
                        cJSON_AddNumberToObject(tj, "value", t->osc_int32);
                    break;
                case TRICK_PIXELBLAZE:
                    cJSON_AddStringToObject(tj, "type", "send_pixelblaze");
                    cJSON_AddStringToObject(tj, "pb_ip", t->pb_ip);
                    cJSON_AddStringToObject(tj, "pb_command", t->pb_command);
                    break;
                case TRICK_FADE:
                    cJSON_AddStringToObject(tj, "type", "fade");
                    cJSON_AddStringToObject(tj, "fade_bag_id", t->fade_bag_id);
                    cJSON_AddNumberToObject(tj, "fade_target_gain", t->fade_target_gain);
                    cJSON_AddNumberToObject(tj, "fade_duration", t->fade_duration);
                    cJSON_AddBoolToObject(tj,   "fade_stop_when_done", t->fade_stop_when_done);
                    break;
            }
            cJSON_AddItemToArray(tricks, tj);
        }
        cJSON_AddItemToArray(bags, bj);
    }
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return s;
}

/* Broadcast a string to all connected WS clients */
static void ws_broadcast(const char *msg) {
    struct mg_connection *c;
    for (c = s_mgr.conns; c != NULL; c = c->next) {
        if (c->is_websocket)
            mg_ws_send(c, msg, strlen(msg), WEBSOCKET_OP_TEXT);
    }
}

/* Handle an incoming WebSocket message (JSON op) */
static void handle_ws_message(struct mg_connection *c, struct mg_ws_message *wm) {
    char *body = strndup(wm->data.buf, wm->data.len);
    if (!body) return;

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return;

    cJSON *op_j = cJSON_GetObjectItemCaseSensitive(root, "op");
    if (!cJSON_IsString(op_j)) { cJSON_Delete(root); return; }
    const char *op = op_j->valuestring;

    if (strcmp(op, "list_projects") == 0) {
        char names[MAX_PROJECTS][256];
        int n = project_list(s_projects_dir, names, MAX_PROJECTS);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "ev", "project_list");
        cJSON *arr = cJSON_AddArrayToObject(resp, "files");
        for (int i = 0; i < n; i++)
            cJSON_AddItemToArray(arr, cJSON_CreateString(names[i]));
        char *s = cJSON_PrintUnformatted(resp);
        cJSON_Delete(resp);
        mg_ws_send(c, s, strlen(s), WEBSOCKET_OP_TEXT);
        free(s);

    } else if (strcmp(op, "load") == 0) {
        cJSON *name_j = cJSON_GetObjectItemCaseSensitive(root, "name");
        if (cJSON_IsString(name_j)) {
            char path[768];
            snprintf(path, sizeof(path), "%s/%s", s_projects_dir, name_j->valuestring);
            Project *p = project_load(path);
            if (p) {
                engine_arm_project(p);
                timers_reset();
                char *ps = project_to_json(g_engine.project);
                cJSON *resp = cJSON_CreateObject();
                cJSON_AddStringToObject(resp, "ev", "project_loaded");
                cJSON_AddRawToObject(resp, "data", ps ? ps : "null");
                char *rs = cJSON_PrintUnformatted(resp);
                cJSON_Delete(resp);
                free(ps);
                mg_ws_send(c, rs, strlen(rs), WEBSOCKET_OP_TEXT);
                free(rs);
            } else {
                mg_ws_send(c, "{\"ev\":\"error\",\"msg\":\"load failed\"}", 34, WEBSOCKET_OP_TEXT);
            }
        }

    } else if (strcmp(op, "save") == 0) {
        cJSON *proj_j = cJSON_GetObjectItemCaseSensitive(root, "project");
        cJSON *name_j = cJSON_GetObjectItemCaseSensitive(proj_j, "name");
        if (cJSON_IsString(name_j)) {
            /* Re-serialise to temp string, then parse into Project struct */
            char *json_str = cJSON_PrintUnformatted(proj_j);
            /* Write to a temp file then project_load for parsing */
            char tmppath[768];
            snprintf(tmppath, sizeof(tmppath), "/tmp/mcqlab_save_tmp.json");
            FILE *tf = fopen(tmppath, "w");
            if (tf) {
                fputs(json_str, tf);
                fclose(tf);
                Project *p = project_load(tmppath);
                if (p) {
                    char path[768];
                    snprintf(path, sizeof(path), "%s/%s.json", s_projects_dir, name_j->valuestring);
                    project_save(p, path);
                    engine_arm_project(p);  /* takes ownership */
                    timers_reset();
                    mg_ws_send(c, "{\"ev\":\"saved\"}", 14, WEBSOCKET_OP_TEXT);
                }
            }
            free(json_str);
        }

    } else if (strcmp(op, "fire_now") == 0) {
        cJSON *bid = cJSON_GetObjectItemCaseSensitive(root, "bag_id");
        if (cJSON_IsString(bid)) {
            if (!g_engine.project) {
                mg_ws_send(c, "{\"ev\":\"error\",\"msg\":\"Save the project first to arm it\"}", 54, WEBSOCKET_OP_TEXT);
            } else {
                RingCmd cmd = { .type = CMD_FIRE_BAG };
                snprintf(cmd.bag_id, UUID_LEN, "%s", bid->valuestring);
                ring_push(&g_engine.trigger_ring, &cmd);
            }
        }

    } else if (strcmp(op, "set_bt_latency") == 0) {
        cJSON *ms_j = cJSON_GetObjectItemCaseSensitive(root, "ms");
        if (cJSON_IsNumber(ms_j)) {
            RingCmd cmd = { .type = CMD_SET_BT_LATENCY };
            cmd.bt_latency_ms = (int)ms_j->valuedouble;
            ring_push(&g_engine.trigger_ring, &cmd);
            if (g_engine.project)
                g_engine.project->bt_latency_ms = cmd.bt_latency_ms;
        }

    } else if (strcmp(op, "get_project") == 0) {
        char *ps = project_to_json(g_engine.project);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "ev", "project_state");
        cJSON_AddRawToObject(resp, "data", ps ? ps : "null");
        char *rs = cJSON_PrintUnformatted(resp);
        cJSON_Delete(resp);
        free(ps);
        mg_ws_send(c, rs, strlen(rs), WEBSOCKET_OP_TEXT);
        free(rs);

    } else if (strcmp(op, "go") == 0) {
        if (!g_engine.project)
            mg_ws_send(c, "{\"ev\":\"error\",\"msg\":\"Save the project first to arm it\"}", 54, WEBSOCKET_OP_TEXT);
        else {
            RingCmd cmd = { .type = CMD_GO };
            ring_push(&g_engine.trigger_ring, &cmd);
        }

    } else if (strcmp(op, "go_to") == 0) {
        cJSON *pos_j = cJSON_GetObjectItemCaseSensitive(root, "pos");
        if (cJSON_IsNumber(pos_j) && g_engine.project) {
            RingCmd cmd = { .type = CMD_GO_TO };
            cmd.cursor_pos = (int)pos_j->valuedouble;
            ring_push(&g_engine.trigger_ring, &cmd);
        }

    } else if (strcmp(op, "pause_bag") == 0) {
        cJSON *bid = cJSON_GetObjectItemCaseSensitive(root, "bag_id");
        if (cJSON_IsString(bid)) {
            RingCmd cmd = { .type = CMD_PAUSE_BAG };
            snprintf(cmd.bag_id, sizeof(cmd.bag_id), "%s", bid->valuestring);
            ring_push(&g_engine.trigger_ring, &cmd);
        }

    } else if (strcmp(op, "resume_bag") == 0) {
        cJSON *bid = cJSON_GetObjectItemCaseSensitive(root, "bag_id");
        if (cJSON_IsString(bid)) {
            RingCmd cmd = { .type = CMD_RESUME_BAG };
            snprintf(cmd.bag_id, sizeof(cmd.bag_id), "%s", bid->valuestring);
            ring_push(&g_engine.trigger_ring, &cmd);
        }

    } else if (strcmp(op, "stop_all") == 0) {
        RingCmd cmd = { .type = CMD_STOP_ALL };
        ring_push(&g_engine.trigger_ring, &cmd);

    } else if (strcmp(op, "list_audio") == 0) {
        char names[256][256];
        int n = list_dir(s_audio_root, ".mp3,.wav,.ogg,.flac,.MP3,.WAV", names, 256);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "ev", "audio_list");
        cJSON *arr = cJSON_AddArrayToObject(resp, "files");
        for (int i = 0; i < n; i++)
            cJSON_AddItemToArray(arr, cJSON_CreateString(names[i]));
        char *s = cJSON_PrintUnformatted(resp);
        cJSON_Delete(resp);
        mg_ws_send(c, s, strlen(s), WEBSOCKET_OP_TEXT);
        free(s);

    } else if (strcmp(op, "get_settings") == 0) {
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "ev", "settings");
        cJSON *d = cJSON_AddObjectToObject(resp, "data");
        cJSON_AddStringToObject(d, "client_ssid",       g_settings.client_ssid);
        cJSON_AddStringToObject(d, "client_passphrase", g_settings.client_passphrase);
        cJSON *pbs = cJSON_AddArrayToObject(d, "pixelblazes");
        for (int i = 0; i < g_settings.pixelblaze_count; i++)
            cJSON_AddItemToArray(pbs, cJSON_CreateString(g_settings.pixelblazes[i]));
        cJSON *chrs = cJSON_AddArrayToObject(d, "chromatiks");
        for (int i = 0; i < g_settings.chromatik_count; i++)
            cJSON_AddItemToArray(chrs, cJSON_CreateString(g_settings.chromatiks[i]));
        char *s = cJSON_PrintUnformatted(resp);
        cJSON_Delete(resp);
        mg_ws_send(c, s, strlen(s), WEBSOCKET_OP_TEXT);
        free(s);

    } else if (strcmp(op, "save_settings") == 0) {
        cJSON *d = cJSON_GetObjectItemCaseSensitive(root, "data");
        if (d) {
            cJSON *j;
            if ((j = cJSON_GetObjectItem(d, "client_ssid")) && cJSON_IsString(j))
                snprintf(g_settings.client_ssid, sizeof(g_settings.client_ssid), "%s", j->valuestring);
            if ((j = cJSON_GetObjectItem(d, "client_passphrase")) && cJSON_IsString(j))
                snprintf(g_settings.client_passphrase, sizeof(g_settings.client_passphrase), "%s", j->valuestring);

            cJSON *arr;
            if ((arr = cJSON_GetObjectItem(d, "pixelblazes")) && cJSON_IsArray(arr)) {
                g_settings.pixelblaze_count = 0;
                cJSON *item;
                cJSON_ArrayForEach(item, arr) {
                    if (cJSON_IsString(item) && g_settings.pixelblaze_count < SETTINGS_MAX_DEVICES)
                        snprintf(g_settings.pixelblazes[g_settings.pixelblaze_count++],
                                 64, "%s", item->valuestring);
                }
            }
            if ((arr = cJSON_GetObjectItem(d, "chromatiks")) && cJSON_IsArray(arr)) {
                g_settings.chromatik_count = 0;
                cJSON *item;
                cJSON_ArrayForEach(item, arr) {
                    if (cJSON_IsString(item) && g_settings.chromatik_count < SETTINGS_MAX_DEVICES)
                        snprintf(g_settings.chromatiks[g_settings.chromatik_count++],
                                 64, "%s", item->valuestring);
                }
            }
            settings_save(s_settings_path);
            /* Pi-only WiFi AP management — absent on desktop builds, so this
               is a clean no-op there instead of a silently-swallowed sudo
               failure on every settings save. */
            if (access("/opt/mcqlab/apply-ap.sh", X_OK) == 0)
                system("sudo /opt/mcqlab/apply-ap.sh 2>/dev/null &");
        }
        mg_ws_send(c, "{\"ev\":\"settings_saved\"}", 23, WEBSOCKET_OP_TEXT);

    } else if (strcmp(op, "hid_learn_start") == 0) {
        cJSON *bid = cJSON_GetObjectItemCaseSensitive(root, "bag_id");
        if (cJSON_IsString(bid))
            hid_start_learn(bid->valuestring);

    } else if (strcmp(op, "pb_list_patterns") == 0) {
        cJSON *ip_j = cJSON_GetObjectItemCaseSensitive(root, "ip");
        if (cJSON_IsString(ip_j)) {
            char body[8192];
            int n = http_get(ip_j->valuestring, 80, "/patterns", body, sizeof(body));
            cJSON *resp = cJSON_CreateObject();
            cJSON_AddStringToObject(resp, "ev", "pb_patterns");
            cJSON_AddStringToObject(resp, "ip", ip_j->valuestring);
            if (n > 0) {
                cJSON *parsed = cJSON_Parse(body);
                cJSON_AddItemToObject(resp, "patterns", parsed ? parsed : cJSON_CreateArray());
            } else {
                cJSON_AddItemToObject(resp, "patterns", cJSON_CreateArray());
            }
            char *s = cJSON_PrintUnformatted(resp);
            cJSON_Delete(resp);
            mg_ws_send(c, s, strlen(s), WEBSOCKET_OP_TEXT);
            free(s);
        }
    }

    cJSON_Delete(root);
}

static bool host_is_known(struct mg_str *h) {
    if (!h || h->len == 0) return true;
    /* Any IP address (host starts with a digit) is always served directly */
    if (h->len > 0 && h->buf[0] >= '0' && h->buf[0] <= '9') return true;
    return (h->len >=  9 && memcmp(h->buf, "localhost",     9) == 0) ||
           (h->len >= 12 && memcmp(h->buf, "mcqlab.local", 12) == 0) ||
           (h->len >=  6 && memcmp(h->buf, "mcqlab",        6) == 0);
}

static void event_handler(struct mg_connection *c, int ev, void *ev_data) {
    if (ev == MG_EV_HTTP_MSG) {
        struct mg_http_message *hm = (struct mg_http_message *)ev_data;
        if (mg_match(hm->uri, mg_str("/ws"), NULL)) {
            mg_ws_upgrade(c, hm, NULL);
        } else {
            /* Captive portal: devices connecting via AP hit unknown hostnames
               (captive.apple.com, connectivitycheck.gstatic.com, etc.) —
               redirect them to the app so the OS portal dialog opens. */
            struct mg_str *host = mg_http_get_header(hm, "Host");
            if (!host_is_known(host)) {
                mg_http_reply(c, 302, "Location: http://192.168.4.1/\r\n", "");
                return;
            }
            struct mg_http_serve_opts opts = { .root_dir = s_web_root };
            mg_http_serve_dir(c, hm, &opts);
        }
    } else if (ev == MG_EV_WS_MSG) {
        handle_ws_message(c, (struct mg_ws_message *)ev_data);
    }
}

int webserver_start(const char *addr, const char *projects_dir,
                    const char *audio_root, const char *web_root) {
    snprintf(s_projects_dir,  sizeof(s_projects_dir),  "%s", projects_dir);
    snprintf(s_audio_root,    sizeof(s_audio_root),    "%s", audio_root);
    snprintf(s_web_root,      sizeof(s_web_root),      "%s", web_root);
    snprintf(s_settings_path, sizeof(s_settings_path), "%s/settings.json", projects_dir);

    mg_mgr_init(&s_mgr);
    if (!mg_http_listen(&s_mgr, addr, event_handler, NULL)) {
        fprintf(stderr, "[web] cannot bind %s\n", addr);
        return -1;
    }
    printf("[web] listening on %s\n", addr);
    return 0;
}

void webserver_stop(void) {
    mg_mgr_free(&s_mgr);
}

void webserver_poll(void) {
    /* Drain notify ring and broadcast to WS clients */
    RingCmd cmd;
    while (ring_pop(&g_engine.notify_ring, &cmd)) {
        if (cmd.type == CMD_FIRE_NOW_WS) {
            char msg[128];
            snprintf(msg, sizeof(msg), "{\"ev\":\"trick_fired\",\"id\":\"%s\"}", cmd.trick_id);
            ws_broadcast(msg);
        } else if (cmd.type == CMD_CURSOR_CHANGED) {
            char msg[64];
            snprintf(msg, sizeof(msg), "{\"ev\":\"cursor\",\"pos\":%d}", cmd.cursor_pos);
            ws_broadcast(msg);
        } else if (cmd.type == CMD_HID_LEARNED) {
            char msg[96];
            snprintf(msg, sizeof(msg), "{\"ev\":\"hid_learned\",\"bag_id\":\"%s\",\"code\":%d}",
                     cmd.hid_learned.bag_id, cmd.hid_learned.code);
            ws_broadcast(msg);
        }
    }

    /* Periodic status broadcast every ~1s (driven by poll interval) */
    static int tick = 0;
    if (++tick >= 100) {  /* 100 * 10ms = 1s */
        tick = 0;
        char *ps = project_to_json(g_engine.project);
        if (ps) {
            cJSON *resp = cJSON_CreateObject();
            cJSON_AddStringToObject(resp, "ev", "status");
            cJSON_AddRawToObject(resp, "data", ps); /* includes go_cursor */
            char *s = cJSON_PrintUnformatted(resp);
            cJSON_Delete(resp);
            free(ps);
            ws_broadcast(s);
            free(s);
        }
    }

    mg_mgr_poll(&s_mgr, 10);
}
