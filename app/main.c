#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <orbis/libkernel.h>
#include <orbis/VideoOut.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/SystemService.h>
#include "config.h"
#include "font.h"
#include <math.h>
#include "settings.h"
#include "update.h"

/* ps4-libjbc: its headers clash with the SDK's pid_t, so declare what we use. cred is opaque. */
int jbc_get_cred(void *cred);
int jbc_jailbreak_cred(void *cred);
int jbc_set_cred(void *cred);

#define GH "/data/GoldHEN"
#define CFG GH "/gyroaim.ini"
#define PLUGINS GH "/plugins.ini"
#define PRX GH "/plugins/gyro_aim.prx"
#define W 1920
#define HT 1080
#define PAGE 14

static uint32_t *fb[2], *px; /* px: cached back buffer, video memory is very slow to read */
static int video, lang = 1; /* 0 en, 1 ru */
#define T(en, ru) (lang ? (ru) : (en))

static void rect(int x, int y, int w, int h, uint32_t c) {
    for (int j = y < 0 ? 0 : y; j < y + h && j < HT; j++)
        for (int i = x < 0 ? 0 : x; i < x + w && i < W; i++) px[j * W + i] = c;
}
static int text(int x, int y, const char *s, int big, uint32_t col, int maxx) {
    const Glyph *f = big ? font1 : font0;
    int h = big ? H1 : H0;
    while (*s) {
        unsigned c = (unsigned char)*s++;
        if (c >= 0xC0) { int n = c >= 0xE0 ? (c >= 0xF0 ? 3 : 2) : 1; c &= 0x3F >> n;
            while (n-- && *s) c = (c << 6) | (*s++ & 0x3F); }
        const Glyph *g = &f['?' - 32];
        for (int i = 0; i < NGLYPH; i++) if (f[i].cp == (int)c) { g = &f[i]; break; }
        if (x + g->w > maxx || x + g->w > W) break;
        uint32_t ink = c == 0x25B3 ? 0xFF40E0A0 : c == 0x25A1 ? 0xFFFF80D0 : c == 0x25CB ? 0xFFFF5060 : c == 0x2715 ? 0xFF70B0FF : col;
        for (int j = 0; j < h; j++) for (int i = 0; i < g->w; i++) {
            unsigned a = g->a[j * g->w + i];
            if (!a) continue;
            uint32_t *d = &px[(y + j) * W + x + i], b = *d, r = 0xFF000000;
            for (int k = 0; k < 24; k += 8) r |= ((((ink >> k) & 255) * a + ((b >> k) & 255) * (255 - a)) / 255) << k;
            *d = r;
        }
        x += g->w;
    }
    return x;
}

/* ---- games ---- */
typedef struct { char id[10], name[128]; bool on; } Game;
static Game games[512];
static int ngames;

static char *slurp(const char *p, size_t *len) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    char *b = n >= 0 ? calloc(1, n + 1) : NULL;
    if (b) n = fread(b, 1, n, f);
    fclose(f);
    if (len) *len = n;
    return b;
}
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static bool sfo_get(const uint8_t *s, size_t n, const char *key, char *out, int cap) {
    if (n < 20 || memcmp(s, "\0PSF", 4)) return false;
    uint32_t kt = le32(s + 8), dt = le32(s + 12), cnt = le32(s + 16);
    for (uint32_t i = 0; i < cnt && 36 + i * 16 <= n; i++) {
        const uint8_t *e = s + 20 + i * 16;
        size_t k = kt + (e[0] | e[1] << 8), d = dt + le32(e + 12);
        if (k < n && d < n && !strcmp((const char *)s + k, key)) { snprintf(out, cap, "%.*s", (int)(n - d), (const char *)s + d); return true; }
    }
    return false;
}
static void load_name(Game *g) {
    const char *roots[] = { "/system_data/priv/appmeta", "/user/appmeta", "/mnt/ext0/user/appmeta" };
    snprintf(g->name, sizeof g->name, "%s", g->id);
    for (int i = 0; i < 3; i++) {
        char p[256]; size_t n;
        snprintf(p, sizeof p, "%s/%s/param.sfo", roots[i], g->id);
        uint8_t *s = (uint8_t *)slurp(p, &n);
        if (!s) continue;
        if (!(lang && sfo_get(s, n, "TITLE_08", g->name, sizeof g->name))) sfo_get(s, n, "TITLE", g->name, sizeof g->name);
        free(s);
        return;
    }
}

/* ---- plugins.ini: add/remove our line, keep everything else ---- */
static ini_table_s *ini;
static bool plugin_edit(const char *id, int set) { /* set: -1 query, 0 remove, 1 add */
    char *src = slurp(PLUGINS, NULL), head[16];
    FILE *out = NULL;
    bool in = false, found = false, has = false;
    snprintf(head, sizeof head, "[%s]", id);
    if (set >= 0) {
        if (src) { FILE *b = fopen(PLUGINS ".bak", "wb"); if (b) { fputs(src, b); fclose(b); } }
        out = fopen(PLUGINS, "wb");
        if (!out) { free(src); return false; }
    }
    for (char *l = src; l && *l;) {
        char *e = strchr(l, '\n');
        int n = e ? (int)(e - l + 1) : (int)strlen(l);
        if (*l == '[') in = !strncmp(l, head, strlen(head));
        char line[512]; snprintf(line, sizeof line, "%.*s", n, l);
        bool ours = in && *line != ';' && strstr(line, "gyro_aim.prx");
        if (ours) has = true;
        if (out && !ours) fputs(line, out);
        if (in && *l == '[' && set == 1 && !found) { fprintf(out, "%s" PRX "\n", e ? "" : "\n"); found = true; }
        l += n;
    }
    if (out) {
        if (set == 1 && !found) fprintf(out, "\n%s\n" PRX "\n", head);
        fclose(out);
    }
    free(src);
    return set < 0 ? has : true;
}

static int cmp(const void *a, const void *b) { return strcmp(((const Game *)a)->name, ((const Game *)b)->name); }
static bool has_plugin(const char *id) { return plugin_edit("default", -1) || plugin_edit(id, -1); }
static bool ini_on(const char *id) {
    const char *s = ini_table_get_entry(ini, id, "Enabled");
    if (!s) s = ini_table_get_entry(ini, "default", "Enabled");
    return !s || !strcmp(s, "true") || !strcmp(s, "1");
}
static void scan(void) {
    const char *roots[] = { "/user/app", "/mnt/ext0/user/app", "/mnt/ext1/user/app" };
    ngames = 0;
    for (int r = 0; r < 3; r++) {
        DIR *d = opendir(roots[r]);
        struct dirent *e;
        if (!d) continue;
        while ((e = readdir(d)) && ngames < 512) {
            if (strlen(e->d_name) != 9 || !strcmp(e->d_name, "GYRO00001")) continue;
            Game *g = &games[ngames];
            memcpy(g->id, e->d_name, 10);
            load_name(g);
            g->on = has_plugin(g->id) && ini_on(g->id);
            ngames++;
        }
        closedir(d);
    }
    qsort(games, ngames, sizeof *games, cmp);
}

/* ---- per-game settings ---- */
typedef struct { const char *key, *en, *ru; float min, max, step, def; int type; } Opt; /* 0 num, 1 bool, 2 mode, 3 curve, 4 flick */
static const Opt opts[] = {
    { "Enabled", "Gyro aiming", "Гироскоп", 0, 1, 1, 1, 1 },
    { "", "Calibrate gamepad (hold still)", "Калибровать геймпад (не двигать)", 0, 0, 0, 0, 5 },
    { "ActivationMode", "Activation", "Когда работает", 0, 3, 1, DEF_ACTIVATION, 2 },
    { "SensitivityH", "Horizontal sensitivity", "Чувствительность по горизонтали", 0.1f, 4, 0.05f, DEF_SENS, 0 },
    { "SensitivityV", "Vertical sensitivity", "Чувствительность по вертикали", 0.1f, 4, 0.05f, DEF_SENS, 0 },
    { "GainValues_H", "Response curve", "Кривая отклика", 0, 2, 1, DEF_CURVE, 3 },
    { "DeadZone", "Dead zone", "Мёртвая зона", 0, 0.2f, 0.005f, DEF_DEAD_ZONE, 0 },
    { "LowPassAlpha", "Filter (lower = smoother)", "Фильтр (меньше = плавнее)", 0.05f, 1, 0.05f, DEF_LOWPASS, 0 },
    { "TriggerThreshold", "Trigger threshold", "Порог триггера", 10, 255, 5, DEF_TRIGGER, 0 },
    { "DriftCorrectionEnabled", "Drift correction", "Коррекция дрейфа", 0, 1, 1, DEF_DRIFT, 1 },
    { "InvertX", "Invert X", "Инверсия X", 0, 1, 1, DEF_INVERT_X, 1 },
    { "InvertY", "Invert Y", "Инверсия Y", 0, 1, 1, DEF_INVERT_Y, 1 },
    { "YawFromZ", "Turn with Z axis", "Поворот по оси Z", 0, 1, 1, DEF_YAW_FROM_Z, 1 },
    { "FlickSuppressionSamples", "Flick suppression", "Подавление рывка", 0, 1, 1, 1, 4 },
};
#define NOPT (int)(sizeof opts / sizeof *opts)
static const char *curves[] = { CURVE_CALM, CURVE_STANDARD, CURVE_SHARP };
static float val[NOPT], orig[NOPT];

static void load_game(const char *id) {
    for (int i = 0; i < NOPT; i++) {
        const Opt *o = &opts[i];
        const char *s = ini_table_get_entry(ini, id, o->key);
        if (!s) s = ini_table_get_entry(ini, "default", o->key);
        val[i] = o->def;
        if (!s) continue;
        if (o->type == 3) val[i] = -1; /* custom unless matched */
        if (o->type == 1) val[i] = !strcmp(s, "true") || !strcmp(s, "1");
        else if (o->type == 3) { for (int c = 0; c < 3; c++) if (!strcmp(s, curves[c])) val[i] = c; }
        else if (o->type == 4) val[i] = atoi(s) > 0;
        else val[i] = atof(s);
        if (o->type == 2 && (val[i] < 0 || val[i] > 3)) val[i] = DEF_ACTIVATION;
    }
    if (!has_plugin(id)) val[0] = 0; /* gyro is off until the plugin is added */
    memcpy(orig, val, sizeof val);
}
static bool save_game(const char *id) {
    for (int i = 0; i < NOPT; i++) {
        char s[64];
        int t = opts[i].type;
        if (t == 5 || val[i] == orig[i] || (t == 3 && val[i] < 0)) continue;
        if (t == 1) snprintf(s, sizeof s, "%s", val[i] ? "true" : "false");
        else if (t == 3) {
            snprintf(s, sizeof s, "%s", curves[(int)val[i]]);
            ini_table_create_entry(ini, id, "GainRates_H", CURVE_RATES);
        } else if (t == 4) snprintf(s, sizeof s, "%d", val[i] ? DEF_FLICK_SAMPLES : 0);
        else snprintf(s, sizeof s, opts[i].step < 1 ? "%.3f" : "%.0f", val[i]);
        ini_table_create_entry(ini, id, opts[i].key, s);
    }
    return ini_table_write_to_file(ini, CFG);
}

/* The Enabled switch applies at once; the first "on" also adds the plugin. */
static bool set_gyro(Game *g, bool on) {
    if (on && !has_plugin(g->id) && !plugin_edit(g->id, 1)) return false;
    ini_table_create_entry(ini, g->id, "Enabled", on ? "true" : "false");
    if (!ini_table_write_to_file(ini, CFG)) return false;
    g->on = on;
    val[0] = orig[0] = on;
    return true;
}

/* ---- one-click calibration: the plugin loads the stored result at game start ---- */
static int cal_state, cal_n; /* 0 idle, 1 running, 2 done, 3 moved, 4 write failed */
static uint64_t cal_start;
static float cal_sum[3], cal_lo[3], cal_hi[3];
static void cal_step(const OrbisPadData *p, uint64_t ms) {
    if (cal_state != 1 || ms - cal_start < 1000) return; /* let the button press settle */
    float v[3] = { p->vel.x, p->vel.y, p->vel.z };
    for (int i = 0; i < 3; i++) {
        if (!cal_n || v[i] < cal_lo[i]) cal_lo[i] = v[i];
        if (!cal_n || v[i] > cal_hi[i]) cal_hi[i] = v[i];
        cal_sum[i] += v[i];
        if (cal_hi[i] - cal_lo[i] > 0.35f) { cal_state = 3; return; }
    }
    cal_n++;
    if (ms - cal_start < 3000) return;
    for (int i = 0; i < 3; i++) if (fabsf(cal_sum[i] / cal_n) > 0.2f) { cal_state = 3; return; }
    FILE *f = fopen(BIAS_PATH, "w");
    cal_state = 4;
    if (!f) return;
    fprintf(f, "%f %f %f\n", cal_sum[0] / cal_n, cal_sum[1] / cal_n, cal_sum[2] / cal_n);
    if (!fclose(f)) cal_state = 2;
}

static void box(int x, int y, int w, int h, int r, uint32_t c) { /* rounded rectangle */
    for (int j = 0; j < h; j++) {
        int d = j < r ? r - j : j >= h - r ? j - (h - r - 1) : 0, s = 0;
        while ((s + 1) * (s + 1) <= r * r - d * d) s++;
        int in = d ? r - s : 0;
        rect(x + in, y + j, w - 2 * in, 1, c);
    }
}
static void panel(int x, int y, int w, int h, int r, uint32_t edge, uint32_t fill) {
    box(x, y, w, h, r, edge);
    box(x + 2, y + 2, w - 4, h - 4, r - 2, fill);
}
static void crosshair(int cx, int cy, int r, uint32_t c, uint32_t bg) {
    box(cx - r, cy - r, 2 * r, 2 * r, r, c);
    box(cx - r + 4, cy - r + 4, 2 * r - 8, 2 * r - 8, r - 4, bg);
    rect(cx - r - 7, cy - 2, 16, 4, c); rect(cx + r - 9, cy - 2, 16, 4, c);
    rect(cx - 2, cy - r - 7, 4, 16, c); rect(cx - 2, cy + r - 9, 4, 16, c);
    box(cx - 5, cy - 5, 10, 10, 5, c);
}
static int hint(int x, const char *icon, const char *label) {
    box(x, 1005, 44, 44, 22, 0xFF142448);
    text(x + 11, 1011, icon, 0, 0xFF60D0FF, W);
    return text(x + 54, 1011, label, 0, 0xFFD0DCF0, W) + 34;
}

/* ---- app settings: language and the in-game menu ---- */
static int settings, srow, m_on = 1, m_hold = DEF_HOLD_MS;
static void set_lang(int l) {
    lang = l;
    FILE *f = fopen(GH "/gyroaim.lang", "w");
    if (f) { fputc('0' + lang, f); fclose(f); }
}
static int menu_get(const char *key, int def) {
    const char *s = ini_table_get_entry(ini, "menu", key);
    return s ? atoi(s) : def;
}
static void menu_load(void) {
    m_on = menu_get("Enabled", 1) != 0;
    m_hold = menu_get("HoldMs", DEF_HOLD_MS); if (m_hold < 0 || m_hold > MAX_HOLD_MS) m_hold = DEF_HOLD_MS;
}
static bool menu_save(void) {
    char s[16];
    snprintf(s, sizeof s, "%d", m_on); ini_table_create_entry(ini, "menu", "Enabled", s);
    snprintf(s, sizeof s, "%d", m_hold); ini_table_create_entry(ini, "menu", "HoldMs", s);
    return ini_table_write_to_file(ini, CFG);
}
static void up_text(char *b, int cap) {
    switch (up_state) {
    case UP_CHECKING: snprintf(b, cap, "%s", T("Checking...", "Проверка...")); break;
    case UP_LATEST: snprintf(b, cap, "%s", T("Up to date", "Обновлений нет")); break;
    case UP_AVAILABLE: snprintf(b, cap, "%s %s", T("Install", "Установить"), up_version); break;
    case UP_DOWNLOADING: snprintf(b, cap, "%s %d%%", T("Downloading", "Загрузка"), up_percent); break;
    case UP_INSTALLING: snprintf(b, cap, "%s", T("Installing", "Установка")); break;
    case UP_FAILED: snprintf(b, cap, "%s %d: 0x%X / %X", T("Error, step", "Ошибка, шаг"), up_step, (unsigned)up_error, (unsigned)up_ssl); break;
    default: snprintf(b, cap, "%s", T("Check", "Проверить"));
    }
}
static void draw_popup(void) {
    char b[96];
    panel(460, 340, 1000, 340, 24, 0xFF38C0FF, 0xFF0A1838);
    snprintf(b, sizeof b, "%s %s", T("Update available:", "Доступно обновление:"), up_version);
    if (up_state == UP_DOWNLOADING || up_state == UP_FAILED) up_text(b, sizeof b);
    if (up_state == UP_INSTALLING) snprintf(b, sizeof b, "%s", T("Installing, the app will close", "Установка, приложение закроется"));
    text(500, 380, b, 0, 0xFFFFFFFF, 1440);
    if (up_state == UP_INSTALLING) text(500, 450, T("Reopen it after the notification", "Откройте после уведомления"), 0, 0xFFD0DCF0, 1440);
    if (up_state == UP_FAILED) text(500, 450, T("Install the PKG from the GitHub release", "Установите PKG из релиза на GitHub"), 0, 0xFFD0DCF0, 1440);
    text(500, 590, up_state == UP_INSTALLING ? "" : up_state == UP_AVAILABLE ? T("✕ Install     ○ Later", "✕ Установить     ○ Позже") : up_state == UP_DOWNLOADING ? T("Please wait", "Подождите") : T("○ Close", "○ Закрыть"), 0, 0xFF60D0FF, 1440);
}
static void draw_settings(void) {
    char hold[24];
    if (m_hold) snprintf(hold, sizeof hold, "%.1f %s", m_hold / 1000.0, T("s", "с"));
    else snprintf(hold, sizeof hold, "%s", T("Instant", "Сразу"));
    const char *names[] = { T("Language", "Язык"), T("In-game menu", "Меню в игре"), T("Hold time", "Время удержания"), T("Update", "Обновление") };
    char up[64], ver[48];
    up_text(up, sizeof up);
    snprintf(ver, sizeof ver, "%s %s", T("Version", "Версия"), APP_VERSION);
    const char *vals[] = { T("English", "Русский"), m_on ? T("On", "Вкл") : T("Off", "Выкл"), hold, up };
    panel(360, 180, 1200, 560, 24, 0xFF1A3A78, 0xFF07112A);
    text(400, 205, T("Settings", "Настройки"), 1, 0xFFFFFFFF, W);
    for (int i = 0; i < 4; i++) {
        int y = 300 + i * 90;
        panel(390, y, 1140, 72, 16, i == srow ? 0xFF38C0FF : 0xFF17305E, i == srow ? 0xFF0E4AB0 : 0xFF0C1B3C);
        text(420, y + 20, names[i], 0, 0xFFFFFFFF, 1100);
        text(1130, y + 20, vals[i], 0, 0xFF60D0FF, 1510);
    }
    text(1300, 205, ver, 0, 0xFF8FA0C0, 1540);
    text(400, 690, T("Menu changes apply at the next game start", "Настройки меню действуют после перезапуска игры"), 0, 0xFF8FA0C0, W);
    panel(40, 992, 1840, 70, 24, 0xFF1A3A78, 0xFF07112A);
    int x = hint(60, "↕", T("Select", "Выбор"));
    x = hint(x, "↔", T("Change", "Изменить"));
    hint(x, "○", T("Save and back", "Сохранить и назад"));
}

static void draw(int sel, int row, bool edit, const char *msg) {
    for (int y = 0; y < HT; y++) rect(0, y, W, 1, 0xFF000000 | (4 + y / 200) << 16 | (9 + y / 90) << 8 | (22 + y / 30));
    for (int x = 900; x < W; x++) { /* light streak */
        int y = 130 - (x - 900) * (x - 900) / 9000;
        rect(x, y - 3, 1, 9, 0xFF0A2A66); rect(x, y, 1, 3, 0xFF1A7CFF);
    }
    panel(40, 22, 104, 104, 22, 0xFF1C5ACB, 0xFF0A1C44);
    crosshair(92, 74, 28, 0xFF30B8FF, 0xFF0A1C44);
    int x = text(172, 26, "GYRO ", 1, 0xFFFFFFFF, W);
    text(x, 26, "AIM", 1, 0xFF2AA8FF, W);
    text(174, 90, "PS4 Homebrew", 0, 0xFF8FA0C0, W);
    text(1520, 40, msg, 0, 0xFF40E080, W);

    if (settings) { draw_settings(); return; }
    panel(40, 150, 650, 830, 24, 0xFF1A3A78, 0xFF07112A);
    box(68, 178, 44, 28, 12, 0xFF30B8FF); /* gamepad */
    box(75, 186, 10, 10, 5, 0xFF07112A); box(96, 186, 10, 10, 5, 0xFF07112A);
    text(128, 176, T("Games", "Игры"), 0, 0xFFFFFFFF, W);
    int top = sel / PAGE * PAGE;
    for (int i = top; i < ngames && i < top + PAGE; i++) {
        int y = 228 + (i - top) * 52;
        if (i == sel) {
            panel(54, y, 622, 50, 14, 0xFF38C0FF, edit ? 0xFF123872 : 0xFF0A62E8);
            text(644, y + 9, "→", 0, 0xFFFFFFFF, W);
        }
        if (games[i].on) box(68, y + 18, 14, 14, 4, 0xFF30E8B0);
        text(98, y + 9, games[i].name, 0, 0xFFFFFFFF, 636);
    }
    if (!ngames) text(68, 240, T("No games found", "Игры не найдены"), 0, 0xFFFF8080, 680);
    else {
        char b[96];
        panel(710, 150, 1170, 100, 24, 0xFF1C5ACB, 0xFF0A1838);
        text(740, 152, games[sel].name, 1, 0xFFFFFFFF, 1860);
        snprintf(b, sizeof b, "%s  |  %s", games[sel].id, games[sel].on ? T("Gyro on", "Гироскоп включён") : T("Gyro off", "Гироскоп выключен"));
        text(742, 212, b, 0, games[sel].on ? 0xFF30E8B0 : 0xFF8FA0C0, W);
        panel(710, 258, 1170, 722, 24, 0xFF1A3A78, 0xFF07112A);
        static const char *icons[] = { "◎", "⊕", "↻", "↔", "↕", "↗", "◉", "≈", "▼", "⊕", "⇄", "⇅", "Z", "↯" };
        for (int i = 0; i < NOPT; i++) {
            const Opt *o = &opts[i];
            int y = 266 + i * 50;
            bool cur = edit && i == row;
            uint32_t bg = cur ? 0xFF0E4AB0 : 0xFF0C1B3C;
            panel(722, y, 1146, 47, 12, cur ? 0xFF38C0FF : 0xFF17305E, bg);
            text(744, y + 7, icons[i], 0, 0xFF30B8FF, W);
            text(796, y + 7, T(o->en, o->ru), 0, 0xFFFFFFFF, 1340);
            if (o->type == 5) {
                const char *cals[] = { T("Press ✕", "Нажмите ✕"), T("Hold still...", "Замрите..."), T("Done", "Готово"), T("Moved, retry", "Двигали, ещё раз"), T("Write failed", "Ошибка записи") };
                text(1500, y + 7, cals[cal_state], 0, 0xFF60D0FF, 1860);
            } else if (o->type == 1 || o->type == 4) {
                box(1766, y + 7, 76, 34, 17, val[i] ? 0xFF1078FF : 0xFF2C3858);
                box(val[i] ? 1811 : 1770, y + 13, 26, 26, 13, 0xFFFFFFFF);
            } else if (o->type == 0) {
                int fill = (int)(380 * (val[i] - o->min) / (o->max - o->min));
                box(1360, y + 20, 380, 8, 4, 0xFF1D2C52);
                if (fill > 8) box(1360, y + 20, fill, 8, 4, 0xFF18A8FF);
                box(1350 + (fill < 0 ? 0 : fill), y + 14, 20, 20, 10, 0xFFE8F4FF);
                snprintf(b, sizeof b, o->step < 1 ? "%.3f" : "%.0f", val[i]);
                text(1766, y + 7, b, 0, 0xFF60D0FF, W);
            } else {
                const char *m[] = { T("Always", "Всегда"), "L2", "R2", T("L2 or R2", "L2 или R2") };
                const char *c[] = { T("Calm", "Плавная"), T("Standard", "Стандарт"), T("Sharp", "Резкая") };
                panel(1600, y + 4, 242, 39, 10, 0xFF23427C, 0xFF081230);
                text(1622, y + 8, o->type == 2 ? m[(int)val[i]] : val[i] < 0 ? T("Custom", "Своя") : c[(int)val[i]], 0, 0xFF60D0FF, 1840);
            }
        }
    }
    panel(40, 992, 1840, 70, 24, 0xFF1A3A78, 0xFF07112A);
    int hx = hint(60, "✕", edit ? T("Change", "Изменить") : T("Open", "Открыть"));
    if (edit) { hx = hint(hx, "△", T("Reset", "Сбросить")); hx = hint(hx, "○", T("Save and back", "Сохранить и назад")); }
    else { hx = hint(hx, "↕", T("Select", "Выбор")); hx = hint(hx, "△", T("Settings", "Настройки")); }
    text(1690, 1011, T("OPTIONS: RU", "OPTIONS: EN"), 0, 0xFF8FA0C0, W);
}

static void video_init(void) {
    video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, 0);
    size_t one = (W * HT * 4 + 0x1FFFFF) & ~0x1FFFFF;
    off_t off = 0; void *mem = NULL;
    sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), one * 2, 0x200000, 3, &off);
    sceKernelMapDirectMemory(&mem, one * 2, 0x33, 0, off, 0x200000);
    fb[0] = mem; fb[1] = (uint32_t *)((char *)mem + one);
    OrbisVideoOutBufferAttribute a;
    sceVideoOutSetBufferAttribute(&a, 0x80000000, 1, 0, W, HT, W);
    sceVideoOutRegisterBuffers(video, 0, (void **)fb, 2, &a);
    sceVideoOutSetFlipRate(video, 0);
}

static bool install_prx(const char *data, size_t n) {
    if (!data || !n) return false;
    mkdir(GH, 0777); mkdir(GH "/plugins", 0777);
    FILE *f = fopen(PRX, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    if (fclose(f)) ok = false;
    chmod(PRX, 0777);
    return ok;
}
static uint64_t now_ms(void) { struct timeval t; gettimeofday(&t, NULL); return t.tv_sec * 1000ULL + t.tv_usec / 1000; }

int main(void) {
    size_t prx_len = 0;
    char *prx = slurp("/app0/gyro_aim.prx", &prx_len); /* must happen before the jailbreak */
    /* leave the app sandbox so /user/app and /data/GoldHEN are reachable */
    static uint64_t cred[64]; /* larger than struct jbc_cred */
    jbc_get_cred(cred);
    static uint64_t sandbox[64];
    memcpy(sandbox, cred, sizeof cred); /* restored before the app exits */
    jbc_jailbreak_cred(cred);
    jbc_set_cred(cred);
    DIR *probe = opendir("/user/app");
    bool jail = probe != NULL;
    if (probe) closedir(probe);
    video_init();
    sceUserServiceInitialize(NULL);
    int user = 0;
    sceUserServiceGetInitialUser(&user);
    scePadInit();
    int pad = scePadOpen(user, 0, 0, NULL);
    FILE *lf = fopen(GH "/gyroaim.lang", "r");
    if (lf) { lang = fgetc(lf) == '1'; fclose(lf); }
    bool installed = install_prx(prx, prx_len);
    free(prx);
    ini = ini_table_create();
    ini_table_read_from_file(ini, CFG);
    menu_load();
    scan();
    sceSystemServiceHideSplashScreen();

    int sel = 0, row = 0, buf = 0;
    unsigned last = 0;
    uint64_t repeat_at = 0;
    bool dirty = true;
    uint32_t *back = malloc(W * HT * 4);
    if (!back) return 1;
    bool edit = false, popup = false, offered = false;
    int seen_state = -1, seen_percent = -1;
    up_cleanup();
    if (strcmp(APP_VERSION, "0.0")) up_check(); /* dev builds do not nag */
    const char *msg = !jail ? T("No GoldHEN access", "Нет доступа GoldHEN")
                    : installed ? T("Plugin installed", "Плагин установлен") : T("Plugin copy FAILED", "Плагин НЕ скопирован");
    for (;;) {
        OrbisPadData p;
        unsigned b = 0;
        if (scePadReadState(pad, &p) == 0) {
            b = p.buttons;
            int sx = p.leftStick.x - 128, sy = p.leftStick.y - 128; /* left stick acts as d-pad */
            if (abs(sx) > abs(sy)) { if (sx > 64) b |= ORBIS_PAD_BUTTON_RIGHT; else if (sx < -64) b |= ORBIS_PAD_BUTTON_LEFT; }
            else { if (sy > 64) b |= ORBIS_PAD_BUTTON_DOWN; else if (sy < -64) b |= ORBIS_PAD_BUTTON_UP; }
        }
        if (cal_state == 1) { cal_step(&p, now_ms()); if (cal_state != 1) dirty = true; }
        unsigned hit = b & ~last;
        unsigned rep = b & (ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT | ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1);
        if (b != last) repeat_at = now_ms() + 350;                     /* delay before repeating */
        else if (rep && now_ms() >= repeat_at) { hit = rep; repeat_at = now_ms() + 80; }
        if (hit) dirty = true;
        last = b;
        int dy = !!(hit & ORBIS_PAD_BUTTON_DOWN) - !!(hit & ORBIS_PAD_BUTTON_UP);
        int dx = !!(hit & ORBIS_PAD_BUTTON_RIGHT) - !!(hit & ORBIS_PAD_BUTTON_LEFT);
        if (hit & ORBIS_PAD_BUTTON_OPTIONS) { set_lang(lang ^ 1); scan(); msg = ""; }
        if (up_state != seen_state || up_percent != seen_percent) { seen_state = up_state; seen_percent = up_percent; dirty = true; }
        if (up_state == UP_AVAILABLE && !offered) { offered = popup = true; hit = 0; }
        if (popup) { /* owns the pad while shown */
            if (hit & ORBIS_PAD_BUTTON_CROSS) up_install(user);
            if ((hit & ORBIS_PAD_BUTTON_CIRCLE) && up_state != UP_DOWNLOADING) popup = false;
            hit = 0; dx = dy = 0;
        }
        if (settings) {
            srow = (srow + dy + 4) % 4;
            if (hit & ORBIS_PAD_BUTTON_CROSS) dx = 1;
            if (srow == 3) {
                if (hit & ORBIS_PAD_BUTTON_CROSS) { if (up_state == UP_AVAILABLE) { popup = true; up_install(user); } else up_check(); }
            } else if (dx) {
                if (srow == 0) { set_lang(lang ^ 1); scan(); msg = ""; }
                else if (srow == 1) m_on = !m_on;
                else { m_hold += dx * 500; m_hold = m_hold < 0 ? 0 : m_hold > MAX_HOLD_MS ? MAX_HOLD_MS : m_hold; }
            }
            if (hit & ORBIS_PAD_BUTTON_CIRCLE) { msg = menu_save() ? T("Saved", "Сохранено") : T("Save failed", "Ошибка записи"); settings = 0; }
        } else if (!edit && (hit & ORBIS_PAD_BUTTON_TRIANGLE)) {
            settings = 1; srow = 0; msg = "";
        } else if (ngames) {
            Game *g = &games[sel];
            if (!edit) {
                int page = !!(hit & ORBIS_PAD_BUTTON_R1) - !!(hit & ORBIS_PAD_BUTTON_L1);
                sel += dy + page * PAGE;
                sel = sel < 0 ? 0 : sel >= ngames ? ngames - 1 : sel;
                if (hit & ORBIS_PAD_BUTTON_CROSS) {
                    g = &games[sel];
                    load_game(g->id); edit = true; row = 0; msg = ""; cal_state = 0;
                }
            } else {
                const Opt *o = &opts[row];
                row = (row + dy + NOPT) % NOPT;
                o = &opts[row];
                if (hit & ORBIS_PAD_BUTTON_CROSS) dx = 1;
                if (o->type == 5) {
                    if ((hit & ORBIS_PAD_BUTTON_CROSS) && cal_state != 1) {
                        cal_state = 1; cal_n = 0; cal_start = now_ms();
                        memset(cal_sum, 0, sizeof cal_sum);
                    }
                } else if (dx && row == 0) {
                    if (!set_gyro(g, !val[0])) msg = T("Save failed", "Ошибка записи");
                } else if (dx) {
                    val[row] += dx * o->step;
                    bool wrap = o->type != 0;
                    if (val[row] > o->max + 0.0001f) val[row] = wrap ? o->min : o->max;
                    if (val[row] < o->min) val[row] = wrap ? o->max : o->min;
                }
                if (hit & ORBIS_PAD_BUTTON_TRIANGLE) for (int i = 1; i < NOPT; i++) val[i] = opts[i].def;
                if (hit & ORBIS_PAD_BUTTON_CIRCLE) {
                    msg = save_game(g->id) ? T("Saved", "Сохранено") : T("Save failed", "Ошибка записи");
                    edit = false;
                }
            }
        }
        if (!dirty) { sceKernelUsleep(10000); continue; }
        dirty = false;
        if (!edit && ngames) load_game(games[sel].id); /* show this game's real values while browsing */
        px = back;
        draw(sel, row, edit, msg);
        if (popup) draw_popup();
        memcpy(fb[buf], back, W * HT * 4);
        sceVideoOutSubmitFlip(video, buf, 1, 0);
        while (sceVideoOutIsFlipPending(video) > 0) sceKernelUsleep(2000);
        buf ^= 1;
        if (up_state == UP_INSTALLING) { /* the system installs; get out of its way */
            sceKernelUsleep(3000000);
            jbc_set_cred(sandbox);
            sceSystemServiceLoadExec("exit", NULL);
            for (;;) sceKernelUsleep(100000);
        }
    }
}