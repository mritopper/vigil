#include "detect.h"
#include <string.h>

#define FS VIGIL_FS
#define REFRACTORY (FS / 5)          /* 200 ms */
#define LEARN (2 * FS)
#define THR_FLOOR 150.0f             /* (mV/s)^2: below this is noise, never a beat */
#define WIDE_SAMPLES 30              /* above-threshold run length that marks a wide QRS */
#define FIB_SAMPLES 75               /* >300 ms of continuous energy: disorganised (fibrillatory) activity */

/* alarm timing, in samples */
#define S(sec) ((uint64_t)((sec) * FS))
#define ASYSTOLE_GAP   S(4.0)
#define CLEAR_HOLD     S(2.0)

int det_wide_threshold(void) { return WIDE_SAMPLES; }

void det_init(detect_t *d) {
    memset(d, 0, sizeof *d);
    for (int i = 0; i < 32; i++) d->since[i] = UINT64_MAX;
}

float det_mwi(const detect_t *d) { return d->mwi; }

static void reset_qrs(detect_t *d) {
    memset(d->x, 0, sizeof d->x);
    memset(d->win, 0, sizeof d->win);
    d->wsum = 0; d->wi = 0; d->mwi = 0;
    d->spki = d->npki = d->thr = d->learn_max = d->learn_sum = 0;
    d->above = 0; d->have_beat = 0; d->nrr = 0; d->fib_hist = 0; d->rri = 0; d->hr = 0;
    d->ecg_valid_since = d->n;
}

/* returns 1 and fills width when a QRS is confirmed */
static int qrs_step(detect_t *d, float ecg, int *width, uint64_t *onset) {
    /* five-point derivative, mV/s */
    memmove(d->x + 1, d->x, 4 * sizeof(float));
    d->x[0] = ecg;
    float der = (2 * d->x[0] + d->x[1] - d->x[3] - 2 * d->x[4]) * (FS / 8.0f);
    float sq = der * der;
    d->wsum += sq - d->win[d->wi];
    d->win[d->wi] = sq;
    d->wi = (d->wi + 1) % DET_MWI;
    float m = d->wsum / DET_MWI;
    if (m < 0) m = 0;
    d->mwi = m;

    uint64_t k = d->n - d->ecg_valid_since;
    if (k < LEARN) {                       /* learning phase */
        if (m > d->learn_max) d->learn_max = m;
        d->learn_sum += m;
        if (k == LEARN - 1) {
            d->spki = 0.5f * d->learn_max;
            d->npki = 0.5f * d->learn_sum / LEARN;
        }
        return 0;
    }

    d->thr = d->npki + 0.25f * (d->spki - d->npki);
    if (d->thr < THR_FLOOR) d->thr = THR_FLOOR;

    /* no beat for a while: let the signal estimate decay (searchback-lite) */
    if (d->have_beat ? (d->n - d->last_beat_n > S(1.6)) : (k > LEARN + S(1.6)))
        d->spki *= 0.996f;

    if (!d->above) {
        int refractory_ok = !d->have_beat || (d->n - d->last_beat_n >= REFRACTORY);
        if (m > d->thr && refractory_ok) {
            d->above = 1; d->peak = m; d->cross_n = d->n; d->width = 0;
        } else {
            d->npki = 0.998f * d->npki + 0.002f * m;
        }
        return 0;
    }
    d->width++;
    if (m > d->peak) d->peak = m;
    if (m > 0.5f * d->thr && d->width < FS) return 0;
    /* fell back below threshold: confirm QRS */
    d->above = 0;
    d->spki = 0.125f * d->peak + 0.875f * d->spki;
    *width = d->width;
    *onset = d->cross_n;
    return 1;
}

static float mean_hr(const detect_t *d, int n) {
    if (d->nrr < n) n = d->nrr;
    if (n <= 0) return 0;
    float s = 0;
    for (int i = 0; i < n; i++) s += d->rr[(d->rri - 1 - i + DET_RR) % DET_RR];
    return 60.0f / (s / n);
}
static int wide_count(const detect_t *d, int n) {
    if (d->nrr < n) n = d->nrr;
    int c = 0;
    for (int i = 0; i < n; i++) c += d->wide[(d->rri - 1 - i + DET_RR) % DET_RR];
    return c;
}

/* condition held continuously for `hold` samples? */
static int held(detect_t *d, alarm_t a, int cond, uint64_t hold) {
    if (!cond) { d->since[a] = UINT64_MAX; return 0; }
    if (d->since[a] == UINT64_MAX) d->since[a] = d->n;
    return d->n - d->since[a] >= hold;
}

void det_step(detect_t *d, const vitals_sample_t *s, det_out_t *o) {
    memset(o, 0, sizeof *o);
    int lead_off = s->lead_off;
    if (d->lead_off_prev && !lead_off) reset_qrs(d);
    if (d->n == 0) d->ecg_valid_since = 0;
    d->lead_off_prev = lead_off;

    int width = 0; uint64_t onset = 0;
    if (!lead_off && qrs_step(d, s->ecg_mv, &width, &onset)) {
        int wide = width >= WIDE_SAMPLES;
        d->fib_hist = (uint8_t)((d->fib_hist << 1) | (width >= FIB_SAMPLES));
        if (d->have_beat) {
            float rr = (float)(onset - d->last_beat_n) / FS;
            d->rr[d->rri] = rr; d->wide[d->rri] = (uint8_t)wide;
            d->rri = (d->rri + 1) % DET_RR;
            if (d->nrr < DET_RR) d->nrr++;
        }
        d->have_beat = 1;
        d->last_beat_n = onset;
        o->beat = 1; o->beat_wide = wide; o->beat_seq = s->seq - (d->n - onset);
    }

    /* heart rate: average of last 4 RR; decays to 0 if beats stop */
    float hr = mean_hr(d, 4);
    if (d->have_beat && d->n - d->last_beat_n > S(3)) {
        float gap_hr = 60.0f * FS / (float)(d->n - d->last_beat_n);
        if (gap_hr < hr) hr = gap_hr;
        if (d->n - d->last_beat_n > S(6)) hr = 0;
    }
    if (lead_off) hr = 0;
    d->hr = hr;
    o->hr = hr;

    /* ---- alarm conditions ---- */
    uint32_t want = 0;
    int ecg_ok = !lead_off && (d->n - d->ecg_valid_since) >= LEARN;
    uint64_t gap = d->have_beat ? d->n - d->last_beat_n : d->n - d->ecg_valid_since;

    if (held(d, ALM_LEAD_OFF, lead_off, S(0.5))) want |= 1u << ALM_LEAD_OFF;
    if (held(d, ALM_ASYSTOLE, ecg_ok && gap >= ASYSTOLE_GAP, 0)) want |= 1u << ALM_ASYSTOLE;

    float hr4 = mean_hr(d, 4), hr6 = mean_hr(d, 6);
    int vt = ecg_ok && d->nrr >= 4 && gap < S(1.5) &&
             ((hr4 > 150 && wide_count(d, 4) >= 3) || (d->nrr >= 6 && hr6 > 230));
    /* VF: >=2 of the last 3 complexes are disorganised runs of energy, still ongoing */
    int fib3 = ((d->fib_hist & 1) + ((d->fib_hist >> 1) & 1) + ((d->fib_hist >> 2) & 1));
    if (ecg_ok && fib3 >= 2 && (gap < S(2) || d->above)) vt = 1;
    if (held(d, ALM_VFIB_VTACH, vt, 0)) want |= 1u << ALM_VFIB_VTACH;

    int lethal = (want | d->active) & ((1u << ALM_ASYSTOLE) | (1u << ALM_VFIB_VTACH));
    int brady = ecg_ok && d->nrr >= 3 && hr > 0 && hr < 40 && !lethal;
    if (held(d, ALM_BRADY, brady, S(2))) want |= 1u << ALM_BRADY;
    int tachy = ecg_ok && d->nrr >= 4 && hr4 > 130 && !vt && !lethal;
    if (held(d, ALM_TACHY, tachy, S(5))) want |= 1u << ALM_TACHY;

    int sp = s->spo2;
    if (held(d, ALM_SPO2_CRIT, sp > 0 && sp < 85, S(5))) want |= 1u << ALM_SPO2_CRIT;
    if (held(d, ALM_SPO2_LOW, sp > 0 && sp < 90, S(10))) want |= 1u << ALM_SPO2_LOW;

    /* raise immediately; clear only after the condition has been gone for CLEAR_HOLD */
    uint32_t raised = want & ~d->active, cleared = 0;
    for (int a = 1; a < ALM_COUNT; a++) {
        uint32_t b = 1u << a;
        if (want & b) { d->false_since[a] = 0; continue; }
        if (!(d->active & b)) continue;
        if (!d->false_since[a]) d->false_since[a] = d->n + 1;
        if (d->n + 1 - d->false_since[a] >= CLEAR_HOLD) { cleared |= b; d->false_since[a] = 0; }
    }
    d->active = (d->active | raised) & ~cleared;
    o->active = d->active; o->raised = raised; o->cleared = cleared;
    d->n++;
}
