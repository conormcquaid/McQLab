#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "engine.h"
#include "audio.h"
#include "lookahead.h"
#include "network.h"
#include "osc.h"
#include "gpio.h"
#include "timers.h"
#include "webserver.h"
#include "project.h"
#include "settings.h"

static volatile int g_running = 1;

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static void ensure_dir(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0)
        mkdir(path, 0755);
}

/* Draws the boot splash on the onboard LCD, once, before anything else runs.
 * Not installed (dev/host builds) is a normal, silent no-op — the target
 * screen only exists on the Pi. */
static void run_splash(void) {
    const char *splash_bin = "/opt/mcqlab/bin/splash";
    if (access(splash_bin, X_OK) != 0)
        return;

    pid_t pid = fork();
    if (pid < 0)
        return;
    if (pid == 0) {
        execl(splash_bin, splash_bin, (char *)NULL);
        _exit(127);
    }
    waitpid(pid, NULL, 0);
}

int main(int argc, char **argv) {
    /* Defaults */
    const char *projects_dir = "/sdcard/projects";
    const char *audio_root   = "/sdcard/audio";
    const char *web_root     = "/opt/mcqlab/web";
    const char *bind_addr    = "http://0.0.0.0:80";
    uint16_t    osc_port     = 8000;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--projects") == 0 && i+1 < argc)
            projects_dir = argv[++i];
        else if (strcmp(argv[i], "--audio") == 0 && i+1 < argc)
            audio_root = argv[++i];
        else if (strcmp(argv[i], "--web") == 0 && i+1 < argc)
            web_root = argv[++i];
        else if (strcmp(argv[i], "--bind") == 0 && i+1 < argc)
            bind_addr = argv[++i];
        else if (strcmp(argv[i], "--osc-port") == 0 && i+1 < argc)
            osc_port = (uint16_t)atoi(argv[++i]);
        else {
            fprintf(stderr, "usage: mcqlab [--projects DIR] [--audio DIR] "
                            "[--web DIR] [--bind ADDR] [--osc-port PORT]\n");
            return 1;
        }
    }

    ensure_dir(projects_dir);
    ensure_dir(audio_root);

    char settings_path[640];
    snprintf(settings_path, sizeof(settings_path), "%s/settings.json", projects_dir);
    settings_load(settings_path);

    signal(SIGINT,  on_signal);
    signal(SIGTERM, on_signal);

    run_splash();

    engine_init();

    if (lookahead_init(audio_root) != 0) {
        fprintf(stderr, "[main] lookahead init failed\n");
        return 1;
    }

    if (osc_listen_start(osc_port) != 0)
        fprintf(stderr, "[main] OSC listen failed (port %u) — continuing\n", osc_port);

    network_start();
    gpio_monitor_start();
    timers_start();

    if (webserver_start(bind_addr, projects_dir, audio_root, web_root) != 0)
        return 1;

    /* Audio is non-fatal: web UI is already up. Retry in background until
       PulseAudio is ready (e.g. BT speaker connects after boot). */
    if (audio_init() != 0)
        fprintf(stderr, "[audio] not ready at startup — will retry\n");
    audio_retry_start();

    printf("[mcqlab] running. Press Ctrl+C to quit.\n");

    while (g_running) {
        /* When audio is down the callback isn't running, so drain triggers here. */
        if (!audio_is_running())
            engine_process_triggers();
        webserver_poll();
    }

    printf("[mcqlab] shutting down\n");
    audio_retry_stop();
    timers_stop();
    gpio_monitor_stop();
    osc_listen_stop();
    network_stop();
    lookahead_shutdown();
    audio_shutdown();
    webserver_stop();
    return 0;
}
