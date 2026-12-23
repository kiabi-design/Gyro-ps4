/* In-game mini menu: hold L3+R3. Shown through system notifications, applied live. */
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "gyro.h"
#include "pad.h"

#define CFG "/data/GoldHEN/gyroaim.ini"
#define HOLD_US 1500000
#define ITEMS 8

uint64_t sceKernelGetProcessTime(void);
typedef struct { int head[11]; char useIcon; char message[1024], icon[1024], unk[1024]; } Notify;
int sceKernelSendNotificationRequest(int dev, void *req, size_t size, int blocking);

static char title[16];
static int ru = 1, is_open, sel, wait_release;
static uint64_t since, notify_at;
static unsigned last;

static void notify(const char *text) {
    static Notify n;
    memset(&n, 0, sizeof n);
    n.head[4] = -1; /* targetId */
    snprintf(n.message, sizeof n.message, "%s", text);
    sceKernelSendNotificationRequest(0, &n, sizeof n, 0);
}

void menu_init(const char *title_id) {
    snprintf(title, sizeof title, "%s", title_id);
    FILE *f = fopen("/data/GoldHEN/gyroaim.lang", "r");
    if (f) { ru = fgetc(f) == '1'; fclose(f); }
}

static float step(float v, int d, float s, float lo, float hi) {
    v += d * s;
    return v < lo ? lo : v > hi ? hi : v;
}

static void change(int d) {
    GyroProfile p = gyro_get_profile();
    switch (sel) {
    case 0: p.enabled = !p.enabled; break;
    case 1: p.activation = (p.activation + d + 4) % 4; break;
    case 2: p.sensitivity_h = step(p.sensitivity_h, d, 0.1f, 0.1f, 4); break;
    case 3: p.sensitivity_v = step(p.sensitivity_v, d, 0.1f, 0.1f, 4); break;
    case 4: p.dead_zone = step(p.dead_zone, d, 0.005f, 0, 0.2f); break;
    case 5: p.invert_x = !p.invert_x; break;
    case 6: p.invert_y = !p.invert_y; break;
    case 7: p.yaw_from_z = !p.yaw_from_z; break;
    }
    gyro_set_profile(&p);
}

static void show(void) {
    static const char *en[] = { "Gyro", "Activation", "Sensitivity H", "Sensitivity V", "Dead zone", "Invert X", "Invert Y", "Turn with Z" };
    static const char *rus[] = { "Гироскоп", "Когда работает", "Чувств. по горизонтали", "Чувств. по вертикали", "Мёртвая зона", "Инверсия X", "Инверсия Y", "Поворот по Z" };
    GyroProfile p = gyro_get_profile();
    const char *mode[] = { ru ? "Постоянно" : "Always", "L2", "R2", ru ? "L2 или R2" : "L2 or R2" };
    const char *on = ru ? "ВКЛ" : "ON", *off = ru ? "ВЫКЛ" : "OFF";
    char v[32], msg[256];
    float num = sel == 2 ? p.sensitivity_h : sel == 3 ? p.sensitivity_v : p.dead_zone;
    bool flag = sel == 0 ? p.enabled : sel == 5 ? p.invert_x : sel == 6 ? p.invert_y : p.yaw_from_z;
    if (sel == 1) snprintf(v, sizeof v, "%s", mode[p.activation & 3]);
    else if (sel >= 2 && sel <= 4) snprintf(v, sizeof v, "%.3f", num);
    else snprintf(v, sizeof v, "%s", flag ? on : off);
    snprintf(msg, sizeof msg, "GYRO AIM %d/%d\n%s:  < %s >\n%s", sel + 1, ITEMS, ru ? rus[sel] : en[sel], v,
             ru ? "↑↓ пункт  ←→ изменить  ○ выход" : "↑↓ item  ←→ change  ○ close");
    notify(msg);
}

static void save(void) {
    GyroProfile p = gyro_get_profile();
    ini_table_s *t = ini_table_create();
    if (!t) return;
    ini_table_read_from_file(t, CFG);
    char s[32];
#define PUT(k, ...) do { snprintf(s, sizeof s, __VA_ARGS__); ini_table_create_entry(t, title, k, s); } while (0)
    PUT("Enabled", "%s", p.enabled ? "true" : "false");
    PUT("ActivationMode", "%d", p.activation);
    PUT("SensitivityH", "%.3f", p.sensitivity_h);
    PUT("SensitivityV", "%.3f", p.sensitivity_v);
    PUT("DeadZone", "%.3f", p.dead_zone);
    PUT("InvertX", "%s", p.invert_x ? "true" : "false");
    PUT("InvertY", "%s", p.invert_y ? "true" : "false");
    PUT("YawFromZ", "%s", p.yaw_from_z ? "true" : "false");
    bool ok = title[0] && ini_table_write_to_file(t, CFG);
    ini_table_destroy(t);
    notify(ok ? (ru ? "GYRO AIM: сохранено" : "GYRO AIM: saved") : (ru ? "GYRO AIM: не удалось сохранить" : "GYRO AIM: save failed"));
}

/* Returns true while the menu owns the pad; the game then sees an idle controller. */
bool menu_step(ScePadData *d) {
    if (!d->connected) return false;
    uint64_t now = sceKernelGetProcessTime();
    unsigned b = d->buttons, hit = b & ~last, combo = SCE_PAD_BUTTON_L3 | SCE_PAD_BUTTON_R3;
    last = b;
    if (!is_open) {
        if (wait_release) { if (b) goto swallow; wait_release = 0; return false; }
        if ((b & combo) != combo) { since = 0; return false; }
        if (!since) since = now;
        if (now - since < HOLD_US) return false;
        is_open = 1; sel = 0; show();
    } else {
        int dy = !!(hit & SCE_PAD_BUTTON_DOWN) - !!(hit & SCE_PAD_BUTTON_UP);
        int dx = !!(hit & SCE_PAD_BUTTON_RIGHT) - !!(hit & SCE_PAD_BUTTON_LEFT);
        if (dy) sel = (sel + dy + ITEMS) % ITEMS;
        if (dx) change(dx);
        if (dy || dx) notify_at = now + 300000; /* don't queue a toast per press */
        if (notify_at && now >= notify_at) { notify_at = 0; show(); }
        if (hit & SCE_PAD_BUTTON_CIRCLE) { is_open = 0; since = 0; notify_at = 0; wait_release = 1; save(); }
    }
swallow:
    d->buttons = 0;
    d->leftStick.x = d->leftStick.y = d->rightStick.x = d->rightStick.y = 128;
    d->analogButtons.l2 = d->analogButtons.r2 = 0;
    return true;
}
