#include "features.h"
#include <math.h>
#include <string.h>

const char *const feat_name[FEAT_N] = {
    "hr_mean_30s", "rr_cv_30s", "rmssd_norm_30s", "pnn50_30s",
    "spo2_mean_30s", "spo2_slope_per_min_90s", "hr_slope_per_min_120s", "resp_rate_30s"
};

void feat_init(feat_t *f) {
    memset(f, 0, sizeof *f);
    det_init(&f->det);
}

static float slope(const float *buf, int n_total, int head, int len) {
    /* least-squares slope over the most recent `len` 1 Hz points, units per minute */
    if (len > n_total) len = n_total;
    if (len < 10) return 0;
    double sx = 0, sy = 0, sxx = 0, sxy = 0; int m = 0;
    for (int k = 0; k < len; k++) {
        float y = buf[(head - len + k + FEAT_SEC_MAX) % FEAT_SEC_MAX];
        if (y <= 0) continue;
        double x = k;
        sx += x; sy += y; sxx += x * x; sxy += x * y; m++;
    }
    if (m < 10) return 0;
    double den = m * sxx - sx * sx;
    return den > 0 ? (float)((m * sxy - sx * sy) / den * 60.0) : 0;
}

int feat_step(feat_t *f, const vitals_sample_t *s, float x[FEAT_N]) {
    det_out_t o;
    det_step(&f->det, s, &o);
    f->t = (double)f->n / VIGIL_FS;
    if (o.beat && f->det.nrr > 0) {
        float rr = f->det.rr[(f->det.rri - 1 + DET_RR) % DET_RR];
        f->rr[f->rr_i] = rr; f->rr_t[f->rr_i] = f->t;
        f->rr_i = (f->rr_i + 1) % FEAT_RR_MAX;
        if (f->rr_n < FEAT_RR_MAX) f->rr_n++;
    }
    if (s->spo2 > 0) { f->spo2_acc += s->spo2; f->spo2_cnt++; }
    if ((f->resp_prev < 0 && s->resp >= 0)) f->resp_xc++;
    f->resp_prev = s->resp;
    f->n++;
    if (f->n % VIGIL_FS) return 0;

    /* one-second bookkeeping */
    f->sec_hr[f->sec_i] = o.hr;
    f->sec_spo2[f->sec_i] = f->spo2_cnt ? (float)(f->spo2_acc / f->spo2_cnt) : 0;
    f->resp_cross[f->sec_i] = f->resp_xc;
    f->sec_i = (f->sec_i + 1) % FEAT_SEC_MAX;
    if (f->sec_n < FEAT_SEC_MAX) f->sec_n++;
    f->spo2_acc = 0; f->spo2_cnt = 0; f->resp_xc = 0;
    f->warm++;

    /* RR statistics over the last 30 s */
    double sum = 0, sum2 = 0, ssd = 0; int m = 0, nn50 = 0, md = 0; float prev = 0;
    for (int k = 0; k < f->rr_n; k++) {
        int idx = (f->rr_i - f->rr_n + k + FEAT_RR_MAX) % FEAT_RR_MAX;
        if (f->t - f->rr_t[idx] > 30) continue;
        float rr = f->rr[idx];
        sum += rr; sum2 += rr * rr; m++;
        if (m > 1) { double dd = rr - prev; ssd += dd * dd; md++; if (fabs(dd) > 0.05) nn50++; }
        prev = rr;
    }
    double mean = m ? sum / m : 0;
    double sd = m > 1 ? sqrt(fmax(0, sum2 / m - mean * mean)) : 0;
    x[0] = mean > 0 ? (float)(60.0 / mean) : 0;
    x[1] = mean > 0 ? (float)(sd / mean) : 0;
    x[2] = (md && mean > 0) ? (float)(sqrt(ssd / md) / mean) : 0;
    x[3] = md ? (float)nn50 / md : 0;

    double sp = 0; int spn = 0; int win = f->sec_n < 30 ? f->sec_n : 30, xc = 0;
    for (int k = 0; k < win; k++) {
        int idx = (f->sec_i - 1 - k + FEAT_SEC_MAX) % FEAT_SEC_MAX;
        if (f->sec_spo2[idx] > 0) { sp += f->sec_spo2[idx]; spn++; }
        xc += f->resp_cross[idx];
    }
    x[4] = spn ? (float)(sp / spn) : 0;
    x[5] = slope(f->sec_spo2, f->sec_n, f->sec_i, 90);
    x[6] = slope(f->sec_hr, f->sec_n, f->sec_i, 120);
    x[7] = win ? xc * 60.0f / win : 0;
    return f->warm >= 30;
}
