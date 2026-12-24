/* Gyro steering wheel: hold the pad like a wheel and turn it; drives the left stick. */
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include "settings.h"

#define STEER_CAL_SPREAD 8.0f  /* degrees of movement that spoil a calibration */
#define STEER_CAL_MAX    30.0f /* a centre further from level is a turned wheel */

/* Wheel angle in degrees, positive = turned right. Taken from gravity, so it never drifts and
   does not depend on how far the pad is tipped toward the player. False without usable data. */
static inline bool steer_angle(float ax, float ay, float az, float *deg) {
    float m = sqrtf(ax * ax + ay * ay + az * az);
    if (!(m > 0.5f && m < 1.5f)) return false; /* shaking, no sensor or NaN */
    *deg = atan2f(-ax, sqrtf(ay * ay + az * az)) * 57.29578f;
    return true;
}

/* Angle from centre to stick deflection, -127..127. */
static inline float steer_map(float deg, float sens, float dead_zone, int curve, float anti_percent) {
    float a = fabsf(deg), lock = STEER_LOCK_DEG / (sens > 0.1f ? sens : 0.1f);
    if (a <= dead_zone || lock <= dead_zone) return 0.0f;
    float t = (a - dead_zone) / (lock - dead_zone);
    if (t > 1.0f) t = 1.0f;
    t = powf(t, curve == 0 ? 1.6f : curve == 2 ? 0.7f : 1.0f);
    float min = 127.0f * anti_percent / 100.0f;
    float out = min + (127.0f - min) * t;
    return deg < 0 ? -out : out;
}
