#pragma once

int  webserver_start(const char *addr, const char *projects_dir, const char *audio_root, const char *web_root);
void webserver_stop(void);

/* Called periodically from main loop to poll Mongoose and drain notify ring */
void webserver_poll(void);
