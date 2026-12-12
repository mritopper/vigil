/* Copilot inference: 8 -> 16 (tanh) -> 3 (softmax) MLP. Weights in model_weights.h. */
#ifndef VIGIL_MODEL_H
#define VIGIL_MODEL_H
#include "features.h"

enum { COP_STABLE = 0, COP_AFIB, COP_DETERIORATING, COP_N };
extern const char *const cop_name[COP_N];

void model_predict(const float x[FEAT_N], float p[COP_N]);

/* Smoothed advisory state with hysteresis, updated once per second. */
typedef struct {
    float p_ema[COP_N];
    int   cls;           /* current advisory class */
    int   streak;        /* consecutive seconds the candidate class has led */
    int   cand;
} advisor_t;

void advisor_init(advisor_t *a);
/* returns 1 if the advisory class changed */
int  advisor_update(advisor_t *a, const float p[COP_N]);
#endif
