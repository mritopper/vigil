/* Shared system state (POSIX shared memory "/vigil").
 * Each process writes only its own section; the gateway reads everything for the UI.
 * Readers tolerate torn reads of statistics (display only) — no safety logic reads this. */
#ifndef VIGIL_STATE_H
#define VIGIL_STATE_H
#include <stdint.h>
#include "vitals.h"
#include "model.h"

#define VIGIL_SHM_NAME "/vigil"
#define VIGIL_MAGIC 0x5649474Cu       /* "VIGL" */
#define HIST_BUCKETS 48

/* log-scale latency histogram: bucket b covers [edge(b), edge(b+1)) nanoseconds, 4 buckets/octave from 1 us */
typedef struct {
    uint64_t count[HIST_BUCKETS];
    uint64_t n, sum_ns, max_ns, over_deadline;
} lat_hist_t;

void     hist_add(lat_hist_t *h, uint64_t ns, uint64_t deadline_ns);
uint64_t hist_edge_ns(int b);
uint64_t hist_pct(const lat_hist_t *h, double q);   /* approximate quantile, ns */
void     hist_reset(lat_hist_t *h);

#define EVT_RING 64
typedef struct {
    uint64_t t_ns;
    uint32_t kind;          /* EVT_* */
    int32_t  a, b;          /* kind-specific */
    uint64_t dur_ns;        /* e.g. restart time, outage time */
    char     text[72];
} vigil_event_t;

enum { EVT_ALARM_ON = 1, EVT_ALARM_OFF, EVT_ADVISORY, EVT_RESTART, EVT_CHAOS, EVT_INFO, EVT_DENIED };

enum { PROC_DRIVER = 0, PROC_GUARDIAN, PROC_COPILOT, PROC_GATEWAY, PROC_N };
extern const char *const proc_name[PROC_N];

enum { CHAOS_NONE = 0, CHAOS_STORM, CHAOS_CRASH, CHAOS_HANG, CHAOS_LEAK, CHAOS_ESCALATE, CHAOS_N };
extern const char *const chaos_name[CHAOS_N];

typedef struct {
    uint32_t magic, version;
    uint64_t boot_ns;
    char     os[48];                    /* uname sysname/release/machine */
    int      ncpu;

    struct {                            /* written by vitals driver */
        uint64_t produced, overruns;
        uint32_t readers;
        uint8_t  rhythm, lead_off, spo2; uint8_t _p;
        lat_hist_t tick_jitter;         /* |actual - nominal| tick time */
    } drv;

    struct {                            /* written by guardian */
        uint64_t processed, heartbeat;
        float    hr; uint8_t spo2; uint8_t naive; uint8_t _p[2];
        uint32_t active;                /* alarm bitmask */
        int      priority;
        lat_hist_t lat;                 /* acquisition -> alarm decision, per sample */
        uint64_t outage_ns_last, outages;
        uint64_t alarm_t_ns[ALM_COUNT]; /* when each alarm was last raised */
    } grd;

    struct {                            /* written by copilot */
        uint64_t inferences, heartbeat;
        float    p[COP_N];
        int      cls;
        int      priority;
        uint64_t infer_ns_last;
        int      chaos_active;
        int      storm_threads;
        uint64_t mem_bytes;
        int      escalate_result;       /* errno from priority-escalation attempt (EPERM = blocked) */
        float    feat[FEAT_N];
    } cop;

    struct {                            /* written by sentinel */
        int      pid[PROC_N];
        uint32_t restarts[PROC_N];
        uint64_t last_restart_ns[PROC_N];   /* detection -> replacement running */
        uint8_t  up[PROC_N];
        uint8_t  guardian_failsafe;
        int      chaos;                 /* requested chaos mode for copilot */
        uint8_t  naive;                 /* ablation: guardian demoted to copilot priority */
        uint32_t evt_head;
        vigil_event_t evt[EVT_RING];
    } sen;
} vigil_state_t;

void state_event(vigil_state_t *st, uint64_t now_ns, uint32_t kind, int a, int b, uint64_t dur, const char *text);
uint64_t vigil_now_ns(void);
#endif
