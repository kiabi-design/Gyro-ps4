/* In-game mini menu in the top right corner, applied live. */
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "../app/font.h"
#include "config.h"
#include "gyro.h"
#include "pad.h"
#include "settings.h"
#include "steer_plugin.h"

#define CFG "/data/GoldHEN/gyroaim.ini"
#define AIM_ITEMS 14
#define ITEMS 22 /* aim rows, then steering rows */
#define PW 512
#define PH 688

uint64_t sceKernelGetProcessTime(void);

static char title[16];
static int ru = 1, is_open, sel, wait_release; /* sel: index into items[] */
static int tab; /* 0 aim, 1 steering */
#define FIRST(t) ((t) ? AIM_ITEMS : 0)
#define COUNT(t) ((t) ? ITEMS - AIM_ITEMS : AIM_ITEMS)
static uint64_t since;
static unsigned combo = MENU_COMBO;
static uint64_t hold_us = DEF_HOLD_MS * 1000ULL;
static unsigned dirty;
static int enabled = 1;
bool menu_enabled(void) { return enabled; }

void menu_init(const char *title_id) {
    snprintf(title, sizeof title, "%s", title_id);
    FILE *f = fopen("/data/GoldHEN/gyroaim.lang", "r");
    if (f) { ru = fgetc(f) == '1'; fclose(f); }
    ini_table_s *t = ini_table_create();
    if (!t) return;
    if (ini_table_read_from_file(t, CFG)) {
        const char *s = ini_table_get_entry(t, "menu", "Enabled");
        if (s) enabled = s[0] != '0';
        s = ini_table_get_entry(t, "menu", "HoldMs");
        int ms = 0;
        if (s && sscanf(s, "%d", &ms) == 1 && ms >= 0 && ms <= MAX_HOLD_MS) hold_us = (uint64_t)ms * 1000;
    }
    ini_table_destroy(t);
}

typedef struct { const char *key, *en, *ru; int type; size_t off; float step, lo, hi; } Item; /* 0 float, 1 bool, 2 mode, 3 curve, 4 flick, 5 int, 6 calibrate, 7 steering curve */
#define F(x) offsetof(GyroProfile, x)
static const Item items[ITEMS] = {
    { "Enabled", "Gyro", "Гироскоп", 1, F(enabled), 0, 0, 0 },
    { "", "Calibrate gamepad", "Калибровать геймпад", 6, 0, 0, 0, 0 },
    { "ActivationMode", "Activation", "Когда работает", 2, F(activation), 0, 0, 0 },
    { "SensitivityH", "Sensitivity H", "Чувств. по горизонт.", 0, F(sensitivity_h), 0.05f, 0.1f, 4 },
    { "SensitivityV", "Sensitivity V", "Чувств. по вертик.", 0, F(sensitivity_v), 0.05f, 0.1f, 4 },
    { "GainValues_H", "Response curve", "Кривая отклика", 3, 0, 0, 0, 0 },
    { "DeadZone", "Dead zone", "Мёртвая зона", 0, F(dead_zone), 0.005f, 0, 0.2f },
    { "LowPassAlpha", "Filter", "Фильтр", 0, F(lowpass_alpha), 0.05f, 0.05f, 1 },
    { "TriggerThreshold", "Trigger threshold", "Порог триггера", 5, F(trigger_threshold), 5, 10, 255 },
    { "DriftCorrectionEnabled", "Drift correction", "Коррекция дрейфа", 1, F(drift_correction_enabled), 0, 0, 0 },
    { "InvertX", "Invert X", "Инверсия X", 1, F(invert_x), 0, 0, 0 },
    { "InvertY", "Invert Y", "Инверсия Y", 1, F(invert_y), 0, 0, 0 },
    { "YawFromZ", "Turn with Z axis", "Поворот по оси Z", 1, F(yaw_from_z), 0, 0, 0 },
    { "FlickSuppressionSamples", "Flick suppression", "Подавление рывка", 4, F(flick_suppression_samples), 0, 0, 0 },
    { "SteerEnabled", "Gyro steering", "Гироруль", 1, F(steer_enabled), 0, 0, 0 },
    { "", "Calibrate wheel", "Калибровать руль", 6, 0, 0, 0, 0 },
    { "SteerSensitivity", "Sensitivity", "Чувствительность", 0, F(steer_sensitivity), 0.1f, 0.7f, 3 },
    { "SteerDeadZone", "Dead zone, deg", "Мёртвая зона, °", 0, F(steer_dead_zone), 0.5f, 0, 10 },
    { "SteerCurve", "Response curve", "Кривая отклика", 7, F(steer_curve), 0, 0, 0 },
    { "SteerSmoothing", "Smoothing, ms", "Сглаживание, мс", 0, F(steer_smoothing), 10, 0, 150 },
    { "SteerAntiDeadZone", "Game deadzone, %", "Зона игры, %", 0, F(steer_anti_dead_zone), 2, 0, 40 },
    { "SteerInvert", "Invert", "Инверсия", 1, F(steer_invert), 0, 0, 0 },
};
static const float curves[3][6] = { { 100, 70, 50, 35, 25, 18 }, { 140, 100, 70, 50, 35, 25 }, { 190, 140, 100, 70, 50, 35 } };
static const float rates[6] = { 0.02f, 0.05f, 0.15f, 0.40f, 1.00f, 100.0f };

static int curve_of(const GyroProfile *p) { /* -1: custom curve from the ini */
    for (int c = 0; c < 3; c++) {
        int i = 0;
        while (i < 6 && p->gain_count_h == 6 && p->gain_values_h[i] == curves[c][i] && p->gain_rates_h[i] == rates[i]) i++;
        if (i == 6) return c;
    }
    return -1;
}
static void set_curve(GyroProfile *p, int c) {
    for (int i = 0; i < 6; i++) { p->gain_values_h[i] = curves[c][i]; p->gain_rates_h[i] = rates[i]; }
    p->gain_count_h = 6;
}

static void change(int d) {
    GyroProfile p = gyro_get_profile();
    const Item *it = &items[sel];
    char *at = (char *)&p + it->off;
    if (it->type == 0) { float v = *(float *)at + d * it->step; *(float *)at = v < it->lo ? it->lo : v > it->hi ? it->hi : v; }
    else if (it->type == 6) return;
    else if (it->type == 1) {
        *(bool *)at = !*(bool *)at;
        /* Turning one mode on turns the other off. */
        if (it->off == F(enabled) && p.enabled) { p.steer_enabled = false; dirty |= 1u << AIM_ITEMS; }
        if (it->off == F(steer_enabled) && p.steer_enabled) { p.enabled = false; dirty |= 1u << 0; }
    }
    else if (it->type == 7) p.steer_curve = (p.steer_curve + d + 3) % 3;
    else if (it->type == 2) p.activation = (p.activation + d + 4) % 4;
    else if (it->type == 3) set_curve(&p, (curve_of(&p) + d + 3) % 3);
    else if (it->type == 4) *(int *)at = *(int *)at ? 0 : DEF_FLICK_SAMPLES;
    else { int v = *(int *)at + d * 5; *(int *)at = v < 10 ? 10 : v > 255 ? 255 : v; }
    dirty |= 1u << sel;
    gyro_set_profile(&p);
}

/* Defaults for the shown tab only; which mode is on stays as it was. */
static void reset_tab(void) {
    GyroProfile p = gyro_get_profile(), d;
    gyro_profile_set_defaults(&d);
    for (int i = FIRST(tab) + 1; i < FIRST(tab) + COUNT(tab); i++) {
        const Item *it = &items[i];
        if (it->type == 6) continue;
        if (it->type == 3) set_curve(&p, DEF_CURVE);
        else memcpy((char *)&p + it->off, (const char *)&d + it->off,
                    it->type == 1 ? sizeof(bool) : sizeof(float)); /* float and int are both 4 bytes */
        dirty |= 1u << i;
    }
    gyro_set_profile(&p);
}

static void value(const GyroProfile *p, int i, char *out, int cap) {
    const Item *it = &items[i];
    const char *at = (const char *)p + it->off;
    if (it->type == 0) snprintf(out, cap, it->step >= 1 ? "%.0f" : it->step < 0.01f ? "%.3f" : "%.2f", *(const float *)at);
    else if (it->type == 1) snprintf(out, cap, "%s", *(const bool *)at ? (ru ? "ВКЛ" : "ON") : (ru ? "ВЫКЛ" : "OFF"));
    else if (it->type == 2) { const char *m[] = { ru ? "Постоянно" : "Always", "L2", "R2", ru ? "L2 или R2" : "L2 or R2" }; snprintf(out, cap, "%s", m[p->activation & 3]); }
    else if (it->type == 3) { const char *m[] = { ru ? "Плавная" : "Calm", ru ? "Стандарт" : "Standard", ru ? "Резкая" : "Sharp" }; int c = curve_of(p); snprintf(out, cap, "%s", c < 0 ? (ru ? "Своя" : "Custom") : m[c]); }
    else if (it->type == 4) snprintf(out, cap, "%s", *(const int *)at ? (ru ? "ВКЛ" : "ON") : (ru ? "ВЫКЛ" : "OFF"));
    else if (it->type == 7) { const char *m[] = { ru ? "Плавная" : "Calm", ru ? "Линейная" : "Linear", ru ? "Резкая" : "Sharp" }; snprintf(out, cap, "%s", p->steer_curve >= 0 && p->steer_curve < 3 ? m[p->steer_curve] : "?"); }
    else if (it->type == 6) snprintf(out, cap, "%s", ru ? "Нажми X" : "Press X");
    else snprintf(out, cap, "%d", *(const int *)at);
}

/* ---- drawing: palette entry = 16 + background*32 + foreground*8 + coverage ---- */
static uint8_t *pix;
static void box(int x, int y, int w, int h, int r, int bg) {
    for (int j = 0; j < h; j++) {
        int d = j < r ? r - j : j >= h - r ? j - (h - r - 1) : 0, s = 0;
        while ((s + 1) * (s + 1) <= r * r - d * d) s++;
        int in = d ? r - s : 0;
        memset(pix + (y + j) * PW + x + in, 16 + bg * 32, w - 2 * in);
    }
}
static void text(int x, int y, const char *str, int bg, int fg) {
    while (*str) {
        unsigned c = (unsigned char)*str++;
        if (c >= 0xC0) { int n = c >= 0xE0 ? (c >= 0xF0 ? 3 : 2) : 1; c &= 0x3F >> n;
            while (n-- && *str) c = (c << 6) | (*str++ & 0x3F); }
        const Glyph *g = &font0['?' - 32];
        for (int i = 0; i < NGLYPH; i++) if (font0[i].cp == (int)c) { g = &font0[i]; break; }
        if (x + g->w > PW - 8) break;
        for (int j = 0; j < H0; j++) for (int i = 0; i < g->w; i++) {
            int lv = g->a[j * g->w + i] * 7 / 255;
            if (lv) pix[(y + j) * PW + x + i] = 16 + bg * 32 + fg * 8 + lv;
        }
        x += g->w;
    }
}

bool menu_visible(void) { return is_open; }

void menu_render(uint8_t *bm, int swap_rb) {
    static const uint32_t bgs[4] = { 0x07112A, 0x0C1B3C, 0x0E4AB0, 0x1A7CFF }, fgs[4] = { 0xFFFFFF, 0x60D0FF, 0x8FA0C0, 0x30E8B0 };
    uint32_t *pal = (uint32_t *)bm;
    memset(pal, 0, 1024);
    for (int b = 0; b < 4; b++) for (int f = 0; f < 4; f++) for (int l = 0; l < 8; l++) {
        uint32_t c = 0xFF000000;
        for (int k = 0; k < 24; k += 8) c |= ((((fgs[f] >> k) & 255) * l + ((bgs[b] >> k) & 255) * (7 - l)) / 7) << k;
        if (swap_rb) c = (c & 0xFF00FF00) | ((c >> 16) & 255) | ((c & 255) << 16);
        pal[16 + b * 32 + f * 8 + l] = c;
    }
    pix = bm + 1024;
    memset(pix, 0, PW * PH);
    box(0, 0, PW, PH, 24, 3);
    box(2, 2, PW - 4, PH - 4, 22, 0);
    text(24, 14, "GYRO AIM", 0, 1);
    text(336, 14, title, 0, 2);
    GyroProfile p = gyro_get_profile();
    box(12, 50, PW - 24, 40, 12, 1); /* tabs, switched with L1 / R1 */
    box(tab ? 244 : 80, 52, tab ? 204 : 172, 36, 10, 2);
    text(24, 54, "L1", 1, 2);
    text(128, 54, ru ? "Прицел" : "Scope", tab ? 1 : 2, tab ? 2 : 0);
    text(256, 54, ru ? "Руль БЕТА" : "Steering BETA", tab ? 2 : 1, tab ? 0 : 2);
    text(454, 54, "R1", 1, 2);
    for (int k = 0; k < COUNT(tab); k++) {
        int i = FIRST(tab) + k, y = 96 + k * 36, bg = i == sel ? 2 : 1;
        box(12, y, PW - 24, 34, 12, bg);
        text(24, y + 1, ru ? items[i].ru : items[i].en, bg, 0);
        char v[32];
        value(&p, i, v, sizeof v);
        text(340, y + 1, v, bg, 1);
    }
    if (tab) {
        text(24, 390, ru ? "Держите геймпад как руль" : "Hold the pad like a wheel", 0, 2);
        text(24, 421, ru ? "и поворачивайте." : "and turn it.", 0, 2);
        text(24, 462, ru ? "Включение руля выключает" : "Turning steering on", 0, 2);
        text(24, 493, ru ? "прицел, и наоборот." : "turns aiming off.", 0, 2);
        text(24, 540, ru ? "Бета-тест: пока возможны" : "Beta test: problems", 0, 1);
        text(24, 571, ru ? "проблемы в работе." : "may occur for now.", 0, 1);
    }
    text(24, 612, ru ? "↑↓ выбор   ←→ изменить" : "↑↓ select   ←→ change", 0, 2);
    text(24, 646, ru ? "△ сброс   ○ сохранить и закрыть" : "△ reset   ○ save and close", 0, 2);
}

static void save(void) {
    GyroProfile p = gyro_get_profile();
    ini_table_s *t = ini_table_create();
    if (!t) return;
    ini_table_read_from_file(t, CFG);
    for (int i = 0; i < ITEMS; i++) {
        if (!(dirty & (1u << i)) || items[i].type == 6) continue; /* keep what the user did not touch */
        const Item *it = &items[i];
        const char *at = (const char *)&p + it->off;
        char s[64];
        if (it->type == 0) snprintf(s, sizeof s, "%.3f", *(const float *)at);
        else if (it->type == 1) snprintf(s, sizeof s, "%s", *(const bool *)at ? "true" : "false");
        else if (it->type == 3) {
            int c = curve_of(&p);
            if (c < 0) continue;
            const float *v = curves[c];
            snprintf(s, sizeof s, "%.0f %.0f %.0f %.0f %.0f %.0f", v[0], v[1], v[2], v[3], v[4], v[5]);
            ini_table_create_entry(t, title, "GainRates_H", "0.02 0.05 0.15 0.40 1.00 100.0");
        } else snprintf(s, sizeof s, "%d", *(const int *)at); /* int, flick, steering curve */
        ini_table_create_entry(t, title, it->key, s);
    }
    if (title[0]) ini_table_write_to_file(t, CFG);
    ini_table_destroy(t);
}

/* Returns true while the menu owns the pad; the game then sees an idle controller. */
bool menu_step(ScePadData *d) {
    if (!enabled || !d->connected) return false;
    uint64_t now = sceKernelGetProcessTime();
    /* A button counts as newly pressed only after 60 ms unseen: games that mix
       buffered and live pad reads would otherwise toggle a switch twice. */
    static uint64_t down_at[32];
    unsigned b = d->buttons, hit = 0;
    for (int i = 0; i < 32; i++) if (b & (1u << i)) {
        if (now - down_at[i] > 60000) hit |= 1u << i;
        down_at[i] = now;
    }
    if (!is_open) {
        if (wait_release) { if (b) goto swallow; wait_release = 0; return false; }
        if ((b & combo) != combo) { since = 0; return false; }
        if (!since) since = now;
        if (now - since < hold_us) return false;
        is_open = 1; tab = gyro_get_profile().steer_enabled; sel = FIRST(tab); /* open on the active mode */
    } else {
        int dy = !!(hit & SCE_PAD_BUTTON_DOWN) - !!(hit & SCE_PAD_BUTTON_UP);
        int dx = !!(hit & SCE_PAD_BUTTON_RIGHT) - !!(hit & SCE_PAD_BUTTON_LEFT);
        if (hit & (SCE_PAD_BUTTON_L1 | SCE_PAD_BUTTON_R1)) {
            tab = !!(hit & SCE_PAD_BUTTON_R1);
            sel = FIRST(tab);
        }
        if (dy) sel = FIRST(tab) + (sel - FIRST(tab) + dy + COUNT(tab)) % COUNT(tab);
        if (items[sel].type == 6 && (hit & SCE_PAD_BUTTON_CROSS)) { /* close; calibration runs in game */
            is_open = 0; since = 0; wait_release = 1; save();
            if (tab) steer_calibrate(); else gyro_recalibrate();
            goto swallow;
        }
        if (!dx && (hit & SCE_PAD_BUTTON_CROSS)) dx = 1;
        if (dx) change(dx);
        if (hit & SCE_PAD_BUTTON_TRIANGLE) reset_tab();
        if (hit & SCE_PAD_BUTTON_CIRCLE) { is_open = 0; since = 0; wait_release = 1; save(); }
    }
swallow:
    d->buttons = 0;
    d->leftStick.x = d->leftStick.y = d->rightStick.x = d->rightStick.y = 128;
    d->analogButtons.l2 = d->analogButtons.r2 = 0;
    return true;
}
