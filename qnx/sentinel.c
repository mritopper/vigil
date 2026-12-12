/* sentinel — Vigil's supervisor (the only process that starts the others).
 *
 *  - creates the shared state, then spawns driver, guardian, copilot and gateway with explicit
 *    scheduling policy/priority (posix_spawn attributes) and, for the copilot, a memory cap;
 *  - owns a named channel (name_attach "vigil/sentinel") that receives heartbeat pulses,
 *    child-exit pulses and control messages from the gateway;
 *  - restarts any component that dies or stops heart-beating and records how long it took;
 *  - if the Guardian itself stalls it flags GUARDIAN FAILSAFE (a real device would drive an
 *    independent hardware alarm here) and restarts it.
 *
 * Fault containment comes from the microkernel: each component is an isolated process, so a
 * crash in the driver or the AI is a process exit, not a system failure. */
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <sys/dispatch.h>
#include "vigil_qnx.h"

extern char **environ;

typedef struct {
    const char *bin;
    int policy, prio;
    uint64_t watchdog_ns;       /* 0 = no heartbeat expected */
    uint64_t rlimit_as;         /* 0 = unlimited */
    pid_t pid;
    uint64_t last_hb, t_detect;
    int restarting;
} child_t;

static child_t kids[PROC_N] = {
    [PROC_DRIVER]   = { "vitalsd",  SCHED_FIFO, 60,             0,                    0 },
    [PROC_GUARDIAN] = { "guardian", SCHED_FIFO, PRIO_GUARDIAN,  GUARDIAN_WATCHDOG_NS, 0 },
    [PROC_COPILOT]  = { "copilot",  SCHED_RR,   PRIO_COPILOT,   COPILOT_WATCHDOG_NS,  256ull << 20 },
    [PROC_GATEWAY]  = { "gateway",  SCHED_RR,   PRIO_GATEWAY,   0,                    0 },
};
static char bindir[256], webdir[256];
static vigil_state_t *st;
static int self_coid;

static pid_t spawn_child(int k) {
    child_t *c = &kids[k];
    char path[512];
    snprintf(path, sizeof path, "%s/%s", bindir, c->bin);
    char *argv[3] = { path, k == PROC_GATEWAY ? webdir : NULL, NULL };

    posix_spawnattr_t a;
    posix_spawnattr_init(&a);
    posix_spawnattr_setflags(&a, POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_SETSCHEDPARAM);
    posix_spawnattr_setschedpolicy(&a, c->policy);
    struct sched_param sp = { .sched_priority = c->prio };
    posix_spawnattr_setschedparam(&a, &sp);

    struct rlimit old, lim;
    if (c->rlimit_as) {                       /* children inherit our limits at spawn time */
        getrlimit(RLIMIT_AS, &old);
        lim.rlim_cur = lim.rlim_max = c->rlimit_as;
        setrlimit(RLIMIT_AS, &lim);
    }
    pid_t pid = -1;
    int rc = posix_spawn(&pid, path, NULL, &a, argv, environ);
    if (c->rlimit_as) setrlimit(RLIMIT_AS, &old);
    posix_spawnattr_destroy(&a);
    if (rc) { fprintf(stderr, "sentinel: spawn %s: %s\n", path, strerror(rc)); return -1; }

    c->pid = pid;
    c->last_hb = vigil_now_ns();
    st->sen.pid[k] = pid;
    st->sen.up[k] = 1;
    return pid;
}

static void ready(int k, uint64_t now) {
    child_t *c = &kids[k];
    if (!c->restarting) return;
    c->restarting = 0;
    uint64_t dt = now - c->t_detect;
    st->sen.last_restart_ns[k] = dt;
    char txt[72];
    snprintf(txt, sizeof txt, "%s restarted (pid %d) in %.2f ms", proc_name[k], c->pid, dt / 1e6);
    state_event(st, now, EVT_RESTART, k, c->pid, dt, txt);
    if (k == PROC_GUARDIAN) st->sen.guardian_failsafe = 0;
    printf("sentinel: %s\n", txt);
    fflush(stdout);
}

static void restart(int k, uint64_t now, const char *why) {
    child_t *c = &kids[k];
    char txt[72];
    snprintf(txt, sizeof txt, "%s %s", proc_name[k], why);
    state_event(st, now, EVT_INFO, k, c->pid, 0, txt);
    printf("sentinel: %s\n", txt);
    st->sen.up[k] = 0;
    st->sen.restarts[k]++;
    c->t_detect = now;
    c->restarting = 1;
    if (k == PROC_COPILOT && st->sen.chaos != CHAOS_STORM) st->sen.chaos = CHAOS_NONE;  /* one-shot faults */
    spawn_child(k);
}

static void *reaper(void *arg) {
    (void)arg;
    for (;;) {
        int status;
        pid_t pid = waitpid(-1, &status, 0);
        if (pid > 0) MsgSendPulse(self_coid, PRIO_SENTINEL, PC_CHILD_EXIT, pid);
        else usleep(100000);
    }
    return NULL;
}

int main(int argc, char **argv) {
    char self[256];
    strncpy(self, argv[0], sizeof self - 1);
    strncpy(bindir, argc > 1 ? argv[1] : dirname(self), sizeof bindir - 1);
    snprintf(webdir, sizeof webdir, "%s", argc > 2 ? argv[2] : "/data/vigil/web");

    struct sched_param sp = { .sched_priority = PRIO_SENTINEL };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    shm_unlink(VIGIL_SHM_NAME);
    st = vigil_state_map(1);
    if (!st) { perror("sentinel: shm"); return 1; }
    memset(st, 0, sizeof *st);
    st->magic = VIGIL_MAGIC; st->version = 1;
    st->boot_ns = vigil_now_ns();
    struct utsname u;
    if (uname(&u) == 0) snprintf(st->os, sizeof st->os, "%s %s %s", u.sysname, u.release, u.machine);
    st->ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);

    name_attach_t *att = name_attach(NULL, SENTINEL_NAME, 0);
    if (!att) { perror("name_attach"); return 1; }
    self_coid = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);

    /* 50 ms supervision tick */
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self_coid, PRIO_SENTINEL, PC_TICK, 0);
    timer_t tid;
    timer_create(CLOCK_MONOTONIC, &ev, &tid);
    struct itimerspec its = { { 0, 50000000 }, { 0, 50000000 } };
    timer_settime(tid, 0, &its, NULL);

    pthread_t rt;
    pthread_create(&rt, NULL, reaper, NULL);

    printf("sentinel: %s, %d cpus, launching from %s\n", st->os, st->ncpu, bindir);
    fflush(stdout);
    spawn_child(PROC_DRIVER);
    for (int i = 0; i < 200 && access(VITALS_DEV_ECG, F_OK); i++) usleep(5000);
    spawn_child(PROC_GUARDIAN);
    spawn_child(PROC_COPILOT);
    spawn_child(PROC_GATEWAY);
    state_event(st, vigil_now_ns(), EVT_INFO, -1, 0, 0, "system started");

    union { struct _pulse pulse; uint16_t type; sen_msg_t cmd; char raw[256]; } msg;
    for (;;) {
        int rcvid = MsgReceive(att->chid, &msg, sizeof msg, NULL);
        uint64_t now = vigil_now_ns();
        if (rcvid == -1) continue;
        if (rcvid == 0) {                                     /* pulse */
            switch (msg.pulse.code) {
            case _PULSE_CODE_DISCONNECT: ConnectDetach(msg.pulse.scoid); break;
            case PC_HEARTBEAT: {
                int k = msg.pulse.value.sival_int;
                if (k >= 0 && k < PROC_N) { kids[k].last_hb = now; ready(k, now); }
                break;
            }
            case PC_CHILD_EXIT: {
                pid_t pid = msg.pulse.value.sival_int;
                for (int k = 0; k < PROC_N; k++)
                    if (kids[k].pid == pid) restart(k, now, "exited");
                break;
            }
            case PC_TICK:
                for (int k = 0; k < PROC_N; k++) {
                    child_t *c = &kids[k];
                    if (k == PROC_DRIVER && c->restarting && access(VITALS_DEV_ECG, F_OK) == 0) ready(k, now);
                    if (k == PROC_GATEWAY && c->restarting) ready(k, now);
                    if (!c->watchdog_ns || c->restarting || now - c->last_hb < c->watchdog_ns) continue;
                    if (k == PROC_GUARDIAN) {
                        st->sen.guardian_failsafe = 1;
                        state_event(st, now, EVT_ALARM_ON, -1, PRIO_HIGH, 0,
                                    "GUARDIAN WATCHDOG: failsafe alarm, restarting guardian");
                    }
                    c->last_hb = now;
                    kill(c->pid, SIGKILL);                    /* reaper will report the exit */
                    state_event(st, now, EVT_INFO, k, c->pid, 0, "missed heartbeats -> SIGKILL");
                }
                break;
            default: break;
            }
            continue;
        }
        if (msg.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }
        if (msg.type != SEN_MSG_CMD) { MsgError(rcvid, ENOSYS); continue; }

        char txt[72];
        switch (msg.cmd.cmd) {
        case SEN_CMD_CHAOS:
            if (msg.cmd.arg >= 0 && msg.cmd.arg < CHAOS_N) {
                st->sen.chaos = msg.cmd.arg;
                snprintf(txt, sizeof txt, "chaos requested: %s", chaos_name[msg.cmd.arg]);
                state_event(st, now, EVT_CHAOS, PROC_COPILOT, msg.cmd.arg, 0, txt);
            }
            break;
        case SEN_CMD_NAIVE:
            st->sen.naive = (uint8_t)!!msg.cmd.arg;
            state_event(st, now, EVT_INFO, PROC_GUARDIAN, msg.cmd.arg, 0,
                        msg.cmd.arg ? "ablation ON: guardian demoted to AI priority"
                                    : "ablation OFF: guardian back at priority 70");
            hist_reset(&st->grd.lat);
            break;
        case SEN_CMD_KILL_DRIVER:
            state_event(st, now, EVT_CHAOS, PROC_DRIVER, 0, 0, "driver killed (SIGKILL)");
            kill(kids[PROC_DRIVER].pid, SIGKILL);
            break;
        case SEN_CMD_RESET_STATS:
            hist_reset(&st->grd.lat);
            hist_reset(&st->drv.tick_jitter);
            break;
        }
        MsgReply(rcvid, EOK, NULL, 0);
    }
}
