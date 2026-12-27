/* Updater helper. An app cannot replace itself (BGFT answers 0x80990088), so it sends this
   program to GoldHEN's PayLoader and exits. Once the app is gone: uninstall, then install.
   Everything that can be checked is checked before the old version is removed. */
#include <dlfcn.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ps4/kernel.h>

#define JOB    "/data/GoldHEN/gyro_update.job" /* "pid userId" from the app */
#define READY  "/data/GoldHEN/gyro_update.ready"
#define LOG    "/data/GoldHEN/gyro_update.log"
#define PKG    "/data/pkg/GyroAim_update.pkg"
#define BACKUP "/data/pkg/GyroAim_backup.pkg" /* for a manual install if anything fails */
#define TITLE  "GYRO00001"
#define AUTHID_SHELLCORE 0x3800000000000010ULL

struct bgft_param {
    int32_t userId, entitlementType;
    const char *id, *contentUrl, *contentExUrl, *contentName, *iconPath, *skuId;
    uint32_t option;
    const char *playgoScenarioId, *releaseDate, *packageType, *packageSubType;
    uint64_t packageSize;
};
struct bgft_param_ex { struct bgft_param params; uint32_t slot; };
_Static_assert(sizeof(struct bgft_param) == 104, "BGFT ABI");
_Static_assert(offsetof(struct bgft_param, packageSize) == 96, "BGFT ABI");
struct bgft_init { void *heap; size_t size; };

struct notify { char unused[45]; char message[3075]; };
int sceKernelSendNotificationRequest(int, struct notify *, size_t, int);

static void say(const char *text) {
    struct notify n;
    memset(&n, 0, sizeof n);
    snprintf(n.message, sizeof n.message, "%s", text);
    sceKernelSendNotificationRequest(0, &n, sizeof n, 0);
}
static void logl(const char *fmt, ...) {
    FILE *f = fopen(LOG, "a");
    if (!f) return;
    va_list a; va_start(a, fmt); fputs("helper: ", f); vfprintf(f, fmt, a); va_end(a);
    fputc('\n', f);
    fclose(f);
}

static long copy(const char *from, const char *to) {
    static char buf[64 * 1024];
    FILE *in = fopen(from, "rb"), *out = in ? fopen(to, "wb") : NULL;
    long total = -1;
    if (out) {
        size_t n;
        total = 0;
        while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
            if (fwrite(buf, 1, n, out) != n) { total = -1; break; }
            total += n;
        }
        if (fclose(out) || ferror(in)) total = -1;
    }
    if (in) fclose(in);
    return total;
}

/* The package must be a PKG of this very app. */
static int our_pkg(const char *path) {
    unsigned char h[0x70];
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(h, 1, sizeof h, f);
    fclose(f);
    return n == sizeof h && !memcmp(h, "\x7f" "CNT", 4) && !memcmp(h + 0x47, TITLE, 9);
}

int main(void) {
    int pid = 0, user = 0;
    FILE *f = fopen(JOB, "r");
    if (!f || fscanf(f, "%d %d", &pid, &user) != 2 || pid <= 1) { logl("no job"); return 1; }
    fclose(f);
    remove(JOB);
    logl("started, app pid %d, user %d", pid, user);

    void *hb = dlopen("/system/common/lib/libSceBgft.sprx", RTLD_LAZY);
    void *ha = dlopen("/system/common/lib/libSceAppInstUtil.sprx", RTLD_LAZY);
    if (!hb || !ha) { logl("modules: bgft %p, appinst %p", hb, ha); return 1; }
    int (*bgft_init_)(struct bgft_init *) = (void *)dlsym(hb, "sceBgftServiceIntInit");
    int (*reg)(struct bgft_param_ex *, int *) = (void *)dlsym(hb, "sceBgftServiceIntDownloadRegisterTaskByStorageEx");
    int (*start)(int) = (void *)dlsym(hb, "sceBgftServiceDownloadStartTask");
    int (*app_init)(void) = (void *)dlsym(ha, "sceAppInstUtilInitialize");
    int (*uninstall)(const char *) = (void *)dlsym(ha, "sceAppInstUtilAppUnInstall");
    if (!bgft_init_ || !reg || !start || !app_init || !uninstall) { logl("symbol missing"); return 1; }

    if (!our_pkg(PKG)) { logl("bad package"); return 1; }
    mkdir("/data/pkg", 0777);
    long size = copy(PKG, BACKUP);
    if (size <= 0) { logl("backup failed"); return 1; }

    uint64_t authid = kernel_get_ucred_authid(-1);
    if (kernel_set_ucred_authid(-1, AUTHID_SHELLCORE)) { logl("authid failed"); return 1; }
    static struct bgft_init ip;
    ip.size = 1024 * 1024;
    ip.heap = calloc(1, ip.size);
    int ri = app_init(), rb = ip.heap ? bgft_init_(&ip) : -1;
    logl("init: appinst 0x%08X, bgft 0x%08X", ri, rb);
    if (ri < 0 || (rb < 0 && (uint32_t)rb != 0x80990001)) goto restore;

    /* the app closes only after seeing this */
    if (!(f = fopen(READY, "w"))) goto restore;
    fclose(f);
    int gone = 0;
    for (int i = 0; i < 120 && !(gone = kill(pid, 0) && errno == ESRCH); i++) usleep(500 * 1000);
    if (!gone) { logl("the app did not close"); goto restore; }
    sleep(3);

    int r = uninstall(TITLE);
    logl("uninstall: 0x%08X", r);
    sleep(2);
    struct stat st;
    if (!stat("/user/app/" TITLE "/app.pkg", &st)) {
        say("Gyro Aim: update not installed, the old version is kept");
        goto restore;
    }

    struct bgft_param_ex p;
    memset(&p, 0, sizeof p);
    p.params.userId = user;
    p.params.entitlementType = 5;
    p.params.id = "";
    p.params.contentUrl = "/user" PKG;
    p.params.contentName = "Gyro Aim";
    p.params.iconPath = "";
    p.params.option = 0x10000; /* no CDN query parameter */
    p.params.playgoScenarioId = "0";
    p.params.packageType = "";
    p.params.packageSubType = "";
    p.params.packageSize = (uint64_t)size;
    int task = -1;
    r = reg(&p, &task);
    logl("register: 0x%08X, task %d", r, task);
    if (!r && task >= 0) {
        r = start(task);
        logl("start: 0x%08X", r); /* a registered task often starts by itself */
    }
    for (int i = 0; i < 60 && stat("/user/app/" TITLE "/app.pkg", &st); i++) sleep(2);
    if (!stat("/user/app/" TITLE "/app.pkg", &st)) {
        logl("installed, %lld bytes", (long long)st.st_size);
        say("Gyro Aim updated. Open the app again");
    } else {
        logl("not installed");
        say("Gyro Aim: install /data/pkg/GyroAim_backup.pkg with Package Installer");
    }
restore:
    kernel_set_ucred_authid(-1, authid);
    return 0;
}
