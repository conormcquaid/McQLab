#include "settings.h"
#include "../deps/cJSON.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

Settings g_settings = {
    .client_ssid       = "McQLab",
    .client_passphrase = "mcqlab123",
};

static char s_path[512];

void settings_load(const char *path) {
    snprintf(s_path, sizeof(s_path), "%s", path);

    FILE *f = fopen(path, "r");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    char *buf = malloc(sz + 1);
    if (!buf) { fclose(f); return; }
    fread(buf, 1, sz, f);
    buf[sz] = '\0';
    fclose(f);

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return;

    cJSON *j;
    if ((j = cJSON_GetObjectItem(root, "client_ssid")) && cJSON_IsString(j))
        snprintf(g_settings.client_ssid, sizeof(g_settings.client_ssid), "%s", j->valuestring);
    if ((j = cJSON_GetObjectItem(root, "client_passphrase")) && cJSON_IsString(j))
        snprintf(g_settings.client_passphrase, sizeof(g_settings.client_passphrase), "%s", j->valuestring);

    cJSON *arr;
    if ((arr = cJSON_GetObjectItem(root, "pixelblazes")) && cJSON_IsArray(arr)) {
        g_settings.pixelblaze_count = 0;
        cJSON *item;
        cJSON_ArrayForEach(item, arr) {
            if (cJSON_IsString(item) && g_settings.pixelblaze_count < SETTINGS_MAX_DEVICES)
                snprintf(g_settings.pixelblazes[g_settings.pixelblaze_count++],
                         64, "%s", item->valuestring);
        }
    }
    if ((arr = cJSON_GetObjectItem(root, "chromatiks")) && cJSON_IsArray(arr)) {
        g_settings.chromatik_count = 0;
        cJSON *item;
        cJSON_ArrayForEach(item, arr) {
            if (cJSON_IsString(item) && g_settings.chromatik_count < SETTINGS_MAX_DEVICES)
                snprintf(g_settings.chromatiks[g_settings.chromatik_count++],
                         64, "%s", item->valuestring);
        }
    }
    cJSON_Delete(root);
}

void settings_save(const char *path) {
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "client_ssid",       g_settings.client_ssid);
    cJSON_AddStringToObject(root, "client_passphrase", g_settings.client_passphrase);

    cJSON *pbs = cJSON_AddArrayToObject(root, "pixelblazes");
    for (int i = 0; i < g_settings.pixelblaze_count; i++)
        cJSON_AddItemToArray(pbs, cJSON_CreateString(g_settings.pixelblazes[i]));

    cJSON *chrs = cJSON_AddArrayToObject(root, "chromatiks");
    for (int i = 0; i < g_settings.chromatik_count; i++)
        cJSON_AddItemToArray(chrs, cJSON_CreateString(g_settings.chromatiks[i]));

    char *s = cJSON_Print(root);
    cJSON_Delete(root);
    if (!s) return;

    FILE *f = fopen(path, "w");
    if (f) { fputs(s, f); fclose(f); }
    free(s);
}
