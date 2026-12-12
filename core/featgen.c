/* Generate a labelled training set for the copilot from the simulator.
 * Usage: featgen <runs> <seed>  > features.csv
 * Labels: 0 = stable, 1 = atrial fibrillation, 2 = deteriorating (early, drift >= 0.06).
 * Each run simulates a different "patient" (baseline HR / SpO2 offsets, deterioration speed). */
#include "sim.h"
#include "features.h"
#include <stdio.h>
#include <stdlib.h>

static uint64_t rs;
static double ur(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (rs >> 11) * (1.0 / 9007199254740992.0); }

int main(int argc, char **argv) {
    int runs = argc > 1 ? atoi(argv[1]) : 600;
    rs = argc > 2 ? strtoull(argv[2], 0, 10) : 12345;
    printf("run");
    for (int i = 0; i < FEAT_N; i++) printf(",%s", feat_name[i]);
    printf(",label,drift\n");
    for (int run = 0; run < runs; run++) {
        sim_t s; feat_t f; vitals_sample_t v; float x[FEAT_N];
        sim_init(&s, rs + run * 104729ull);
        feat_init(&f);
        s.hr_offset = -12 + 30 * ur();
        s.spo2_offset = -2.5 + 4 * ur();
        double u = ur();
        rhythm_t r = u < 0.35 ? RHY_NSR : u < 0.55 ? RHY_AFIB : u < 0.65 ? RHY_TACHY :
                     u < 0.70 ? RHY_BRADY : RHY_DETERIORATE;
        int warm = 30 * VIGIL_FS, total = (int)((30 + 300) * VIGIL_FS);
        for (int i = 0; i < total; i++) {
            if (i == warm) { sim_set_rhythm(&s, r); s.drift_secs = 150 + 450 * ur(); }
            sim_step(&s, &v);
            if (!feat_step(&f, &v, x)) continue;
            if ((i / VIGIL_FS) % 2) continue;                 /* every 2 s */
            int label;
            /* AF onset windows are ambiguous; abrupt sinus rate steps are NOT deterioration */
            if (r == RHY_AFIB && i >= warm && i < warm + 20 * VIGIL_FS) continue;
            if (r == RHY_AFIB) label = i < warm ? 0 : 1;
            else if (r == RHY_DETERIORATE) {
                if (i < warm || s.drift < 0.03) label = 0;
                else if (s.drift >= 0.06) label = 2;
                else continue;                                /* ambiguous onset: unlabeled */
            } else label = 0;
            printf("%d", run);
            for (int k = 0; k < FEAT_N; k++) printf(",%.5f", x[k]);
            printf(",%d,%.4f\n", label, s.drift);
        }
    }
    return 0;
}
