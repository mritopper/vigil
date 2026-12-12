/* Physiological signal simulator.
 * ECG uses a sum-of-Gaussians beat template (in the spirit of McSharry et al.'s ECGSYN),
 * with per-rhythm RR-interval processes; pleth and SpO2 follow cardiac output. */
#include "sim.h"
#include <math.h>
#include <string.h>

#define DT (1.0 / VIGIL_FS)
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static uint64_t xs(uint64_t *s) {            /* xorshift64* */
    uint64_t x = *s; x ^= x >> 12; x ^= x << 25; x ^= x >> 27; *s = x;
    return x * 2685821657736338717ull;
}
static double uni(sim_t *s) { return (xs(&s->rng) >> 11) * (1.0 / 9007199254740992.0); }
static double gau(sim_t *s) {
    double u = uni(s), v = uni(s);
    if (u < 1e-12) u = 1e-12;
    return sqrt(-2.0 * log(u)) * cos(2.0 * M_PI * v);
}

double sim_target_hr(const sim_t *s) {
    double o = s->hr_offset;
    switch (s->rhythm) {
    case RHY_NSR: return 72 + o;
    case RHY_BRADY: return 35;
    case RHY_TACHY: return 138;
    case RHY_AFIB: return 98 + o;
    case RHY_VTACH: return 185;
    case RHY_DETERIORATE: return 74 + o * (1 - s->drift) + 60 * s->drift;
    default: return 0;
    }
}

static int has_beats(rhythm_t r) { return r != RHY_VFIB && r != RHY_ASYSTOLE; }

static double next_rr(sim_t *s) {
    double hr = sim_target_hr(s), rr;
    double rsa = 0.025 * sin(s->resp_phase);           /* respiratory sinus arrhythmia */
    switch (s->rhythm) {
    case RHY_AFIB:  rr = 0.33 + 0.6 * uni(s); break;    /* irregularly irregular */
    case RHY_VTACH: rr = 60.0 / hr * (1 + 0.01 * gau(s)); break;
    case RHY_TACHY: rr = 60.0 / hr * (1 + 0.012 * gau(s) + rsa * 0.3); break;
    case RHY_BRADY: rr = 60.0 / hr * (1 + 0.04 * gau(s) + rsa); break;
    case RHY_DETERIORATE: {
        double hrv = 0.045 * (1 - s->drift) + 0.006;   /* HRV collapses as patient worsens */
        rr = 60.0 / hr * (1 + hrv * gau(s) + rsa * (1 - s->drift)); break;
    }
    default:        rr = 60.0 / hr * (1 + 0.035 * gau(s) + rsa); break;
    }
    if (rr < 0.25) rr = 0.25;
    return rr;
}

static double g(double dt, double a, double mu, double sig) {
    double x = (dt - mu) / sig;
    return a * exp(-0.5 * x * x);
}

/* ECG contribution of one beat whose R wave is dt seconds away. */
static double beat(double dt, double rr, int wide, int pwave) {
    if (dt < -0.35 || dt > 0.6) return 0;
    double sq = sqrt(rr < 0.3 ? 0.3 : rr > 1.5 ? 1.5 : rr);
    double v = 0;
    if (wide) {
        v += g(dt, 1.35, 0.0, 0.034);
        v += g(dt, -0.55, 0.075, 0.03);
        v += g(dt, -0.35, 0.21, 0.05);
    } else {
        if (pwave) v += g(dt, 0.15, -0.17 * (sq < 1 ? sq : 1), 0.022);
        v += g(dt, -0.12, -0.034, 0.009);
        v += g(dt, 1.10, 0.0, 0.010);
        v += g(dt, -0.25, 0.034, 0.010);
        v += g(dt, 0.30, 0.27 * sq, 0.052);
    }
    return v;
}

static double pulse(double dt, double rr) {   /* pleth pulse following an R wave */
    dt -= 0.18;
    if (dt < 0 || dt > rr + 0.2) return 0;
    return g(dt, 1.0, 0.12, 0.05) + g(dt, 0.35, 0.33, 0.06);
}

void sim_init(sim_t *s, uint64_t seed) {
    memset(s, 0, sizeof *s);
    s->rng = seed ? seed : 0x9E3779B97F4A7C15ull;
    s->rhythm = RHY_NSR;
    s->spo2 = 97.5;
    s->drift_secs = 240;
    s->noise_mv = 0.015;
    s->last_rr = 0.83;
    s->last_r = -0.83;
    s->next_r = 0.1;
    s->next_p = s->last_p = 1;
}

void sim_set_rhythm(sim_t *s, rhythm_t r) {
    if (r >= RHY_COUNT || r == s->rhythm) return;
    int had = has_beats(s->rhythm);
    s->rhythm = r;
    s->drift = 0;
    if (!had && has_beats(r)) s->next_r = s->t + 0.3;
    /* next scheduled beat adopts the new morphology immediately */
    s->next_wide = (r == RHY_VTACH);
    s->next_p = (r != RHY_AFIB && r != RHY_VTACH);
}

void sim_set_lead_off(sim_t *s, int off) { s->lead_off = !!off; }

void sim_step(sim_t *s, vitals_sample_t *o) {
    rhythm_t r = s->rhythm;
    double t = s->t;

    if (r == RHY_DETERIORATE && s->drift < 1) {
        s->drift += DT / s->drift_secs;
        if (s->drift > 1) s->drift = 1;
    }

    /* advance beat schedule */
    if (has_beats(r)) {
        while (t >= s->next_r) {
            s->last_r = s->next_r; s->last_wide = s->next_wide; s->last_p = s->next_p;
            s->last_rr = next_rr(s);
            s->next_r = s->last_r + s->last_rr;
            s->next_wide = (r == RHY_VTACH);
            s->next_p = (r != RHY_AFIB && r != RHY_VTACH);
        }
    }

    double ecg = 0.05 * sin(2 * M_PI * 0.23 * t);            /* baseline wander */
    double perf = 1.0;                                      /* relative perfusion */
    switch (r) {
    case RHY_VFIB:
        for (int k = 0; k < 3; k++) {
            static const double f[3] = {4.3, 5.2, 6.1};
            s->vf_phase[k] += 2 * M_PI * f[k] * DT * (1 + 0.15 * gau(s));
        }
        ecg += (0.35 + 0.15 * sin(2 * M_PI * 0.4 * t)) *
               (sin(s->vf_phase[0]) + 0.7 * sin(s->vf_phase[1]) + 0.5 * sin(s->vf_phase[2]));
        perf = 0.02;
        break;
    case RHY_ASYSTOLE:
        perf = 0.0;
        break;
    default: {
        double rr_next = s->next_r - s->last_r;
        ecg += beat(t - s->last_r, s->last_rr, s->last_wide, s->last_p);
        ecg += beat(t - s->next_r, rr_next, s->next_wide, s->next_p);
        if (r == RHY_AFIB) ecg += 0.045 * sin(2 * M_PI * 6.2 * t + 0.8 * sin(2 * M_PI * 0.7 * t));
        if (r == RHY_VTACH) perf = 0.3;
        break;
    }
    }
    ecg += s->noise_mv * gau(s);

    /* pleth */
    double pl = 0;
    if (has_beats(r)) pl = pulse(t - s->last_r, s->last_rr);
    double pleth = 0.5 + 0.4 * perf * pl + 0.003 * gau(s);

    /* SpO2 first-order dynamics toward a rhythm-dependent target */
    double target = 97.5 + s->spo2_offset, tau = 8;
    switch (r) {
    case RHY_BRADY: target = 94; break;
    case RHY_VTACH: target = 82; tau = 25; break;
    case RHY_VFIB: case RHY_ASYSTOLE: target = 70; tau = 15; break;
    case RHY_DETERIORATE: target = 97.5 + s->spo2_offset * (1 - s->drift) - 11 * s->drift; tau = 5; break;
    default: break;
    }
    s->spo2 += (target - s->spo2) * DT / tau;
    int spo2 = (int)lround(s->spo2 + 0.3 * gau(s));
    if (perf < 0.1) spo2 = 0;                 /* no perfusion -> oximeter reports invalid */
    if (spo2 > 100) spo2 = 100;

    /* respiration */
    double rate = 14;
    if (r == RHY_DETERIORATE) rate = 14 + 14 * s->drift;
    if (r == RHY_VFIB || r == RHY_ASYSTOLE) rate = 0;
    s->resp_phase += 2 * M_PI * rate / 60.0 * DT;
    if (s->resp_phase > 2 * M_PI) s->resp_phase -= 2 * M_PI;

    o->seq = s->n;
    o->t_acq_ns = 0;
    o->ecg_mv = s->lead_off ? 0.0f : (float)ecg;
    o->pleth = (float)pleth;
    o->resp = (float)(rate > 0 ? sin(s->resp_phase) : 0.02 * gau(s));
    o->spo2 = (uint8_t)(spo2 < 0 ? 0 : spo2);
    o->lead_off = (uint8_t)s->lead_off;
    o->truth = (uint8_t)r;
    o->_pad = 0;

    s->n++;
    s->t += DT;
}
