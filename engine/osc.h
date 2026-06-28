#pragma once
#include "project.h"

/* Send a single-value OSC message via UDP */
void osc_send(const char *ip, uint16_t port, const char *endpoint,
              OscValueType vtype, float fval, int32_t ival);

/* Start/stop the OSC listen thread (binds UDP on given port) */
int  osc_listen_start(uint16_t port);
void osc_listen_stop(void);
