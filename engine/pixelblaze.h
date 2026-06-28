#pragma once

/* Send a JSON command to a Pixelblaze via WebSocket.
 * Opens a transient WS connection each call (Pixelblaze tolerates this). */
void pixelblaze_send(const char *ip, const char *json_cmd);
