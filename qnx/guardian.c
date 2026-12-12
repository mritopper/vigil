/* guardian — Vigil's safety path.
 *
 * Runs at priority 70 (above the 1..63 range unprivileged processes can reach), blocks on
 * /dev/vitals/ecg, and runs the deterministic detector (core/detect.c) on every sample.
 * For every sample it measures acquisition -> alarm-decision latency against a 2 ms budget.
 * Sends a heartbeat pulse to the sentinel every 100 ms; if the driver disappears it raises a
 * SENSOR FAULT technical alarm and reconnects as soon as the restarted driver is back.
 *
 * It allocates nothing after start-up and never talks to the copilot. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include "vigil_qnx.h"
#include "../core/detect.h"

static vigil_state_t *st;
static int sen_coid = -1;

static void set_prio(int prio) {
    struct sched_param sp = { .sched_priority = prio };
    int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (rc) fprintf(stderr, "guardian: pthread_setschedparam(%d): %s\n", prio, strerror(rc));
    if (st) st->grd.priority = prio;
}

static void alarm_events(uint32_t raised, uint32_t cleared, uint64_t now, uint64_t lat_ns) {
    for (int a = 1; a < ALM_COUNT; a++) {
        uint32_t b = 1u << a;
        if (raised & b) {
            char txt[72];
            snprintf(txt, sizeof txt, "%s alarm (%s priority)", alarm_name[a],
                     alarm_prio[a] == PRIO_HIGH ? "high" : alarm_prio[a] == PRIO_MEDIUM ? "medium" : "low");
            state_event(st, now, EVT_ALARM_ON, a, alarm_prio[a], lat_ns, txt);
            st->grd.alarm_t_ns[a] = now;
            printf("guardian: ALARM %s\n", alarm_name[a]);
        }
        if (cleared & b) {
            char txt[72];
            snprintf(txt, sizeof txt, "%s cleared", alarm_name[a]);
            state_event(st, now, EVT_ALARM_OFF, a, 0, 0, txt);
        }
    }
    fflush(stdout);
}

static int open_driver(void) {
    int fd;
    while ((fd = open(VITALS_DEV_ECG, O_RDONLY)) == -1) usleep(1000);   /* 1 ms retry */
    return fd;
}

int main(void) {
    st = vigil_state_map(1);
    if (!st) { perror("guardian: shm"); return 1; }
    /* lock code + data in RAM: no page faults on the safety path */
    mlockall(MCL_CURRENT | MCL_FUTURE);
    set_prio(PRIO_GUARDIAN);
    sen_coid = sentinel_connect();

    static detect_t det;
    det_init(&det);
    det_out_t o;
    static vitals_sample_t buf[64];
    int fd = open_driver();
    uint64_t last_hb = 0, naive_seen = 0;
    uint32_t extra_active = 0;                 /* technical alarms owned by this loop */

    printf("guardian: running at priority %d, deadline %llu us\n", PRIO_GUARDIAN,
           (unsigned long long)(GUARDIAN_DEADLINE_NS / 1000));
    fflush(stdout);

    for (;;) {
        /* ablation switch (set by sentinel): demote ourselves to the copilot's priority */
        if (st->sen.naive != naive_seen) {
            naive_seen = st->sen.naive;
            set_prio(naive_seen ? PRIO_COPILOT : PRIO_GUARDIAN);
            st->grd.naive = (uint8_t)naive_seen;
        }

        ssize_t n = read(fd, buf, sizeof buf);
        uint64_t now = vigil_now_ns();
        if (n <= 0) {
            /* driver gone (crashed / killed): raise SENSOR FAULT, wait for the restart */
            uint64_t t_lost = now;
            uint32_t b = 1u << ALM_SENSOR_FAULT;
            if (!(extra_active & b)) {
                extra_active |= b;
                alarm_events(b, 0, now, 0);
            }
            st->grd.active = det.active | extra_active;
            close(fd);
            fd = open_driver();
            uint64_t back = vigil_now_ns();
            st->grd.outage_ns_last = back - t_lost;
            st->grd.outages++;
            det_init(&det);                    /* re-learn on the new data stream */
            continue;
        }
        if (extra_active) {                    /* data flowing again */
            alarm_events(0, extra_active, now, 0);
            extra_active = 0;
        }

        int cnt = (int)(n / (ssize_t)sizeof(vitals_sample_t));
        for (int i = 0; i < cnt; i++) {
            det_step(&det, &buf[i], &o);
            uint64_t done = vigil_now_ns();
            uint64_t lat = done - buf[i].t_acq_ns;      /* acquisition -> decision */
            hist_add(&st->grd.lat, lat, GUARDIAN_DEADLINE_NS);
            if (o.raised || o.cleared) alarm_events(o.raised, o.cleared, done, lat);
            st->grd.hr = o.hr;
            st->grd.spo2 = buf[i].spo2;
            st->grd.active = o.active | extra_active;
            st->grd.processed++;
        }

        if (now - last_hb >= 100000000ull) {   /* heartbeat every 100 ms */
            last_hb = now;
            st->grd.heartbeat++;
            if (sen_coid != -1 && MsgSendPulse(sen_coid, PRIO_HEARTBEAT, PC_HEARTBEAT, PROC_GUARDIAN) == -1)
                sen_coid = sentinel_connect();
        }
    }
}
