/* Trend features for the AI copilot, computed once per second from beats + vitals. */
#ifndef VIGIL_FEATURES_H
#define VIGIL_FEATURES_H
#include "vitals.h"
#include "detect.h"

#define FEAT_N 8
#define FEAT_RR_MAX 256
#define FEAT_SEC_MAX 180

extern const char *const feat_name[FEAT_N];

typedef struct {
    detect_t det;                       /* copilot runs its own QRS detector (no shared state with Guardian) */
    float    rr[FEAT_RR_MAX]; double rr_t[FEAT_RR_MAX]; int rr_n, rr_i;
    float    sec_hr[FEAT_SEC_MAX], sec_spo2[FEAT_SEC_MAX]; int sec_n, sec_i;
    int      resp_cross[FEAT_SEC_MAX];
    double   t;
    uint64_t n;
    double   spo2_acc; int spo2_cnt;
    float    resp_prev; int resp_xc;
    int      warm;                      /* seconds of valid history */
} feat_t;

void feat_init(feat_t *f);
/* Feed one sample. Returns 1 once per second when a fresh feature vector is written to x. */
int  feat_step(feat_t *f, const vitals_sample_t *s, float x[FEAT_N]);
#endif
