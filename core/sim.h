/* Physiological signal simulator: ECG (Gaussian-wave beat model), pleth, respiration, SpO2.
 * Deterministic for a given seed so tests and benchmarks are reproducible. */
#ifndef VIGIL_SIM_H
#define VIGIL_SIM_H
#include "vitals.h"

typedef struct {
    uint64_t rng;
    uint64_t n;             /* sample index */
    rhythm_t rhythm;
    double   t;             /* seconds */
    double   last_r, next_r;/* times of the previous / next R wave */
    double   last_rr;
    int      last_wide, next_wide;
    int      last_p, next_p;
    double   spo2;          /* continuous SpO2 estimate */
    double   resp_phase;
    double   vf_phase[3];
    double   drift;         /* 0..1 progress for RHY_DETERIORATE */
    double   drift_secs;    /* seconds to reach full deterioration */
    double   noise_mv;
    int      lead_off;
    double   hr_offset;     /* per-patient baseline variation (bpm) */
    double   spo2_offset;   /* per-patient baseline variation (%) */
} sim_t;

void sim_init(sim_t *s, uint64_t seed);
void sim_set_rhythm(sim_t *s, rhythm_t r);
void sim_set_lead_off(sim_t *s, int off);
void sim_step(sim_t *s, vitals_sample_t *out);   /* advance one sample (1/VIGIL_FS s) */

/* Parameters the simulator is currently using (exposed for tests / UI). */
double sim_target_hr(const sim_t *s);
#endif
