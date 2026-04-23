#pragma once
#include <stddef.h>

/* Start the HTTP server on the given port (non-blocking, spawns accept thread).
 * Returns 0 on success, -1 on error. */
int  server_start(int port);

/* Push a new JPEG frame to all connected MJPEG stream clients.
 * Safe to call from any thread. Makes an internal copy of the data. */
void server_push_frame(const unsigned char *jpeg, size_t len);

/* Close the server socket. */
void server_stop(void);
