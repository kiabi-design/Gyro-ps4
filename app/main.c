#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <orbis/libkernel.h>
#include <orbis/VideoOut.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/SystemService.h>
#include "config.h"
#include "font.h"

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

static uint32_t *fb[2], *px;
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
        for (int j = 0; j < h; j++) for (int i = 0; i < g->w; i++) {
            unsigned a = g->a[j * g->w + i];
            if (!a) continue;
            uint32_t *d = &px[(y + j) * W + x + i], b = *d, r = 0xFF000000;
            for (int k = 0; k < 24; k += 8) r |= ((((col >> k) & 255) * a + ((b >> k) & 255) * (255 - a)) / 255) << k;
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
            g->on = plugin_edit(g->id, -1);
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
    { "ActivationMode", "Activation", "Когда работает", 0, 3, 1, 0, 2 },
    { "SensitivityH", "Horizontal sensitivity", "Чувствительность по горизонтали", 0.1f, 4, 0.05f, 1, 0 },
    { "SensitivityV", "Vertical sensitivity", "Чувствительность по вертикали", 0.1f, 4, 0.05f, 1, 0 },
    { "GainValues_H", "Response curve", "Кривая отклика", 0, 2, 1, 1, 3 },
    { "DeadZone", "Dead zone", "Мёртвая зона", 0, 0.2f, 0.005f, 0.02f, 0 },
    { "LowPassAlpha", "Filter (lower = smoother)", "Фильтр (меньше = плавнее)", 0.05f, 1, 0.05f, 0.5f, 0 },
    { "TriggerThreshold", "Trigger threshold", "Порог триггера", 10, 255, 5, 250, 0 },
    { "DriftCorrectionEnabled", "Drift correction", "Коррекция дрейфа", 0, 1, 1, 1, 1 },
    { "InvertX", "Invert X", "Инверсия X", 0, 1, 1, 1, 1 },
    { "InvertY", "Invert Y", "Инверсия Y", 0, 1, 1, 1, 1 },
    { "YawFromZ", "Turn with Z axis", "Поворот по оси Z", 0, 1, 1, 1, 1 },
    { "FlickSuppressionSamples", "Flick suppression", "Подавление рывка", 0, 1, 1, 1, 4 },
};
#define NOPT (int)(sizeof opts / sizeof *opts)
static const char *curves[] = { "100 70 50 35 25 18", "140 100 70 50 35 25", "190 140 100 70 50 35" };
static float val[NOPT];
static ini_table_s *ini;

static void load_game(const char *id) {
    for (int i = 0; i < NOPT; i++) {
        const Opt *o = &opts[i];
        const char *s = ini_table_get_entry(ini, id, o->key);
        if (!s) s = ini_table_get_entry(ini, "default", o->key);
        val[i] = o->def;
        if (!s) continue;
        if (o->type == 1) val[i] = !strcmp(s, "true") || !strcmp(s, "1");
        else if (o->type == 3) { for (int c = 0; c < 3; c++) if (!strcmp(s, curves[c])) val[i] = c; }
        else if (o->type == 4) val[i] = atoi(s) > 0;
        else val[i] = atof(s);
    }
}
static bool save_game(const char *id) {
    for (int i = 0; i < NOPT; i++) {
        char s[64];
        int t = opts[i].type;
        if (t == 1) snprintf(s, sizeof s, "%s", val[i] ? "true" : "false");
        else if (t == 3) {
            snprintf(s, sizeof s, "%s", curves[(int)val[i]]);
            ini_table_create_entry(ini, id, "GainRates_H", "0.02 0.05 0.15 0.40 1.00 100.0");
        } else if (t == 4) snprintf(s, sizeof s, "%d", val[i] ? 30 : 0);
        else snprintf(s, sizeof s, opts[i].step < 1 ? "%.3f" : "%.0f", val[i]);
        ini_table_create_entry(ini, id, opts[i].key, s);
    }
    return ini_table_write_to_file(ini, CFG);
}

static void draw(int sel, int row, bool edit, const char *msg) {
    rect(0, 0, W, HT, 0xFF050B18);
    int x = text(60, 30, "GYRO ", 1, 0xFFFFFFFF, W);
    text(x, 30, "AIM", 1, 0xFF2AA8FF, W);
    text(1500, 45, msg, 0, 0xFF40E080, W);
    text(60, 110, T("Games", "Игры"), 0, 0xFF8FA0C0, W);
    int top = sel / 16 * 16;
    for (int i = top; i < ngames && i < top + 16; i++) {
        int y = 150 + (i - top) * 52;
        if (i == sel) rect(40, y, 640, 48, edit ? 0xFF123060 : 0xFF0A5BD8);
        if (games[i].on) rect(54, y + 17, 14, 14, 0xFF30E070);
        text(84, y + 8, games[i].name, 0, 0xFFFFFFFF, 670);
    }
    if (!ngames) text(60, 160, T("No games found", "Игры не найдены"), 0, 0xFFFF8080, 700);
    else {
        text(720, 100, games[sel].name, 1, 0xFFFFFFFF, 1880);
        char b[96];
        snprintf(b, sizeof b, "%s  •  %s", games[sel].id, games[sel].on ? T("Plugin added", "Плагин добавлен") : T("Plugin not added", "Плагин не добавлен"));
        text(720, 160, b, 0, games[sel].on ? 0xFF30E070 : 0xFF8FA0C0, W);
        for (int i = 0; i < NOPT; i++) {
            const Opt *o = &opts[i];
            int y = 205 + i * 60;
            rect(720, y, 1160, 54, edit && i == row ? 0xFF0A5BD8 : 0xFF0D1830);
            text(744, y + 11, T(o->en, o->ru), 0, 0xFFFFFFFF, 1300);
            if (o->type == 1 || o->type == 4) {
                rect(1760, y + 12, 90, 30, val[i] ? 0xFF1590FF : 0xFF3A465F);
                rect(val[i] ? 1822 : 1764, y + 15, 24, 24, 0xFFFFFFFF);
            } else if (o->type == 2) {
                const char *m[] = { T("Always", "Постоянно"), "L2", "R2", T("L2 or R2", "L2 или R2") };
                text(1640, y + 11, m[(int)val[i]], 0, 0xFF60D0FF, W);
            } else if (o->type == 3) {
                const char *m[] = { T("Calm", "Плавная"), T("Standard", "Стандарт"), T("Sharp", "Резкая") };
                text(1640, y + 11, m[(int)val[i]], 0, 0xFF60D0FF, W);
            } else {
                rect(1320, y + 24, 400, 6, 0xFF29344E);
                rect(1320, y + 24, (int)(400 * (val[i] - o->min) / (o->max - o->min)), 6, 0xFF18C0FF);
                snprintf(b, sizeof b, o->step < 1 ? "%.3f" : "%.0f", val[i]);
                text(1750, y + 11, b, 0, 0xFF60D0FF, W);
            }
        }
    }
    text(60, 1020, edit ? T("←→ change   △ reset   □ add/remove plugin   ○ save and back   OPTIONS language",
                           "←→ изменить   △ сброс   □ добавить/убрать плагин   ○ сохранить и назад   OPTIONS язык")
                        : T("✕ open and add plugin   □ add/remove   L1/R1 page   OPTIONS language",
                            "✕ открыть и добавить плагин   □ добавить/убрать   L1/R1 страница   OPTIONS язык"), 0, 0xFF8FA0C0, W);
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

static void copy_prx(void) {
    size_t n; char *b = slurp("/app0/gyro_aim.prx", &n);
    mkdir(GH, 0777); mkdir(GH "/plugins", 0777);
    FILE *f = b ? fopen(PRX, "wb") : NULL;
    if (f) { fwrite(b, 1, n, f); fclose(f); }
    free(b);
}

int main(void) {
    /* leave the app sandbox so /user/app and /data/GoldHEN are reachable */
    static uint64_t cred[64]; /* larger than struct jbc_cred */
    jbc_get_cred(cred);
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
    copy_prx();
    ini = ini_table_create();
    ini_table_read_from_file(ini, CFG);
    scan();
    sceSystemServiceHideSplashScreen();

    int sel = 0, row = 0, buf = 0, held = 0;
    unsigned last = 0;
    bool edit = false;
    const char *msg = jail ? "" : "GoldHEN?!";
    for (;;) {
        OrbisPadData p;
        unsigned b = 0;
        if (scePadReadState(pad, &p) == 0) b = p.buttons;
        unsigned hit = b & ~last;
        held = b && b == last ? held + 1 : 0;
        if (held > 20 && held % 4 == 0) hit = b & (ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT);
        last = b;
        int dy = !!(hit & ORBIS_PAD_BUTTON_DOWN) - !!(hit & ORBIS_PAD_BUTTON_UP);
        int dx = !!(hit & ORBIS_PAD_BUTTON_RIGHT) - !!(hit & ORBIS_PAD_BUTTON_LEFT);
        if (hit & ORBIS_PAD_BUTTON_OPTIONS) {
            lang ^= 1;
            FILE *f = fopen(GH "/gyroaim.lang", "w");
            if (f) { fputc('0' + lang, f); fclose(f); }
            scan(); msg = "";
        }
        if (ngames) {
            Game *g = &games[sel];
            if (hit & ORBIS_PAD_BUTTON_SQUARE && plugin_edit(g->id, !g->on)) g->on = !g->on;
            if (!edit) {
                int page = !!(hit & ORBIS_PAD_BUTTON_R1) - !!(hit & ORBIS_PAD_BUTTON_L1);
                sel += dy + page * 16;
                sel = sel < 0 ? 0 : sel >= ngames ? ngames - 1 : sel;
                if (hit & ORBIS_PAD_BUTTON_CROSS) {
                    g = &games[sel];
                    if (!g->on) g->on = plugin_edit(g->id, 1);
                    load_game(g->id); edit = true; row = 0; msg = "";
                }
            } else {
                const Opt *o = &opts[row];
                row = (row + dy + NOPT) % NOPT;
                o = &opts[row];
                if (hit & ORBIS_PAD_BUTTON_CROSS) dx = 1;
                if (dx) {
                    val[row] += dx * o->step;
                    bool wrap = o->type != 0;
                    if (val[row] > o->max + 0.0001f) val[row] = wrap ? o->min : o->max;
                    if (val[row] < o->min) val[row] = wrap ? o->max : o->min;
                }
                if (hit & ORBIS_PAD_BUTTON_TRIANGLE) for (int i = 0; i < NOPT; i++) val[i] = opts[i].def;
                if (hit & ORBIS_PAD_BUTTON_CIRCLE) {
                    msg = save_game(g->id) ? T("Saved", "Сохранено") : T("Save failed", "Ошибка записи");
                    edit = false;
                }
            }
        }
        px = fb[buf];
        draw(sel, row, edit, msg);
        sceVideoOutSubmitFlip(video, buf, 1, 0);
        while (sceVideoOutIsFlipPending(video) > 0) sceKernelUsleep(2000);
        buf ^= 1;
    }
}