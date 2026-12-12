#include "model.h"
#include "model_weights.h"
#include <math.h>
#include <string.h>

const char *const cop_name[COP_N] = { "STABLE", "AFIB", "DETERIORATING" };

void model_predict(const float x[FEAT_N], float p[COP_N]) {
    float z[MODEL_IN], h[MODEL_HID], o[MODEL_OUT];
    for (int i = 0; i < MODEL_IN; i++) z[i] = (x[i] - model_mu[i]) / model_sd[i];
    for (int j = 0; j < MODEL_HID; j++) {
        float s = model_b1[j];
        for (int i = 0; i < MODEL_IN; i++) s += z[i] * model_w1[i * MODEL_HID + j];
        h[j] = tanhf(s);
    }
    float mx = -1e30f;
    for (int k = 0; k < MODEL_OUT; k++) {
        float s = model_b2[k];
        for (int j = 0; j < MODEL_HID; j++) s += h[j] * model_w2[j * MODEL_OUT + k];
        o[k] = s; if (s > mx) mx = s;
    }
    float sum = 0;
    for (int k = 0; k < MODEL_OUT; k++) { o[k] = expf(o[k] - mx); sum += o[k]; }
    for (int k = 0; k < MODEL_OUT; k++) p[k] = o[k] / sum;
}

void advisor_init(advisor_t *a) {
    memset(a, 0, sizeof *a);
    a->p_ema[COP_STABLE] = 1;
}

int advisor_update(advisor_t *a, const float p[COP_N]) {
    int best = 0;
    for (int k = 0; k < COP_N; k++) {
        a->p_ema[k] = 0.7f * a->p_ema[k] + 0.3f * p[k];
        if (a->p_ema[k] > a->p_ema[best]) best = k;
    }
    if (best == a->cls || a->p_ema[best] < 0.6f) { a->streak = 0; return 0; }
    if (best != a->cand) { a->cand = best; a->streak = 0; }
    if (++a->streak < 5) return 0;          /* 5 s persistence before changing advice */
    a->cls = best; a->streak = 0;
    return 1;
}
