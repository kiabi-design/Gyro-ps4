/* In-game mini menu in the top right corner, applied live. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "../app/menu_font.h"
#include "gfx.h"
#include "menu.h"
#include "theme.h"
#include "config.h"
#include "gyro.h"
#include "pad.h"
#include "settings.h"
#include "steer_plugin.h"

#define CFG "/data/GoldHEN/gyroaim.ini"
#define AIM_ITEMS 14
#define ITEMS 22 /* aim rows, then steering rows */
#define PW 512 /* layout units; drawn at (4 + level) / 6 of this */
#define PH 688

uint64_t sceKernelGetProcessTime(void);

static char title[16];
static int theme;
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
        s = ini_table_get_entry(t, "menu", "Theme");
        if (s) theme = s[0] == '1';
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
GFX_TEXT(gtext, Glyph)

static Canvas cv;
static int level; /* 0..2 */
#define S(v) ((v) * (4 + level) / 6)

static void box(int x, int y, int w, int h, int r, uint32_t top, uint32_t bottom, uint32_t edge, float bw) {
    gfx_box(&cv, S(x), S(y), S(x + w) - S(x), S(y + h) - S(y), S(r), top, bottom, edge, bw);
}
static int width(const char *s) { /* in layout units */
    Canvas none = { 0, 1 << 20, 0 };
    static const Glyph *const f[3] = { mfont0, mfont1, mfont2 };
    return gtext(&none, f[level], NGLYPH, 0, 0, 0, s, 0, 1 << 20) * 6 / (4 + level);
}
static void text(int x, int y, const char *s, uint32_t col) {
    static const Glyph *const f[3] = { mfont0, mfont1, mfont2 };
    static const int h[3] = { MH0, MH1, MH2 };
    gtext(&cv, f[level], NGLYPH, h[level], S(x), S(y), s, col, S(PW - 8));
}

static void draw_panel(void) {
    const Theme *t = &themes[theme];
    const uint32_t white = 0xFFFFFFFF;
    GyroProfile p = gyro_get_profile();
    box(0, 0, PW, PH, 24, ALPHA(t->bg1, 232), ALPHA(t->bg2, 232), ALPHA(t->accent, 255), 2.0f);
    text(20, 14, "GYRO AIM", t->value);
    text(PW - 20 - width(title), 14, title, t->muted);

    box(10, 50, PW - 20, 40, 14, ALPHA(t->cap, 190), ALPHA(t->cap, 190), t->edge, 1.0f);
    const char *a = ru ? "Прицел" : "Scope", *b = ru ? "Руль БЕТА" : "Steering BETA"; /* L1 / R1 */
    box(tab ? 250 : 70, 52, tab ? 200 : 180, 36, 12, ALPHA(t->sel, 255), ALPHA(t->sel, 235), t->accent_edge, 2.0f);
    text(24, 55, "L1", t->muted);
    text(160 - width(a) / 2, 55, a, tab ? t->muted : white);
    text(350 - width(b) / 2, 55, b, tab ? white : t->muted);
    text(PW - 24 - width("R1"), 55, "R1", t->muted);

    for (int k = 0; k < COUNT(tab); k++) {
        int i = FIRST(tab) + k, y = 96 + k * 36, on = i == sel;
        if (on) box(10, y, PW - 20, 34, 13, ALPHA(t->sel, 250), ALPHA(t->sel, 205), t->accent_edge, 2.0f);
        else box(10, y, PW - 20, 34, 13, ALPHA(t->panel, 190), ALPHA(t->panel, 190), ALPHA(t->edge, 120), 1.0f);
        text(22, y + 2, ru ? items[i].ru : items[i].en, white);
        char v[32];
        value(&p, i, v, sizeof v);
        text(340, y + 2, v, on ? white : t->value);
    }
    if (tab) {
        text(22, 390, ru ? "Держите геймпад как руль" : "Hold the pad like a wheel", t->muted);
        text(22, 421, ru ? "и поворачивайте." : "and turn it.", t->muted);
        text(22, 462, ru ? "Включение руля выключает" : "Turning steering on", t->muted);
        text(22, 493, ru ? "прицел, и наоборот." : "turns aiming off.", t->muted);
        text(22, 540, ru ? "Бета-тест: пока возможны" : "Beta test: problems", WARN_COLOR);
        text(22, 571, ru ? "проблемы в работе." : "may occur for now.", WARN_COLOR);
    }
    box(20, 606, PW - 40, 2, 1, ALPHA(t->edge, 200), ALPHA(t->edge, 200), 0, 0);
    text(22, 614, ru ? "↑↓ выбор   ←→ изменить" : "↑↓ select   ←→ change", t->muted);
    text(22, 647, ru ? "△ сброс   ○ сохранить и закрыть" : "△ reset   ○ save and close", t->muted);
}

/* ---- the canvas is turned into the shader's 256-colour palette bitmap ---- */
#define HSIZE 8192
static struct { uint32_t c, n; uint8_t idx, used; } hist[HSIZE];
static uint16_t order[HSIZE];

static unsigned slot(uint32_t c) { /* one bucket per 5-5-5-5 bit colour; fills hist on first sight */
    uint32_t key = c & 0xF8F8F8F8u;
    unsigned h = (key * 2654435761u) >> 19;
    for (unsigned k = 0; k < HSIZE; k++, h = (h + 1) & (HSIZE - 1)) {
        if (!hist[h].used) { hist[h].used = 1; hist[h].c = c; hist[h].n = 0; return h; }
        if ((hist[h].c & 0xF8F8F8F8u) == key) return h;
    }
    return h;
}
static int distance(uint32_t a, uint32_t b) {
    int d = 0;
    for (int k = 0; k < 32; k += 8) { int e = (int)((a >> k) & 255) - (int)((b >> k) & 255); d += e * e; }
    return d;
}
static int by_count(const void *a, const void *b) {
    uint32_t x = hist[*(const uint16_t *)a].n, y = hist[*(const uint16_t *)b].n;
    return x < y ? 1 : x > y ? -1 : 0;
}
static void quantize(uint8_t *bm, int npx, int swap_rb) {
    uint32_t *pal = (uint32_t *)bm, col[256];
    uint8_t *out = bm + 1024;
    int used = 0, ncol = 1;
    memset(hist, 0, sizeof hist);
    for (int i = 0; i < npx; i++) if (cv.px[i] >> 24) hist[slot(cv.px[i])].n++;
    for (int i = 0; i < HSIZE; i++) if (hist[i].used) order[used++] = (uint16_t)i;
    qsort(order, used, sizeof *order, by_count);
    col[0] = 0; /* index 0 is fully transparent */
    /* The commonest colours first, keeping them apart so that rare text edges get entries too. */
    static const int apart[] = { 300, 100, 30, 0 };
    for (int pass = 0; pass < 4; pass++)
        for (int k = 0; k < used && ncol < 256; k++) {
            uint32_t c = hist[order[k]].c;
            int j = 1;
            while (j < ncol && distance(col[j], c) > apart[pass]) j++;
            if (j == ncol) col[ncol++] = c;
        }
    for (int k = 0; k < used; k++) {
        int best = 1, bd = 1 << 30;
        for (int j = 1; j < ncol; j++) { int d = distance(col[j], hist[order[k]].c); if (d < bd) { bd = d; best = j; } }
        hist[order[k]].idx = (uint8_t)best;
    }
    for (int i = 0; i < npx; i++) out[i] = cv.px[i] >> 24 ? hist[slot(cv.px[i])].idx : 0;
    for (int j = 0; j < 256; j++) {
        uint32_t c = j < ncol ? col[j] : 0;
        if (swap_rb) c = (c & 0xFF00FF00) | ((c >> 16) & 255) | ((c & 255) << 16);
        pal[j] = c;
    }
}

bool menu_visible(void) { return is_open; }

void menu_render(uint8_t *bm, uint8_t *scratch, int swap_rb, int lv, int *w, int *h) {
    static char drawn[768];
    char now[sizeof drawn];
    level = lv < 0 ? 0 : lv >= MENU_LEVELS ? MENU_LEVELS - 1 : lv;
    *w = (S(PW) + 15) & ~15;
    *h = (S(PH) + 15) & ~15;
    size_t size = 1024 + (size_t)*w * *h;

    /* Redraw only when something shown has changed. */
    GyroProfile p = gyro_get_profile();
    int n = snprintf(now, sizeof now, "%d %d %d %d %d %d %s", level, swap_rb, sel, tab, theme, ru, title);
    for (int k = 0; k < COUNT(tab) && n < (int)sizeof now - 40; k++) {
        now[n++] = '|';
        value(&p, FIRST(tab) + k, now + n, 32);
        n += (int)strlen(now + n);
    }
    if (strcmp(now, drawn)) {
        cv.px = (uint32_t *)(scratch + MENU_BM_MAX);
        cv.w = *w;
        cv.h = *h;
        memset(cv.px, 0, (size_t)cv.w * cv.h * 4);
        draw_panel();
        quantize(scratch, cv.w * cv.h, swap_rb);
        strcpy(drawn, now);
    }
    memcpy(bm, scratch, size);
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
/* Returns the buttons newly pressed in this sample and keeps `held` debounced.
   A press is an edge between samples, not a time without one: slow or stuttering games poll
   far apart. Old buffered samples and re-reads of a sample we blanked are skipped by their stamp. */
static unsigned held;
static unsigned pad_edges(const ScePadData *d, uint64_t wall) {
    static uint64_t last_ts, fresh_at, up_since[32], hit_at[32];
    uint64_t t = d->timestamp;
    if (t > last_ts || last_ts - t > 5000000) { /* newer, or the clock restarted */
        last_ts = t;
        fresh_at = wall;
    } else if (wall - fresh_at < 500000) {
        return 0;
    } else {
        t = wall; /* stamps do not move on this system: fall back to the process clock */
    }
    unsigned hit = 0;
    for (int i = 0; i < 32; i++) {
        unsigned bit = 1u << i;
        if (d->buttons & bit) {
            up_since[i] = 0;
            if (held & bit) continue;
            held |= bit;
            if (!hit_at[i] || t - hit_at[i] >= 120000) { hit |= bit; hit_at[i] = t; } /* contact bounce */
        } else if (held & bit) {
            if (!up_since[i]) up_since[i] = t;
            else if (t - up_since[i] >= 24000) held &= ~bit; /* released for real */
        }
    }
    return hit;
}

/* L3+R3 pressed twice in a row swaps the gyro between aiming and the wheel. It lasts until
   the game is closed; if the gyro is switched off altogether, it stays off. */
static void mode_shortcut(unsigned b, uint64_t now) {
    static uint64_t first_tap;
    static bool armed = true; /* both buttons were up since the last press */
    if (!(b & MODE_COMBO)) { armed = true; return; }
    if (!armed || (b & MODE_COMBO) != MODE_COMBO) return;
    armed = false;
    if (!first_tap || now - first_tap > MODE_TAP_US) { first_tap = now; return; }
    first_tap = 0;
    GyroProfile p = gyro_get_profile();
    if (!p.enabled && !p.steer_enabled) return;
    p.steer_enabled = !p.steer_enabled;
    p.enabled = !p.steer_enabled;
    gyro_set_profile(&p);
}

bool menu_step(ScePadData *d) {
    if (!d->connected) return false;
    uint64_t now = sceKernelGetProcessTime();
    unsigned hit = pad_edges(d, now), b = held;
    if (!is_open) mode_shortcut(b, now); /* works with the menu disabled too */
    if (!enabled) return false;
    if (!is_open) {
        if (wait_release) { if (b | d->buttons) goto swallow; wait_release = 0; return false; }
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
