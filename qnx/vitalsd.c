/* vitalsd — acquisition "driver" for Vigil, written as a QNX resource manager.
 *
 *   /dev/vitals/ecg     blocking binary stream of vitals_sample_t; every open() gets its own cursor
 *   /dev/vitals/ctl     write text commands:  echo vtach > /dev/vitals/ctl
 *   /dev/vitals/status  cat for a human-readable snapshot
 *
 * A periodic kernel timer delivers a pulse every 4 ms (250 Hz) at PRIO_TICK. On each tick the
 * driver acquires a sample (here: from the physiological simulator; on real hardware: an ADC),
 * timestamps it, and replies to every reader that is blocked waiting for data. Readers are woken
 * at THEIR OWN priority, so the Guardian (70) runs before the copilot (10) or the UI (8).
 *
 * In a microkernel this driver is just another process: if it crashes, the kernel and every other
 * process keep running, the Guardian raises a SENSOR FAULT, and the sentinel restarts it. */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>

struct vocb;
#define IOFUNC_OCB_T struct vocb
#include <sys/iofunc.h>
#include <sys/dispatch.h>

#include "vigil_qnx.h"
#include "../core/sim.h"

struct vocb {
    iofunc_ocb_t hdr;       /* must be first */
    uint64_t     next_seq;  /* per-reader cursor into the sample ring */
};

#define RING 2048
#define MAX_WAITERS 32
static vitals_sample_t ring[RING];
static uint64_t head;                         /* seq of the next sample to be written */
static struct { int rcvid; struct vocb *ocb; size_t maxbytes; } waiters[MAX_WAITERS];
static int nwait;

static iofunc_attr_t a_ecg, a_ctl, a_status;
static iofunc_mount_t vmount;
static sim_t sim;
static vigil_state_t *st;
static uint64_t t_last, ticks;

static IOFUNC_OCB_T *ocb_calloc(resmgr_context_t *ctp, IOFUNC_ATTR_T *attr) {
    (void)ctp;
    struct vocb *o = calloc(1, sizeof *o);
    if (o) o->next_seq = head;                /* new readers start at "now" */
    if (o && attr == &a_ecg && st) st->drv.readers++;
    return o;
}
static void ocb_free(IOFUNC_OCB_T *o) {
    if (o->hdr.attr == &a_ecg && st && st->drv.readers) st->drv.readers--;
    free(o);
}
static iofunc_funcs_t ocb_funcs = { .nfuncs = _IOFUNC_NFUNCS, .ocb_calloc = ocb_calloc, .ocb_free = ocb_free };

/* Reply with as many queued samples as fit; returns 0 if nothing was available. */
static int reply_samples(int rcvid, struct vocb *o, size_t maxbytes) {
    if (head == o->next_seq) return 0;
    if (head - o->next_seq > RING) {          /* reader fell more than a ring behind */
        o->next_seq = head - RING / 2;
        if (st) st->drv.overruns++;
    }
    size_t max = maxbytes / sizeof(vitals_sample_t);
    if (max == 0) { MsgError(rcvid, EINVAL); return 1; }
    uint64_t n = head - o->next_seq;
    if (n > max) n = max;
    if (n > 256) n = 256;
    uint64_t s = o->next_seq % RING, first = n < RING - s ? n : RING - s;
    iov_t iov[2];
    int parts = 1;
    SETIOV(&iov[0], &ring[s], first * sizeof(vitals_sample_t));
    if (n > first) { SETIOV(&iov[1], &ring[0], (n - first) * sizeof(vitals_sample_t)); parts = 2; }
    o->next_seq += n;
    MsgReplyv(rcvid, (long)(n * sizeof(vitals_sample_t)), iov, parts);
    return 1;
}

static int status_text(char *buf, size_t len) {
    return snprintf(buf, len,
        "vitalsd: %s rhythm=%s lead=%s spo2=%u\n"
        "samples=%llu readers=%u overruns=%llu blocked_readers=%d\n"
        "tick jitter: p50=%lluus p99=%lluus max=%lluus\n",
        "QNX resource manager", rhythm_name[sim.rhythm], sim.lead_off ? "OFF" : "on",
        (unsigned)lround(sim.spo2), (unsigned long long)head, st ? st->drv.readers : 0,
        (unsigned long long)(st ? st->drv.overruns : 0), nwait,
        (unsigned long long)(st ? hist_pct(&st->drv.tick_jitter, .5) / 1000 : 0),
        (unsigned long long)(st ? hist_pct(&st->drv.tick_jitter, .99) / 1000 : 0),
        (unsigned long long)(st ? st->drv.tick_jitter.max_ns / 1000 : 0));
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    int nonblock = 0, status;
    if ((status = iofunc_read_verify(ctp, msg, (void *)ocb, &nonblock)) != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    if (ocb->hdr.attr == &a_status) {
        char buf[512];
        int len = status_text(buf, sizeof buf);
        off_t off = ocb->hdr.offset;
        size_t n = off >= len ? 0 : (size_t)(len - off);
        if (n > msg->i.nbytes) n = msg->i.nbytes;
        MsgReply(ctp->rcvid, (long)n, buf + off, n);
        ocb->hdr.offset += (off_t)n;
        return _RESMGR_NOREPLY;
    }

    if (reply_samples(ctp->rcvid, ocb, msg->i.nbytes)) return _RESMGR_NOREPLY;
    if (nonblock) return EAGAIN;
    if (nwait >= MAX_WAITERS) return EBUSY;
    waiters[nwait].rcvid = ctp->rcvid;        /* park the client; reply on the next tick */
    waiters[nwait].ocb = ocb;
    waiters[nwait].maxbytes = msg->i.nbytes;
    nwait++;
    return _RESMGR_NOREPLY;
}

static void drop_waiter(int i) { waiters[i] = waiters[--nwait]; }

static void command(const char *c) {
    static const struct { const char *k; rhythm_t r; } map[] = {
        {"nsr", RHY_NSR}, {"normal", RHY_NSR}, {"brady", RHY_BRADY}, {"tachy", RHY_TACHY},
        {"afib", RHY_AFIB}, {"vtach", RHY_VTACH}, {"vfib", RHY_VFIB}, {"asystole", RHY_ASYSTOLE},
        {"deteriorate", RHY_DETERIORATE},
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (!strncmp(c, map[i].k, strlen(map[i].k))) {
            sim_set_rhythm(&sim, map[i].r);
            if (map[i].r == RHY_DETERIORATE) sim.drift_secs = 150;
            return;
        }
    if (!strncmp(c, "lead off", 8)) sim_set_lead_off(&sim, 1);
    else if (!strncmp(c, "lead on", 7)) sim_set_lead_off(&sim, 0);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
    int status;
    if ((status = iofunc_write_verify(ctp, msg, (void *)ocb, NULL)) != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    if (ocb->hdr.attr != &a_ctl) return EBADF;
    size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    char buf[128];
    size_t n = nbytes < sizeof buf - 1 ? nbytes : sizeof buf - 1;
    if (resmgr_msgread(ctp, buf, n, sizeof(msg->i)) < 0) return errno;
    buf[n] = 0;
    for (char *p = buf; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
    command(buf);
    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    return _RESMGR_NPARTS(0);
}

static int io_close_ocb(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb) {
    for (int i = 0; i < nwait; i++)
        if (waiters[i].ocb == ocb) { MsgError(waiters[i].rcvid, EBADF); drop_waiter(i--); }
    return iofunc_close_ocb_default(ctp, reserved, (void *)ocb);
}

/* A blocked reader was signalled / killed: release it with EINTR. */
static int io_unblock(resmgr_context_t *ctp, io_pulse_t *msg, RESMGR_OCB_T *ocb) {
    (void)ocb;
    int rcvid = msg->value.sival_int;
    for (int i = 0; i < nwait; i++)
        if (waiters[i].rcvid == rcvid || waiters[i].rcvid == ctp->rcvid) {
            MsgError(waiters[i].rcvid, EINTR); drop_waiter(i); break;
        }
    return _RESMGR_NOREPLY;
}

static int on_tick(message_context_t *ctp, int code, unsigned flags, void *handle) {
    (void)ctp; (void)code; (void)flags; (void)handle;
    uint64_t now = vigil_now_ns();
    if (ticks && st) {                        /* jitter = |actual interval - 4 ms| */
        uint64_t dt = now - t_last;
        hist_add(&st->drv.tick_jitter, dt > VIGIL_PERIOD_NS ? dt - VIGIL_PERIOD_NS : VIGIL_PERIOD_NS - dt, 0);
    }
    t_last = now;
    ticks++;

    vitals_sample_t *s = &ring[head % RING];
    sim_step(&sim, s);
    s->seq = head;
    s->t_acq_ns = now;                        /* acquisition timestamp */
    head++;

    for (int i = 0; i < nwait; ) {            /* wake every parked reader */
        if (reply_samples(waiters[i].rcvid, waiters[i].ocb, waiters[i].maxbytes)) drop_waiter(i);
        else i++;
    }
    if (st) {
        st->drv.produced = head;
        st->drv.rhythm = (uint8_t)sim.rhythm;
        st->drv.lead_off = (uint8_t)sim.lead_off;
        st->drv.spo2 = s->spo2;
    }
    return 0;
}

int main(int argc, char **argv) {
    uint64_t seed = argc > 1 ? strtoull(argv[1], NULL, 0) : (uint64_t)time(NULL);
    sim_init(&sim, seed);
    st = vigil_state_map(1);
    if (!st) perror("vitalsd: shm");

    dispatch_t *dpp = dispatch_create();
    if (!dpp) { perror("dispatch_create"); return 1; }

    resmgr_connect_funcs_t cf;
    resmgr_io_funcs_t iof;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.read = io_read;
    iof.write = io_write;
    iof.close_ocb = io_close_ocb;
    iof.unblock = io_unblock;

    resmgr_attr_t ra;
    memset(&ra, 0, sizeof ra);
    ra.nparts_max = 2;
    ra.msg_max_size = 2048;

    memset(&vmount, 0, sizeof vmount);
    vmount.funcs = &ocb_funcs;
    iofunc_attr_init(&a_ecg, S_IFCHR | 0444, NULL, NULL);
    iofunc_attr_init(&a_ctl, S_IFCHR | 0666, NULL, NULL);
    iofunc_attr_init(&a_status, S_IFCHR | 0444, NULL, NULL);
    a_ecg.mount = a_ctl.mount = a_status.mount = &vmount;

    if (resmgr_attach(dpp, &ra, VITALS_DEV_ECG, _FTYPE_ANY, 0, &cf, &iof, &a_ecg) == -1 ||
        resmgr_attach(dpp, &ra, VITALS_DEV_CTL, _FTYPE_ANY, 0, &cf, &iof, &a_ctl) == -1 ||
        resmgr_attach(dpp, &ra, VITALS_DEV_STATUS, _FTYPE_ANY, 0, &cf, &iof, &a_status) == -1) {
        perror("resmgr_attach (run as root)");
        return 1;
    }

    /* 250 Hz acquisition timer -> pulse into our own dispatch loop */
    int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_tick, NULL);
    int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, PRIO_TICK, code, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) { perror("timer_create"); return 1; }
    struct itimerspec its = { { 0, VIGIL_PERIOD_NS }, { 0, VIGIL_PERIOD_NS } };
    timer_settime(tid, 0, &its, NULL);

    printf("vitalsd: serving %s, %s, %s at %d Hz\n", VITALS_DEV_ECG, VITALS_DEV_CTL, VITALS_DEV_STATUS, VIGIL_FS);
    fflush(stdout);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if (!(ctp = dispatch_block(ctp))) { perror("dispatch_block"); return 1; }
        dispatch_handler(ctp);
    }
}
