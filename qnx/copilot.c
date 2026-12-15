/* copilot — Vigil's on-device AI (advisory only, never safety-critical).
 *
 * Reads the same /dev/vitals/ecg stream as the Guardian (its own cursor, its own detector),
 * computes trend features once per second and runs a small neural network that flags atrial
 * fibrillation and early physiological deterioration minutes before threshold alarms fire.
 *
 * It is treated as UNTRUSTED:
 *   - runs at priority 10, below everything that matters;
 *   - at start-up it permanently drops (and locks) the abilities a compromised model could abuse:
 *     raising its priority above the unprivileged range, spawning, attaching pathnames, I/O privileges,
 *     interrupts, physical memory;
 *   - its address space is capped by RLIMIT_AS (set by the sentinel before spawning);
 *   - the sentinel restarts it if it crashes or stops sending heartbeats.
 *
 * "Chaos" modes (requested via the sentinel) let you watch all of that happen live. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include "vigil_qnx.h"
#include "../core/features.h"
#include "../core/model.h"

static vigil_state_t *st;
static volatile int storm_run;
static pthread_t storm_tid[16];
static int storm_n;

static void lock_down(void) {
    int rc = procmgr_ability(0,
        PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_PRIORITY,
        PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_SPAWN,
        PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_FORK,
        PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_PATHSPACE,
        PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_IO,
        PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_INTERRUPT,
        PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_MEM_PHYS,
        PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_SETUID,
        PROCMGR_AID_EOL);
    printf("copilot: abilities dropped+locked (%s)\n", rc == EOK ? "ok" : strerror(rc));
}

static void *spin(void *arg) {
    (void)arg;
    volatile double x = 1.0;
    while (storm_run) for (int i = 0; i < 100000; i++) x = x * 1.0000001 + 1e-9;   /* "runaway inference" */
    return NULL;
}

static void storm(int on) {
    if (on && !storm_run) {
        storm_run = 1;
        int n = st->ncpu > 0 ? st->ncpu * 2 : 8;
        if (n > 16) n = 16;
        for (storm_n = 0; storm_n < n; storm_n++)
            pthread_create(&storm_tid[storm_n], NULL, spin, NULL);   /* inherit priority 10 */
        st->cop.storm_threads = storm_n;
    } else if (!on && storm_run) {
        storm_run = 0;
        for (int i = 0; i < storm_n; i++) pthread_join(storm_tid[i], NULL);
        storm_n = 0;
        st->cop.storm_threads = 0;
    }
}

static void chaos(int mode) {
    static int last = CHAOS_NONE;
    st->cop.chaos_active = mode;
    storm(mode == CHAOS_STORM);
    if (mode == last) return;
    last = mode;
    uint64_t now = vigil_now_ns();
    switch (mode) {
    case CHAOS_CRASH:
        state_event(st, now, EVT_CHAOS, PROC_COPILOT, mode, 0, "copilot: segfault (NULL dereference)");
        *(volatile int *)0 = 42;
        break;
    case CHAOS_HANG:
        state_event(st, now, EVT_CHAOS, PROC_COPILOT, mode, 0, "copilot: hung (no more heartbeats)");
        for (;;) sleep(60);
    case CHAOS_LEAK: {
        state_event(st, now, EVT_CHAOS, PROC_COPILOT, mode, 0, "copilot: memory leak");
        for (;;) {
            char *p = malloc(16u << 20);
            if (!p) {
                state_event(st, vigil_now_ns(), EVT_DENIED, PROC_COPILOT, mode, 0,
                            "copilot: RLIMIT_AS reached, malloc failed -> abort");
                abort();
            }
            memset(p, 0xA5, 16u << 20);
            st->cop.mem_bytes += 16u << 20;
            usleep(50000);
        }
    }
    case CHAOS_ESCALATE: {
        struct sched_param sp = { .sched_priority = PRIO_GUARDIAN + 5 };
        int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
        st->cop.escalate_result = rc;
        char txt[72];
        snprintf(txt, sizeof txt, "copilot: tried priority %d -> %s", PRIO_GUARDIAN + 5, rc ? strerror(rc) : "ALLOWED");
        state_event(st, vigil_now_ns(), rc ? EVT_DENIED : EVT_INFO, PROC_COPILOT, mode, 0, txt);
        printf("%s\n", txt);
        if (!rc) {                              /* never stay escalated */
            sp.sched_priority = PRIO_COPILOT;
            pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
        }
        break;
    }
    default: break;
    }
}

int main(void) {
    st = vigil_state_map(0);
    if (!st) { perror("copilot: shm"); return 1; }
    int sen = sentinel_connect();
    int fd;
    while ((fd = open(VITALS_DEV_ECG, O_RDONLY)) == -1) usleep(10000);
    lock_down();

    struct sched_param sp; int pol;
    pthread_getschedparam(pthread_self(), &pol, &sp);
    st->cop.priority = sp.sched_priority;
    st->cop.mem_bytes = 0;
    /* forget the previous instance's verdict: show "warming up" until we have our own */
    st->cop.inferences = 0;
    st->cop.cls = 0;
    memset(st->cop.p, 0, sizeof st->cop.p);
    memset(st->cop.feat, 0, sizeof st->cop.feat);
    printf("copilot: running at priority %d\n", sp.sched_priority);
    fflush(stdout);

    static feat_t f;
    advisor_t adv;
    feat_init(&f);
    advisor_init(&adv);
    vitals_sample_t buf[64];
    float x[FEAT_N], p[COP_N];

    for (;;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n <= 0) {                           /* driver restarting */
            close(fd);
            while ((fd = open(VITALS_DEV_ECG, O_RDONLY)) == -1) usleep(10000);
            feat_init(&f);
            continue;
        }
        int cnt = (int)(n / (ssize_t)sizeof(vitals_sample_t));
        for (int i = 0; i < cnt; i++) {
            if (!feat_step(&f, &buf[i], x)) {
                if (f.n % VIGIL_FS == 0) goto second;   /* still warming up: keep heartbeating */
                continue;
            }
            uint64_t t0 = vigil_now_ns();
            model_predict(x, p);
            int changed = advisor_update(&adv, p);
            st->cop.infer_ns_last = vigil_now_ns() - t0;
            st->cop.inferences++;
            memcpy(st->cop.p, adv.p_ema, sizeof st->cop.p);
            memcpy(st->cop.feat, x, sizeof st->cop.feat);
            st->cop.cls = adv.cls;
            if (changed) {
                char txt[72];
                snprintf(txt, sizeof txt, "AI advisory: %s (p=%.2f)", cop_name[adv.cls], adv.p_ema[adv.cls]);
                state_event(st, vigil_now_ns(), EVT_ADVISORY, adv.cls, 0, 0, txt);
            }
        second:
            st->cop.heartbeat++;
            if (sen != -1) MsgSendPulse(sen, PRIO_COPILOT_HB, PC_HEARTBEAT, PROC_COPILOT);
            chaos(st->sen.chaos);
        }
    }
}
