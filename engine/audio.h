#pragma once
#include <stdbool.h>

int  audio_init(void);
void audio_shutdown(void);

bool audio_is_running(void);
void audio_retry_start(void);
void audio_retry_stop(void);
