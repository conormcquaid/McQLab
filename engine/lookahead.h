#pragma once

int  lookahead_init(const char *audio_root);
void lookahead_shutdown(void);
void lookahead_notify(void); /* wake lookahead immediately when a new audio cue is queued */
