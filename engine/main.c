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
#include "hid.h"
#include "timers.h"
#include "webserver.h"
#include "project.h"
#include "settings.h"

static volatile int g_running = 1;

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
}

/* mkdir -p: needed now that desktop defaults nest under ~/.local/share/mcqlab
 * (the Pi's flat /sdcard/... paths never needed more than one level). */
static void ensure_dir(const char *path) {
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        mkdir(buf, 0755);
        *p = '/';
    }
    mkdir(buf, 0755);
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

/* Launches the user's browser in app/kiosk mode pointed at mcqlab's own
 * local server, for the --kiosk (standalone desktop) entry point. Forked
 * and left detached — deliberately not waited on, so closing/crashing the
 * browser window never touches the engine or interrupts playback (see
 * CLAUDE.md: this decoupling is why kiosk mode was chosen over an embedded
 * webview). Tries Chromium-family browsers first (clean --app window, no
 * tabs/address bar); firefox --kiosk is avoided as it strips all window
 * chrome including any close affordance. Falls back to xdg-open (a normal
 * browser tab) if none of those are installed. */
static void run_kiosk(const char *bind_addr) {
    const char *colon = strrchr(bind_addr, ':');
    const char *port = (colon && colon[1]) ? colon + 1 : "80";
    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%s/", port);

    const char *home = getenv("HOME");
    char profile_dir[512];
    snprintf(profile_dir, sizeof(profile_dir), "%s/.cache/mcqlab-kiosk", home ? home : "/tmp");

    char app_arg[192];
    snprintf(app_arg, sizeof(app_arg), "--app=%s", url);
    char profile_arg[560];
    snprintf(profile_arg, sizeof(profile_arg), "--user-data-dir=%s", profile_dir);

    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        const char *browsers[] = { "chromium", "chromium-browser", "google-chrome", NULL };
        for (int i = 0; browsers[i]; i++)
            execlp(browsers[i], browsers[i], app_arg, profile_arg, "--no-first-run", (char *)NULL);
        execlp("xdg-open", "xdg-open", url, (char *)NULL);
        _exit(127);
    }
}

int main(int argc, char **argv) {
    /* Defaults */
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/tmp";
    char default_projects[512], default_audio[512];
    snprintf(default_projects, sizeof(default_projects), "%s/.local/share/mcqlab/projects", home);
    snprintf(default_audio,    sizeof(default_audio),    "%s/.local/share/mcqlab/audio",    home);

    const char *projects_dir = default_projects;
    const char *audio_root   = default_audio;
    const char *web_root     = "/opt/mcqlab/web";
    /* Port 80 needs root/cap_net_bind_service, which only the Pi's installed
     * binary has (via setcap) — the Pi's systemd unit always overrides this
     * with an explicit --bind 0.0.0.0:80 anyway, so this default only ever
     * takes effect for a bare desktop run, where an unprivileged loopback
     * port is what you want. */
    const char *bind_addr    = "http://127.0.0.1:8080";
    uint16_t    osc_port     = 8000;
    bool        kiosk        = false;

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
        else if (strcmp(argv[i], "--kiosk") == 0)
            kiosk = true;
        else {
            fprintf(stderr, "usage: mcqlab [--projects DIR] [--audio DIR] "
                            "[--web DIR] [--bind ADDR] [--osc-port PORT] [--kiosk]\n");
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
    hid_monitor_start();
    timers_start();

    if (webserver_start(bind_addr, projects_dir, audio_root, web_root) != 0)
        return 1;

    if (kiosk) run_kiosk(bind_addr);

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
    hid_monitor_stop();
    gpio_monitor_stop();
    osc_listen_stop();
    network_stop();
    lookahead_shutdown();
    audio_shutdown();
    webserver_stop();
    return 0;
}
