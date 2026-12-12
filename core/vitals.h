/* Vigil — shared data types. Portable C11, no OS dependencies. */
#ifndef VIGIL_VITALS_H
#define VIGIL_VITALS_H
#include <stdint.h>

#define VIGIL_FS 250            /* samples per second, all channels */
#define VIGIL_PERIOD_NS (1000000000ull / VIGIL_FS)

typedef enum {
    RHY_NSR = 0,        /* normal sinus rhythm */
    RHY_BRADY,          /* sinus bradycardia, ~35 bpm */
    RHY_TACHY,          /* sinus tachycardia, ~138 bpm */
    RHY_AFIB,           /* atrial fibrillation: irregular RR, no P wave */
    RHY_VTACH,          /* ventricular tachycardia: wide QRS, ~185 bpm */
    RHY_VFIB,           /* ventricular fibrillation: chaotic, no QRS */
    RHY_ASYSTOLE,       /* flat line */
    RHY_DETERIORATE,    /* slow sepsis-like drift: HR up, HRV down, SpO2 down, RR up */
    RHY_COUNT
} rhythm_t;

extern const char *const rhythm_name[RHY_COUNT];

/* One acquisition frame (all channels at one instant). */
typedef struct {
    uint64_t seq;           /* monotonically increasing sample number */
    uint64_t t_acq_ns;      /* acquisition timestamp, monotonic ns (set by the driver) */
    float    ecg_mv;        /* ECG lead II, millivolts */
    float    pleth;         /* photoplethysmogram, arbitrary units 0..1 */
    float    resp;          /* respiration (impedance), arbitrary units */
    uint8_t  spo2;          /* oxygen saturation, percent (0 = invalid) */
    uint8_t  lead_off;      /* 1 = ECG electrode detached */
    uint8_t  truth;         /* ground-truth rhythm_t (simulation only; never used by detectors) */
    uint8_t  _pad;
} vitals_sample_t;

/* Alarm conditions raised by the deterministic Guardian. Ordered by IEC 60601-1-8 priority. */
typedef enum {
    ALM_NONE = 0,
    ALM_ASYSTOLE,       /* high */
    ALM_VFIB_VTACH,     /* high */
    ALM_SPO2_CRIT,      /* high: SpO2 < 85 */
    ALM_BRADY,          /* medium: HR < 40 */
    ALM_TACHY,          /* medium: HR > 130 */
    ALM_SPO2_LOW,       /* medium: SpO2 < 90 */
    ALM_LEAD_OFF,       /* low (technical) */
    ALM_SENSOR_FAULT,   /* medium (technical): acquisition driver not delivering data */
    ALM_COUNT
} alarm_t;

typedef enum { PRIO_NONE = 0, PRIO_LOW, PRIO_MEDIUM, PRIO_HIGH } alarm_prio_t;

extern const char *const alarm_name[ALM_COUNT];
extern const alarm_prio_t alarm_prio[ALM_COUNT];

#endif
