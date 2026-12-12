/* Guardian detection core: deterministic, allocation-free, O(1) per sample.
 * QRS detection follows the Pan-Tompkins pipeline (derivative -> square -> moving-window
 * integration -> adaptive threshold); alarm rules are simple, auditable thresholds. */
#ifndef VIGIL_DETECT_H
#define VIGIL_DETECT_H
#include "vitals.h"

#define DET_MWI 30          /* moving-window integration length, samples (120 ms) */
#define DET_RR 8

typedef struct {
    float    hr;            /* bpm, 0 if unknown */
    uint32_t active;        /* bitmask (1u << alarm_t) of currently active alarms */
    uint32_t raised;        /* alarms that became active on this sample */
    uint32_t cleared;       /* alarms that cleared on this sample */
    int      beat;          /* 1 if a QRS complex was confirmed on this sample */
    int      beat_wide;
    uint64_t beat_seq;      /* sample index of that QRS onset */
} det_out_t;

typedef struct {
    uint64_t n;
    float    x[5];
    float    win[DET_MWI]; int wi; float wsum;
    float    mwi;
    float    spki, npki, thr, learn_max, learn_sum;
    int      above, width; float peak; uint64_t cross_n;
    uint64_t last_beat_n; int have_beat;
    float    rr[DET_RR]; uint8_t wide[DET_RR]; int nrr, rri;
    uint8_t  fib_hist;       /* bit history: complex i was a fibrillatory run */
    float    hr;
    uint32_t active;
    uint64_t since[32];     /* sample index at which each condition became continuously true */
    uint64_t false_since[32];
    int      lead_off_prev;
    uint64_t ecg_valid_since;
} detect_t;

void  det_init(detect_t *d);
void  det_step(detect_t *d, const vitals_sample_t *s, det_out_t *out);
float det_mwi(const detect_t *d);      /* integrated energy (for plotting / tests) */
int   det_wide_threshold(void);
#endif
