/* One source of defaults for the plugin, the in-game menu and the app. */
#pragma once
#define BIAS_PATH "/data/GoldHEN/gyroaim.bias" /* stored gyro calibration */
#define DEF_ACTIVATION      0      /* 0 always, 1 L2, 2 R2, 3 L2 or R2 */
#define DEF_SENS            1.0f
#define DEF_DEAD_ZONE       0.02f
#define DEF_LOWPASS         0.5f
#define DEF_TRIGGER         250
#define DEF_DRIFT           1
#define DEF_INVERT_X        1
#define DEF_INVERT_Y        1
#define DEF_YAW_FROM_Z      1
#define DEF_YAW_TILT        0.3f
#define DEF_FLICK_THRESHOLD 0.40f
#define DEF_FLICK_SAMPLES   30
#define DEF_CURVE           1
#define CURVE_RATES         "0.02 0.05 0.15 0.40 1.00 100.0"
#define CURVE_CALM          "100 70 50 35 25 18"
#define CURVE_STANDARD      "140 100 70 50 35 25"
#define CURVE_SHARP         "190 140 100 70 50 35"
/* Gyro steering wheel (left stick). Never active together with gyro aiming. */
#define STEER_PATH          "/data/GoldHEN/gyroaim.steer" /* stored wheel centre, degrees */
#define DEF_STEER_SENS      1.0f   /* 1.0 = full lock at STEER_LOCK_DEG */
#define STEER_LOCK_DEG      60.0f
#define DEF_STEER_DEAD_ZONE 2.0f   /* degrees */
#define DEF_STEER_CURVE     1      /* 0 calm, 1 linear, 2 sharp */
#define DEF_STEER_SMOOTH    40.0f  /* ms */
#define DEF_STEER_ANTI      10.0f  /* percent of stick travel, skips the game's dead zone */
#define DEF_STEER_INVERT    0
#define MENU_COMBO          0x0F00 /* L1+R1+L2+R2 */
#define MODE_COMBO          0x0006 /* L3+R3 twice: switch between aiming and steering */
#define MODE_TAP_US         600000ULL /* longest time between the two presses */
#define DEF_HOLD_MS         1500   /* 0 = open instantly */
#define MAX_HOLD_MS         5000
