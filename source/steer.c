#include <stdio.h>
#include "platform.h"
#include "steer.h"
#include "steer_plugin.h"

#define STICK_HELD   24        /* a hand on the left stick wins over the wheel */
#define CAL_DELAY_US 500000ULL /* lets the hands settle after the button */
#define CAL_US       1000000ULL
#define TOUCH_US     1000000ULL

static float center, angle;
static bool loaded, have_angle, lit;
static uint64_t last_ts, last_now, cal_from, touch_since;
static float cal_sum, cal_lo, cal_hi;
static int cal_n;
static bool cal_on, touch_armed = true;

static void load_center(void) {
    float c;
    FILE *f = fopen(STEER_PATH, "r");
    loaded = true;
    if (!f) return;
    if (fscanf(f, "%f", &c) == 1 && fabsf(c) <= STEER_CAL_MAX) center = c;
    fclose(f);
}

void steer_calibrate(void) {
    cal_on = true;
    cal_from = platform_time_us() + CAL_DELAY_US;
    cal_n = 0;
    cal_sum = 0;
}

void steer_idle(void) { lit = have_angle = cal_on = false; }

static void cal_step(float raw, uint64_t now) {
    if (now < cal_from) return;
    if (!cal_n || raw < cal_lo) cal_lo = raw;
    if (!cal_n || raw > cal_hi) cal_hi = raw;
    cal_sum += raw;
    cal_n++;
    if (cal_hi - cal_lo > STEER_CAL_SPREAD) { cal_on = false; return; } /* keep the old centre */
    if (now - cal_from < CAL_US || cal_n < 10) return;
    cal_on = false;
    float c = cal_sum / (float)cal_n;
    if (fabsf(c) > STEER_CAL_MAX) return;
    center = c;
    FILE *f = fopen(STEER_PATH, "w");
    if (!f) return;
    fprintf(f, "%f\n", c);
    fclose(f);
}

void steer_process(int32_t handle, ScePadData *d) {
    if (!d->connected) return;
    GyroProfile p = gyro_get_profile();
    uint64_t now = platform_time_us();
    if (!loaded) load_center();

    if (d->buttons & SCE_PAD_BUTTON_TOUCH_PAD) {
        if (!touch_since) touch_since = now;
        if (touch_armed && now - touch_since >= TOUCH_US) { steer_calibrate(); touch_armed = false; }
    } else {
        touch_since = 0;
        touch_armed = true;
    }
    if (!lit) { platform_set_lightbar(handle, 160, 0, 255); lit = true; } /* purple */

    /* Buffered reads deliver several samples at once, so time them by their own stamps. */
    uint64_t dt = d->timestamp - last_ts;
    if (!dt || dt > 100000) dt = now - last_now;
    if (dt > 100000) have_angle = false; /* first sample or after a pause */
    last_ts = d->timestamp;
    last_now = now;

    float raw;
    if (steer_angle(d->acceleration.x, d->acceleration.y, d->acceleration.z, &raw)) {
        float tau = p.steer_smoothing * 1000.0f;
        if (!have_angle || tau <= 0.0f) angle = raw;
        else angle += (float)dt / (tau + (float)dt) * (raw - angle);
        have_angle = true;
        if (cal_on) cal_step(raw, now);
    }
    if (!have_angle || cal_on) return;

    int phys = (int)d->leftStick.x - 128;
    if (phys > STICK_HELD || phys < -STICK_HELD) return;
    float out = steer_map(angle - center, p.steer_sensitivity, p.steer_dead_zone, p.steer_curve, p.steer_anti_dead_zone);
    if (p.steer_invert) out = -out;
    if (out == 0.0f) return; /* centred: the stick stays as the hand left it */
    int x = 128 + (int)lroundf(out);
    d->leftStick.x = (uint8_t)(x < 0 ? 0 : x > 255 ? 255 : x);
}
