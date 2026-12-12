#define _POSIX_C_SOURCE 200809L
#include "state.h"
#include <string.h>
#include <time.h>

const char *const proc_name[PROC_N] = { "vitals-drv", "guardian", "copilot", "gateway" };
const char *const chaos_name[CHAOS_N] = { "none", "storm", "crash", "hang", "leak", "escalate" };

uint64_t vigil_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

uint64_t hist_edge_ns(int b) {
    /* b = 4*octave + sub; edge = 1000 * 2^octave * (1 + sub/4) */
    if (b <= 0) return 0;
    int oct = (b - 1) / 4, sub = (b - 1) % 4;
    return (uint64_t)(1000.0 * (double)(1ull << oct) * (1.0 + sub / 4.0));
}

void hist_add(lat_hist_t *h, uint64_t ns, uint64_t deadline_ns) {
    int b = 0;
    if (ns >= 1000) {
        uint64_t us = ns / 1000; int oct = 0;
        while ((us >> (oct + 1)) && oct < 40) oct++;
        int sub = (int)(((ns - (1000ull << oct)) * 4) / (1000ull << oct));
        if (sub > 3) sub = 3;
        b = 1 + 4 * oct + sub;
        if (b >= HIST_BUCKETS) b = HIST_BUCKETS - 1;
    }
    h->count[b]++; h->n++; h->sum_ns += ns;
    if (ns > h->max_ns) h->max_ns = ns;
    if (deadline_ns && ns > deadline_ns) h->over_deadline++;
}

uint64_t hist_pct(const lat_hist_t *h, double q) {
    if (!h->n) return 0;
    uint64_t target = (uint64_t)(q * (double)h->n), acc = 0;
    for (int b = 0; b < HIST_BUCKETS; b++) {
        acc += h->count[b];
        if (acc > target) return hist_edge_ns(b + 1);
    }
    return h->max_ns;
}

void hist_reset(lat_hist_t *h) { memset(h, 0, sizeof *h); }

void state_event(vigil_state_t *st, uint64_t now, uint32_t kind, int a, int b, uint64_t dur, const char *text) {
    /* several processes append: claim a slot atomically */
    uint32_t i = __atomic_fetch_add(&st->sen.evt_head, 1, __ATOMIC_ACQ_REL) % EVT_RING;
    vigil_event_t *e = &st->sen.evt[i];
    e->t_ns = now; e->kind = kind; e->a = a; e->b = b; e->dur_ns = dur;
    strncpy(e->text, text ? text : "", sizeof e->text - 1);
    e->text[sizeof e->text - 1] = 0;
}
