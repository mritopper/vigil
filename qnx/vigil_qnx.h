/* Vigil — QNX-side shared definitions. */
#ifndef VIGIL_QNX_H
#define VIGIL_QNX_H
#include <stdint.h>
#include <sys/iomsg.h>
#include "../core/state.h"

#define VITALS_DEV_ECG    "/dev/vitals/ecg"     /* binary stream of vitals_sample_t (blocking reads) */
#define VITALS_DEV_CTL    "/dev/vitals/ctl"     /* write text commands: "vtach", "lead off", ... */
#define VITALS_DEV_STATUS "/dev/vitals/status"  /* read a human-readable snapshot */
#define SENTINEL_NAME     "vigil/sentinel"      /* name_attach() name of the supervisor */

/* Priorities (QNX: 1..255; unprivileged processes are capped at 63 by default). */
#define PRIO_TICK       72      /* driver acquisition timer pulse */
#define PRIO_GUARDIAN   70      /* safety path: above anything an unprivileged process can reach */
#define PRIO_SENTINEL   65
#define PRIO_HEARTBEAT  65      /* pulses to sentinel */
#define PRIO_COPILOT    10      /* AI: best-effort */
#define PRIO_COPILOT_HB 60      /* copilot heartbeats: must stay <= 63, it has dropped PROCMGR_AID_PRIORITY */
#define PRIO_GATEWAY    12      /* UI / telemetry: above the AI so the screen stays live, far below safety */

/* Pulse codes delivered to the sentinel's channel. */
#define PC_HEARTBEAT    (_PULSE_CODE_MINAVAIL + 1)   /* value = PROC_* */
#define PC_CHILD_EXIT   (_PULSE_CODE_MINAVAIL + 2)   /* value = pid */
#define PC_TICK         (_PULSE_CODE_MINAVAIL + 3)

/* Messages to the sentinel (above the _IO_* range). */
#define SEN_MSG_CMD     (_IO_MAX + 0x40)
typedef struct {
    uint16_t type;          /* SEN_MSG_CMD */
    uint16_t cmd;           /* SEN_CMD_* */
    int32_t  arg;
} sen_msg_t;
enum { SEN_CMD_CHAOS = 1, SEN_CMD_NAIVE, SEN_CMD_KILL_DRIVER, SEN_CMD_RESET_STATS };

#define GUARDIAN_DEADLINE_NS 2000000ull   /* 2 ms acquisition->decision budget (sample period is 4 ms) */
#define GUARDIAN_WATCHDOG_NS 300000000ull
#define COPILOT_WATCHDOG_NS  3000000000ull

vigil_state_t *vigil_state_map(int create);
int sentinel_connect(void);   /* name_open() with retry; returns coid or -1 */
#endif
