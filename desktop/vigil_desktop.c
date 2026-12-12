/* vigil-desktop — single-process stand-in for the QNX system, for developing the dashboard on a
 * laptop (macOS/Linux). Same simulator, detector, model and HTTP code; NO isolation, NO real-time
 * guarantees — everything runs in one process with ordinary threads. Not part of the product. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "../core/http.h"
#include "../core/sim.h"
#include "../core/detect.h"
#include "../core/features.h"
#include "../core/model.h"

static http_ctx_t H;
static vigil_state_t ST;
static sim_t sim;
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;

static void *loop(void *arg) {
    (void)arg;
    static detect_t det; static feat_t feat; advisor_t adv;
    det_init(&det); feat_init(&feat); advisor_init(&adv);
    struct timespec next; clock_gettime(CLOCK_MONOTONIC, &next);
    uint64_t t_first = vigil_now_ns(), ticks = 0;
    float x[FEAT_N], p[COP_N];
    for (;;) {
        next.tv_nsec += VIGIL_PERIOD_NS;
        if (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; next.tv_sec++; }
        {   /* portable absolute sleep (macOS has no clock_nanosleep) */
            struct timespec cur; clock_gettime(CLOCK_MONOTONIC, &cur);
            long long d = (next.tv_sec - cur.tv_sec) * 1000000000LL + (next.tv_nsec - cur.tv_nsec);
            if (d > 0) { struct timespec r = { (time_t)(d / 1000000000LL), (long)(d % 1000000000LL) }; nanosleep(&r, NULL); }
        }
        uint64_t now = vigil_now_ns();
        if (ticks) { uint64_t nom = t_first + ticks * VIGIL_PERIOD_NS; hist_add(&ST.drv.tick_jitter, now > nom ? now - nom : nom - now, 0); }
        ticks++;
        vitals_sample_t s;
        pthread_mutex_lock(&mx);
        sim_step(&sim, &s);
        ST.drv.rhythm = (uint8_t)sim.rhythm; ST.drv.lead_off = (uint8_t)sim.lead_off;
        pthread_mutex_unlock(&mx);
        s.t_acq_ns = now;
        ST.drv.produced++;
        http_push_sample(&H, &s);
        det_out_t o;
        det_step(&det, &s, &o);
        uint64_t done = vigil_now_ns();
        hist_add(&ST.grd.lat, done - now, 2000000);
        for (int a = 1; a < ALM_COUNT; a++) {
            char txt[72];
            if (o.raised & (1u << a)) { snprintf(txt, sizeof txt, "%s alarm", alarm_name[a]); state_event(&ST, done, EVT_ALARM_ON, a, alarm_prio[a], done - now, txt); }
            if (o.cleared & (1u << a)) { snprintf(txt, sizeof txt, "%s cleared", alarm_name[a]); state_event(&ST, done, EVT_ALARM_OFF, a, 0, 0, txt); }
        }
        ST.grd.hr = o.hr; ST.grd.spo2 = s.spo2; ST.grd.active = o.active; ST.grd.processed++;
        if (feat_step(&feat, &s, x)) {
            uint64_t t0 = vigil_now_ns();
            model_predict(x, p);
            int ch = advisor_update(&adv, p);
            ST.cop.infer_ns_last = vigil_now_ns() - t0;
            ST.cop.inferences++;
            memcpy(ST.cop.p, adv.p_ema, sizeof ST.cop.p);
            memcpy(ST.cop.feat, x, sizeof ST.cop.feat);
            ST.cop.cls = adv.cls;
            if (ch) { char txt[72]; snprintf(txt, sizeof txt, "AI advisory: %s (p=%.2f)", cop_name[adv.cls], adv.p_ema[adv.cls]); state_event(&ST, done, EVT_ADVISORY, adv.cls, 0, 0, txt); }
        }
    }
    return NULL;
}

static int command(const char *name, const char *v) {
    uint64_t now = vigil_now_ns();
    if (!strcmp(name, "scenario")) {
        static const struct { const char *k; rhythm_t r; } map[] = {
            {"nsr", RHY_NSR}, {"brady", RHY_BRADY}, {"tachy", RHY_TACHY}, {"afib", RHY_AFIB},
            {"vtach", RHY_VTACH}, {"vfib", RHY_VFIB}, {"asystole", RHY_ASYSTOLE}, {"deteriorate", RHY_DETERIORATE}};
        pthread_mutex_lock(&mx);
        if (!strcmp(v, "lead off")) sim_set_lead_off(&sim, 1);
        else if (!strcmp(v, "lead on")) sim_set_lead_off(&sim, 0);
        else for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) if (!strcmp(v, map[i].k)) {
            sim_set_rhythm(&sim, map[i].r); if (map[i].r == RHY_DETERIORATE) sim.drift_secs = 150; }
        pthread_mutex_unlock(&mx);
        return 0;
    }
    if (!strcmp(name, "chaos")) {
        for (int i = 0; i < CHAOS_N; i++) if (!strcmp(v, chaos_name[i])) {
            ST.sen.chaos = i; ST.cop.chaos_active = i;
            char txt[72]; snprintf(txt, sizeof txt, "chaos requested: %s (desktop: no-op)", v);
            state_event(&ST, now, EVT_CHAOS, PROC_COPILOT, i, 0, txt);
            if (i == CHAOS_CRASH || i == CHAOS_HANG || i == CHAOS_LEAK) {
                ST.sen.restarts[PROC_COPILOT]++; ST.sen.last_restart_ns[PROC_COPILOT] = 0;
                state_event(&ST, now, EVT_RESTART, PROC_COPILOT, 0, 0, "copilot restarted (desktop: simulated)");
                ST.sen.chaos = 0; ST.cop.chaos_active = 0;
            }
            if (i == CHAOS_ESCALATE) { ST.cop.escalate_result = 1; state_event(&ST, now, EVT_DENIED, PROC_COPILOT, i, 0, "escalation (desktop: not enforced)"); }
            return 0;
        }
        return -1;
    }
    if (!strcmp(name, "naive")) { ST.sen.naive = ST.grd.naive = (uint8_t)atoi(v); hist_reset(&ST.grd.lat); return 0; }
    if (!strcmp(name, "killdriver")) { state_event(&ST, now, EVT_RESTART, PROC_DRIVER, 0, 0, "driver restart (desktop: simulated)"); return 0; }
    if (!strcmp(name, "reset")) { hist_reset(&ST.grd.lat); hist_reset(&ST.drv.tick_jitter); return 0; }
    return -1;
}

int main(int argc, char **argv) {
    sim_init(&sim, (uint64_t)time(NULL));
    ST.magic = VIGIL_MAGIC; ST.boot_ns = vigil_now_ns();
    snprintf(ST.os, sizeof ST.os, "desktop harness (not QNX)");
    ST.ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
    for (int k = 0; k < PROC_N; k++) { ST.sen.up[k] = 1; ST.sen.pid[k] = getpid(); }
    ST.grd.priority = 70; ST.cop.priority = 10;
    state_event(&ST, vigil_now_ns(), EVT_INFO, -1, 0, 0, "system started (desktop harness)");
    H.st = &ST; H.webdir = argc > 1 ? argv[1] : "web"; H.command = command;
    H.platform = "desktop harness - no isolation, no real-time";
    pthread_t t; pthread_create(&t, NULL, loop, NULL);
    int port = argc > 2 ? atoi(argv[2]) : 8080;
    printf("vigil-desktop: http://localhost:%d/\n", port); fflush(stdout);
    return http_serve(&H, port);
}
