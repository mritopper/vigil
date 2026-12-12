#include "vitals.h"

const char *const rhythm_name[RHY_COUNT] = {
    "NSR", "BRADY", "TACHY", "AFIB", "VTACH", "VFIB", "ASYSTOLE", "DETERIORATE"
};

const char *const alarm_name[ALM_COUNT] = {
    "NONE", "ASYSTOLE", "VFIB/VTACH", "SPO2 CRITICAL", "BRADYCARDIA",
    "TACHYCARDIA", "SPO2 LOW", "ECG LEAD OFF", "SENSOR FAULT"
};

const alarm_prio_t alarm_prio[ALM_COUNT] = {
    PRIO_NONE, PRIO_HIGH, PRIO_HIGH, PRIO_HIGH, PRIO_MEDIUM,
    PRIO_MEDIUM, PRIO_MEDIUM, PRIO_LOW, PRIO_MEDIUM
};
