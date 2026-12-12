/* Tiny HTTP + Server-Sent-Events server for the Vigil dashboard. Portable POSIX (QNX / Linux / macOS). */
#ifndef VIGIL_HTTP_H
#define VIGIL_HTTP_H
#include <stddef.h>
#include "state.h"

#define WAVE_RING 8192

typedef struct {
    vigil_state_t *st;
    const char *webdir;
    /* waveform ring (filled by the host program's reader) */
    vitals_sample_t ring[WAVE_RING];
    volatile uint64_t head;
    /* commands: name = scenario|chaos|naive|killdriver|reset, arg = value; return 0 on success */
    int (*command)(const char *name, const char *arg);
    const char *platform;     /* shown in the UI, e.g. "QNX 8.0 aarch64le (QEMU)" */
} http_ctx_t;

void http_push_sample(http_ctx_t *h, const vitals_sample_t *s);
int  http_serve(http_ctx_t *h, int port);   /* blocks; one thread per connection */
int  state_json(const vigil_state_t *st, char *buf, size_t len, uint32_t *evt_cursor, const char *platform);
#endif
