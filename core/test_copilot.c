/* Copilot evaluation on unseen simulated patients:
 *  - early-warning lead time vs the Guardian's first threshold alarm (deterioration)
 *  - time to flag AF (Guardian has no AF rule by design)
 *  - false advisories during 10 minutes of stable rhythms */
#include "sim.h"
#include "detect.h"
#include "features.h"
#include "model.h"
#include <stdio.h>
#include <stdlib.h>

typedef struct { double t_cop, t_guard; int false_adv; } res_t;

static res_t run(uint64_t seed, rhythm_t r, double drift_secs, double hr_off, double sp_off, double secs) {
    sim_t s; detect_t d; feat_t f; advisor_t a; vitals_sample_t v; det_out_t o; float x[FEAT_N], p[COP_N];
    sim_init(&s, seed); det_init(&d); feat_init(&f); advisor_init(&a);
    s.hr_offset = hr_off; s.spo2_offset = sp_off;
    res_t R = { -1, -1, 0 };
    int warm = 60 * VIGIL_FS, n = warm + (int)(secs * VIGIL_FS);
    for (int i = 0; i < n; i++) {
        if (i == warm) { sim_set_rhythm(&s, r); s.drift_secs = drift_secs; }
        sim_step(&s, &v);
        det_step(&d, &v, &o);
        if (i >= warm && R.t_guard < 0 && o.raised) R.t_guard = (i - warm) / (double)VIGIL_FS;
        if (feat_step(&f, &v, x)) {
            model_predict(x, p);
            advisor_update(&a, p);
            int want = r == RHY_AFIB ? COP_AFIB : r == RHY_DETERIORATE ? COP_DETERIORATING : COP_STABLE;
            if (a.cls != COP_STABLE && (i < warm || a.cls != want)) R.false_adv = 1;
            if (i >= warm && R.t_cop < 0 && a.cls == want && want != COP_STABLE) R.t_cop = (i - warm) / (double)VIGIL_FS;
        }
    }
    return R;
}

int main(void) {
    uint64_t rs = 424242;
    #define UR() (rs ^= rs << 13, rs ^= rs >> 7, rs ^= rs << 17, (rs >> 11) * (1.0 / 9007199254740992.0))
    double lead_sum = 0; int nlead = 0, miss = 0, fa = 0, nstable = 0;
    printf("deterioration onset -> copilot advisory vs first guardian alarm\n");
    for (int k = 0; k < 24; k++) {
        double ds = 180 + 420 * UR(), ho = -10 + 25 * UR(), so = -2 + 3.5 * UR();
        res_t R = run(900000 + k, RHY_DETERIORATE, ds, ho, so, ds + 60);
        if (R.t_cop < 0 || R.t_guard < 0) { miss++; printf("  MISS drift=%3.0fs cop=%.0f guard=%.0f\n", ds, R.t_cop, R.t_guard); continue; }
        lead_sum += R.t_guard - R.t_cop; nlead++;
        if (R.false_adv) { fa++; printf("  false advisory on DETERIORATE seed %d\n", k); }
        if (k < 8) printf("  drift %3.0fs: copilot %5.0fs  guardian %5.0fs  lead %+5.0fs\n", ds, R.t_cop, R.t_guard, R.t_guard - R.t_cop);
    }
    printf("mean lead time %.0f s (%.1f min) over %d patients, %d missed\n", lead_sum / nlead, lead_sum / nlead / 60, nlead, miss);
    double af = 0; int naf = 0, afmiss = 0;
    for (int k = 0; k < 12; k++) {
        res_t R = run(800000 + k, RHY_AFIB, 300, -10 + 25 * UR(), 0, 120);
        if (R.t_cop < 0) afmiss++; else { af += R.t_cop; naf++; }
        if (R.false_adv) { fa++; printf("  false advisory on AFIB seed %d\n", k); }
    }
    printf("AF flagged in %.0f s on average (%d/%d), guardian has no AF rule\n", naf ? af / naf : -1, naf, naf + afmiss);
    rhythm_t st[3] = { RHY_NSR, RHY_TACHY, RHY_BRADY };
    for (int k = 0; k < 18; k++) {
        double ho = -10 + 25 * UR(), so = -2 + 3.5 * UR();
        res_t R = run(700000 + k, st[k % 3], 300, ho, so, 600);
        nstable++; if (R.false_adv) { fa++; printf("  false advisory on %s seed %d\n", rhythm_name[st[k % 3]], k); }
    }
    printf("false advisories: %d (stable runs: %d x 10 min)\n", fa, nstable);
    return 0;
}
