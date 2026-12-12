/* Host-side regression test for the simulator + Guardian detector.
 * For each rhythm: 20 s of NSR, then switch; report HR, QRS width, time-to-alarm, false alarms. */
#include "sim.h"
#include "detect.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const alarm_t expect[RHY_COUNT] = {
    ALM_NONE, ALM_BRADY, ALM_TACHY, ALM_NONE, ALM_VFIB_VTACH, ALM_VFIB_VTACH, ALM_ASYSTOLE, ALM_SPO2_LOW
};

int main(int argc, char **argv) {
    int verbose = argc > 1 && !strcmp(argv[1], "-v");
    int fails = 0;
    for (int seed = 1; seed <= 5; seed++)
    for (int r = 0; r < RHY_COUNT; r++) {
        sim_t s; detect_t d; vitals_sample_t v; det_out_t o;
        sim_init(&s, (uint64_t)seed * 7919 + r);
        det_init(&d);
        double pre = 20, post = (r == RHY_DETERIORATE) ? 260 : 25;
        int n_pre = (int)(pre * VIGIL_FS), n = (int)((pre + post) * VIGIL_FS);
        uint32_t false_alarms = 0; double t_alarm = -1;
        int beats = 0; (void)beats; int wsum_pre = 0, nb_pre = 0, wsum_post = 0, nb_post = 0;
        float hr_end = 0;
        for (int i = 0; i < n; i++) {
            if (i == n_pre) sim_set_rhythm(&s, (rhythm_t)r);
            sim_step(&s, &v);
            det_step(&d, &v, &o);
            if (o.beat) {
                beats++;
                if (i < n_pre) { wsum_pre += d.width; nb_pre++; }
                else { wsum_post += d.width; nb_post++; }
            }
            if (i < n_pre && o.raised) false_alarms |= o.raised;
            if (i >= n_pre && t_alarm < 0 && expect[r] && (o.raised & (1u << expect[r])))
                t_alarm = (i - n_pre) / (double)VIGIL_FS;
            if (i >= n_pre && (alarm_t)r != expect[r] && o.raised && verbose)
                for (int a = 1; a < ALM_COUNT; a++) if (o.raised & (1u << a))
                    printf("    [%s] t=%.1fs raised %s\n", rhythm_name[r], (i - n_pre) / (double)VIGIL_FS, alarm_name[a]);
            hr_end = o.hr;
        }
        int ok = !false_alarms && (expect[r] == ALM_NONE ? !(d.active & ~0u) || r == RHY_DETERIORATE : t_alarm >= 0);
        if (r == RHY_NSR || r == RHY_AFIB) ok = !false_alarms && d.active == 0;
        if (!ok) fails++;
        if (verbose || !ok)
            printf("%-4s seed%d %-11s target=%5.1f hr_end=%5.1f width pre=%4.1f post=%4.1f  t_alarm=%6.2fs  false=0x%x active=0x%x\n",
                   ok ? "ok" : "FAIL", seed, rhythm_name[r], sim_target_hr(&s), hr_end,
                   nb_pre ? (double)wsum_pre / nb_pre : 0, nb_post ? (double)wsum_post / nb_post : 0,
                   t_alarm, false_alarms, d.active);
    }
    printf("%s (%d failures)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails != 0;
}
