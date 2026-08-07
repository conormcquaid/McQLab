#include "project.h"
#include "../deps/cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>

/* ---- UUID ---- */
void project_gen_uuid(char out[UUID_LEN]) {
    /* Simple time+random based UUID v4 approximation */
    srand((unsigned)time(NULL) ^ (unsigned)(uintptr_t)out);
    snprintf(out, UUID_LEN,
        "%04x%04x-%04x-4%03x-%04x-%04x%04x%04x",
        rand()&0xffff, rand()&0xffff,
        rand()&0xffff,
        rand()&0x0fff,
        (rand()&0x3fff)|0x8000,
        rand()&0xffff, rand()&0xffff, rand()&0xffff);
}

/* ---- alloc ---- */
Project *project_new(void) {
    Project *p = calloc(1, sizeof(Project));
    if (!p) return NULL;
    snprintf(p->name, sizeof(p->name), "Untitled");
    p->bt_latency_ms = 150;
    return p;
}

void project_free(Project *p) {
    free(p);
}

/* ---- helpers ---- */
static void parse_trick(const cJSON *j, Trick *t) {
    cJSON *v;
    if ((v = cJSON_GetObjectItemCaseSensitive(j, "id")) && cJSON_IsString(v))
        snprintf(t->id, UUID_LEN, "%s", v->valuestring);
    else
        project_gen_uuid(t->id);

    if ((v = cJSON_GetObjectItemCaseSensitive(j, "t")) && cJSON_IsNumber(v))
        t->t = (float)v->valuedouble;

    const char *type_str = "";
    if ((v = cJSON_GetObjectItemCaseSensitive(j, "type")) && cJSON_IsString(v))
        type_str = v->valuestring;

    /* Helper: accept field name with or without a prefix (e.g. "ip" or "osc_ip") */
#define GET_STR(key, alt) ((v = cJSON_GetObjectItemCaseSensitive(j, key)) \
    || (v = cJSON_GetObjectItemCaseSensitive(j, alt))) && cJSON_IsString(v)
#define GET_NUM(key, alt) ((v = cJSON_GetObjectItemCaseSensitive(j, key)) \
    || (v = cJSON_GetObjectItemCaseSensitive(j, alt))) && cJSON_IsNumber(v)

    if (strcmp(type_str, "play_audio") == 0) {
        t->type = TRICK_PLAY_AUDIO;
        t->gain = 1.0f;
        if ((v = cJSON_GetObjectItemCaseSensitive(j, "file")) && cJSON_IsString(v))
            snprintf(t->audio_file, sizeof(t->audio_file), "%s", v->valuestring);
        if ((v = cJSON_GetObjectItemCaseSensitive(j, "start_ts")) && cJSON_IsNumber(v))
            t->audio_start_ts = (float)v->valuedouble;
        if ((v = cJSON_GetObjectItemCaseSensitive(j, "gain")) && cJSON_IsNumber(v))
            t->gain = (float)v->valuedouble;
        if ((v = cJSON_GetObjectItemCaseSensitive(j, "loop")) && cJSON_IsBool(v))
            t->loop = cJSON_IsTrue(v);
    } else if (strcmp(type_str, "send_osc") == 0) {
        t->type = TRICK_SEND_OSC;
        if (GET_STR("ip", "osc_ip"))
            snprintf(t->osc_ip, sizeof(t->osc_ip), "%s", v->valuestring);
        if (GET_NUM("port", "osc_port"))
            t->osc_port = (uint16_t)v->valuedouble;
        if (GET_STR("endpoint", "osc_endpoint"))
            snprintf(t->osc_endpoint, sizeof(t->osc_endpoint), "%s", v->valuestring);
        if (GET_STR("value_type", "osc_value_type"))
            t->osc_value_type = (strcmp(v->valuestring, "float32") == 0) ? OSC_FLOAT32 : OSC_INT32;
        if ((v = cJSON_GetObjectItemCaseSensitive(j, "value")) && cJSON_IsNumber(v)) {
            if (t->osc_value_type == OSC_FLOAT32)
                t->osc_float32 = (float)v->valuedouble;
            else
                t->osc_int32 = (int32_t)v->valuedouble;
        }
    } else if (strcmp(type_str, "send_pixelblaze") == 0) {
        t->type = TRICK_PIXELBLAZE;
        if (GET_STR("ip", "pb_ip"))
            snprintf(t->pb_ip, sizeof(t->pb_ip), "%s", v->valuestring);
        if (GET_STR("command", "pb_command"))
            snprintf(t->pb_command, sizeof(t->pb_command), "%s", v->valuestring);
    } else if (strcmp(type_str, "fade") == 0) {
        t->type = TRICK_FADE;
        if ((v = cJSON_GetObjectItemCaseSensitive(j, "fade_bag_id")) && cJSON_IsString(v))
            snprintf(t->fade_bag_id, UUID_LEN, "%s", v->valuestring);
        if ((v = cJSON_GetObjectItemCaseSensitive(j, "fade_target_gain")) && cJSON_IsNumber(v))
            t->fade_target_gain = (float)v->valuedouble;
        if ((v = cJSON_GetObjectItemCaseSensitive(j, "fade_duration")) && cJSON_IsNumber(v))
            t->fade_duration = (float)v->valuedouble;
        if ((v = cJSON_GetObjectItemCaseSensitive(j, "fade_stop_when_done")) && cJSON_IsBool(v))
            t->fade_stop_when_done = cJSON_IsTrue(v);
    }
#undef GET_STR
#undef GET_NUM
}

static void parse_bag(const cJSON *j, Bag *b) {
    cJSON *v;
    if ((v = cJSON_GetObjectItemCaseSensitive(j, "id")) && cJSON_IsString(v))
        snprintf(b->id, UUID_LEN, "%s", v->valuestring);
    else
        project_gen_uuid(b->id);

    if ((v = cJSON_GetObjectItemCaseSensitive(j, "name")) && cJSON_IsString(v))
        snprintf(b->name, sizeof(b->name), "%s", v->valuestring);
    if ((v = cJSON_GetObjectItemCaseSensitive(j, "number")) && cJSON_IsString(v))
        snprintf(b->number, sizeof(b->number), "%s", v->valuestring);
    if ((v = cJSON_GetObjectItemCaseSensitive(j, "notes")) && cJSON_IsString(v))
        snprintf(b->notes, sizeof(b->notes), "%s", v->valuestring);
    if ((v = cJSON_GetObjectItemCaseSensitive(j, "continue_mode")) && cJSON_IsString(v)) {
        if      (strcmp(v->valuestring, "auto_continue") == 0) b->continue_mode = CONTINUE_AUTO_CONTINUE;
        else if (strcmp(v->valuestring, "auto_follow")   == 0) b->continue_mode = CONTINUE_AUTO_FOLLOW;
        else                                                     b->continue_mode = CONTINUE_NONE;
    }

    /* Accept both the on-disk nested format {trigger:{type,...}} and the flat
       client format {trigger_type:..., gpio_pin:..., ...}. */
    const cJSON *trig = cJSON_GetObjectItemCaseSensitive(j, "trigger");
    const char *ttype = "";
    if (trig) {
        /* On-disk format: trigger is a sub-object with a "type" key */
        if ((v = cJSON_GetObjectItemCaseSensitive(trig, "type")) && cJSON_IsString(v))
            ttype = v->valuestring;
    } else {
        /* Flat client format: trigger_type is a top-level key on the bag */
        if ((v = cJSON_GetObjectItemCaseSensitive(j, "trigger_type")) && cJSON_IsString(v))
            ttype = v->valuestring;
        trig = j; /* read gpio_pin, osc_endpoint, timer_seconds from the bag object */
    }
    if      (strcmp(ttype, "osc")   == 0) b->trigger_type = TRIGGER_OSC;
    else if (strcmp(ttype, "gpio")  == 0) b->trigger_type = TRIGGER_GPIO;
    else if (strcmp(ttype, "hid")   == 0) b->trigger_type = TRIGGER_HID;
    else if (strcmp(ttype, "timer") == 0) b->trigger_type = TRIGGER_TIMER;
    else if (strcmp(ttype, "none")  == 0) b->trigger_type = TRIGGER_NONE;
    else                                  b->trigger_type = TRIGGER_UI;

    if ((v = cJSON_GetObjectItemCaseSensitive(trig, "osc_endpoint")) && cJSON_IsString(v))
        snprintf(b->osc_endpoint, sizeof(b->osc_endpoint), "%s", v->valuestring);
    if ((v = cJSON_GetObjectItemCaseSensitive(trig, "gpio_pin")) && cJSON_IsNumber(v))
        b->gpio_pin = (int)v->valuedouble;
    if ((v = cJSON_GetObjectItemCaseSensitive(trig, "hid_code")) && cJSON_IsNumber(v))
        b->hid_code = (int)v->valuedouble;
    if ((v = cJSON_GetObjectItemCaseSensitive(trig, "timer_seconds")) && cJSON_IsNumber(v))
        b->timer_seconds = (float)v->valuedouble;

    cJSON *tricks = cJSON_GetObjectItemCaseSensitive(j, "tricks");
    if (cJSON_IsArray(tricks)) {
        cJSON *ti;
        cJSON_ArrayForEach(ti, tricks) {
            if (b->trick_count >= MAX_TRICKS) break;
            parse_trick(ti, &b->tricks[b->trick_count++]);
        }
    }
}

/* ---- load ---- */
Project *project_load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    char *buf = malloc(sz + 1);
    if (!buf) { fclose(f); return NULL; }
    fread(buf, 1, sz, f);
    buf[sz] = '\0';
    fclose(f);

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return NULL;

    Project *p = project_new();
    if (!p) { cJSON_Delete(root); return NULL; }

    cJSON *v;
    if ((v = cJSON_GetObjectItemCaseSensitive(root, "name")) && cJSON_IsString(v))
        snprintf(p->name, sizeof(p->name), "%s", v->valuestring);
    if ((v = cJSON_GetObjectItemCaseSensitive(root, "bt_latency_ms")) && cJSON_IsNumber(v))
        p->bt_latency_ms = (int)v->valuedouble;

    cJSON *bags = cJSON_GetObjectItemCaseSensitive(root, "bags");
    if (cJSON_IsArray(bags)) {
        cJSON *bi;
        cJSON_ArrayForEach(bi, bags) {
            if (p->bag_count >= MAX_BAGS) break;
            parse_bag(bi, &p->bags[p->bag_count++]);
        }
    }

    cJSON_Delete(root);
    return p;
}

/* ---- save ---- */
static const char *trigger_type_str(TriggerType t) {
    switch (t) {
        case TRIGGER_OSC:   return "osc";
        case TRIGGER_GPIO:  return "gpio";
        case TRIGGER_HID:   return "hid";
        case TRIGGER_TIMER: return "timer";
        case TRIGGER_NONE:  return "none";
        default:            return "ui_now";
    }
}

static const char *continue_mode_str(ContinueMode m) {
    switch (m) {
        case CONTINUE_AUTO_CONTINUE: return "auto_continue";
        case CONTINUE_AUTO_FOLLOW:   return "auto_follow";
        default:                     return "none";
    }
}

int project_save(const Project *p, const char *path) {
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "name", p->name);
    cJSON_AddNumberToObject(root, "bt_latency_ms", p->bt_latency_ms);

    cJSON *bags = cJSON_AddArrayToObject(root, "bags");
    for (int bi = 0; bi < p->bag_count; bi++) {
        const Bag *b = &p->bags[bi];
        cJSON *bj = cJSON_CreateObject();
        cJSON_AddStringToObject(bj, "id", b->id);
        cJSON_AddStringToObject(bj, "name", b->name);
        cJSON_AddStringToObject(bj, "number", b->number);
        cJSON_AddStringToObject(bj, "notes", b->notes);
        cJSON_AddStringToObject(bj, "continue_mode", continue_mode_str(b->continue_mode));

        cJSON *trig = cJSON_AddObjectToObject(bj, "trigger");
        cJSON_AddStringToObject(trig, "type", trigger_type_str(b->trigger_type));
        cJSON_AddStringToObject(trig, "osc_endpoint", b->osc_endpoint);
        cJSON_AddNumberToObject(trig, "gpio_pin", b->gpio_pin);
        cJSON_AddNumberToObject(trig, "hid_code", b->hid_code);
        cJSON_AddNumberToObject(trig, "timer_seconds", b->timer_seconds);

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
                    cJSON_AddStringToObject(tj, "ip", t->osc_ip);
                    cJSON_AddNumberToObject(tj, "port", t->osc_port);
                    cJSON_AddStringToObject(tj, "endpoint", t->osc_endpoint);
                    cJSON_AddStringToObject(tj, "value_type",
                        t->osc_value_type == OSC_FLOAT32 ? "float32" : "int32");
                    if (t->osc_value_type == OSC_FLOAT32)
                        cJSON_AddNumberToObject(tj, "value", t->osc_float32);
                    else
                        cJSON_AddNumberToObject(tj, "value", t->osc_int32);
                    break;
                case TRICK_PIXELBLAZE:
                    cJSON_AddStringToObject(tj, "type", "send_pixelblaze");
                    cJSON_AddStringToObject(tj, "ip", t->pb_ip);
                    cJSON_AddStringToObject(tj, "command", t->pb_command);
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

    char *json_str = cJSON_Print(root);
    cJSON_Delete(root);
    if (!json_str) return -1;

    FILE *f = fopen(path, "w");
    if (!f) { free(json_str); return -1; }
    fputs(json_str, f);
    fclose(f);
    free(json_str);
    return 0;
}

/* ---- list ---- */
int project_list(const char *dir, char names[][256], int max) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(d)) && count < max) {
        size_t len = strlen(de->d_name);
        if (len > 5 && strcmp(de->d_name + len - 5, ".json") == 0) {
            snprintf(names[count], 256, "%s", de->d_name);
            count++;
        }
    }
    closedir(d);
    return count;
}

int list_dir(const char *dir, const char *exts, char names[][256], int max) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(d)) && count < max) {
        if (de->d_name[0] == '.') continue; /* skip hidden/. */
        if (!exts) {
            snprintf(names[count++], 256, "%s", de->d_name);
            continue;
        }
        /* Check each comma-separated extension */
        size_t nlen = strlen(de->d_name);
        char extbuf[64]; snprintf(extbuf, sizeof(extbuf), "%s", exts);
        char *tok = strtok(extbuf, ",");
        while (tok) {
            size_t elen = strlen(tok);
            if (nlen > elen && strcasecmp(de->d_name + nlen - elen, tok) == 0) {
                snprintf(names[count++], 256, "%s", de->d_name);
                break;
            }
            tok = strtok(NULL, ",");
        }
    }
    closedir(d);
    return count;
}
