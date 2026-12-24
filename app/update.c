/* Self-update from GitHub releases. HTTPS certificates are always verified. */
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#include <orbis/Net.h>
#include <orbis/Ssl.h>
#include <orbis/Http.h>
#include <orbis/Bgft.h>
#include <orbis/AppInstUtil.h>
#include "update.h"
#include "certs.h"
#include "sha256.h"


#define API "https://api.github.com/repos/kiabi-design/Gyro-ps4/releases/latest"
/* Temporary: the installer needs a file; it is removed on the next start. */
#define PKG "/data/GoldHEN/gyro_update.pkg"
#define CONTENT_ID "IV0000-GYRO00001_00-GYROAIM000000000"

volatile int up_state, up_percent, up_error, up_step; /* step: 0 net, 1-4 install */
char up_version[32];
static char url[1024], want_sha[65];
/* tmpl verifies certificates (release info); dl does not (the file, checked by hash). */
static int http_ctx, tmpl, dl, user_id;
int up_ssl;

#define TRY(x) do { int r_ = (x); if (r_ < 0) { up_error = r_; return false; } } while (0)

static bool net_init(void) {
    static bool done;
    if (done) return true;
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL);
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP);
    sceNetInit();
    int pool = sceNetPoolCreate("gyroupd", 64 * 1024, 0);
    TRY(pool);
    int ssl = sceSslInit(512 * 1024);
    TRY(ssl);
    TRY(http_ctx = sceHttpInit(pool, ssl, 512 * 1024));
    TRY(sceHttpsLoadCert(http_ctx, NCERTS, (void *)cert_list, NULL, NULL));
    TRY(tmpl = sceHttpCreateTemplate(http_ctx, "GyroAim-updater", 2 /* HTTP/1.1 */, 1));
    sceHttpSetAutoRedirect(tmpl, 1);
    /* GitHub's download redirect sends ~5.5 KB of headers; the default limit is 5000. */
    sceHttpSetResponseHeaderMaxSize(tmpl, 64 * 1024);
    TRY(dl = sceHttpCreateTemplate(http_ctx, "GyroAim-updater", 2, 1));
    sceHttpSetAutoRedirect(dl, 1);
    sceHttpSetResponseHeaderMaxSize(dl, 64 * 1024);
    /* The console rejects the certificate of GitHub's download host. The file is
       instead compared with the SHA-256 received over the verified connection. */
    sceHttpsDisableOption(dl, 0x01 | 0x04 | 0x08 | 0x10 | 0x20);
    return done = true;
}

/* GET u into a file, or into buf (cap includes the terminator). */
static bool get(int t, const char *u, FILE *f, char *buf, size_t cap) {
    int conn = sceHttpCreateConnectionWithURL(t, u, false);
    TRY(conn);
    bool ok = false;
    int req = sceHttpCreateRequestWithURL(conn, 0 /* GET */, u, 0);
    if (req < 0) up_error = req;
    else {
        int status = 0, r = sceHttpSendRequest(req, NULL, 0);
        if (r >= 0) r = sceHttpGetStatusCode(req, &status);
        if (r < 0) {
            int se = 0; unsigned detail = 0;
            up_error = r;
            sceHttpsGetSslError(req, &se, &detail);
            up_ssl = (int)detail;
        }
        else if (status != 200) up_error = status;
        else {
            int lentype = 0; size_t total = 0, have = 0;
            if (sceHttpGetResponseContentLength(req, &lentype, &total) < 0 || lentype) total = 0;
            static char chunk[64 * 1024];
            int n;
            while ((n = sceHttpReadData(req, chunk, sizeof chunk)) > 0) {
                if (f) { if (fwrite(chunk, 1, n, f) != (size_t)n) break; }
                else { if (have + n >= cap) break; memcpy(buf + have, chunk, n); }
                have += n;
                if (f && total) up_percent = (int)(have * 100 / total);
            }
            ok = n == 0 && (!total || have == total);
            if (!ok) up_error = n < 0 ? n : -1;
            if (ok && buf) buf[have] = 0;
        }
        sceHttpDeleteRequest(req);
    }
    sceHttpDeleteConnection(conn);
    return ok;
}

/* The string value that follows "key": */
static const char *json_str(const char *p, const char *key, char *out, size_t cap) {
    p = strstr(p, key);
    if (!p || !(p = strchr(p + strlen(key), ':')) || !(p = strchr(p, '"'))) return NULL;
    const char *e = strchr(++p, '"');
    if (!e || (size_t)(e - p) >= cap) return NULL;
    memcpy(out, p, e - p);
    out[e - p] = 0;
    return e;
}
static long vnum(const char *s) { /* "v1.2.3" -> 1002003 */
    int a = 0, b = 0, c = 0;
    if (*s == 'v' || *s == 'V') s++;
    sscanf(s, "%d.%d.%d", &a, &b, &c);
    return a * 1000000L + b * 1000L + c;
}

static void *check_thread(void *arg) {
    static char json[256 * 1024];
    char tag[32], link[1024];
    if (!net_init() || !get(tmpl, API, NULL, json, sizeof json) || !json_str(json, "\"tag_name\"", tag, sizeof tag)) {
        up_state = up_error == 404 ? UP_LATEST : UP_FAILED; /* 404: no releases yet */
        return arg;
    }
    url[0] = 0;
    want_sha[0] = 0;
    const char *p = json, *from = json;
    while ((p = json_str(p, "\"browser_download_url\"", link, sizeof link)))
        if (strlen(link) > 4 && !strcmp(link + strlen(link) - 4, ".pkg")) {
            strcpy(url, link);
            char d[80]; /* this asset's "digest" sits before its download url */
            const char *q = from;
            while ((q = strstr(q, "\"digest\"")) && q < p) {
                if (json_str(q, "\"digest\"", d, sizeof d) && !strncmp(d, "sha256:", 7) && strlen(d) == 71) strcpy(want_sha, d + 7);
                q += 8;
            }
            break;
        } else from = p;
    snprintf(up_version, sizeof up_version, "%s", tag + (*tag == 'v' || *tag == 'V'));
    up_state = url[0] && vnum(up_version) > vnum(APP_VERSION) ? UP_AVAILABLE : UP_LATEST;
    return arg;
}

void up_cleanup(void) { remove(PKG); remove(PKG ".part"); }

static bool install(void) {
    mkdir("/data/GoldHEN", 0777);
    FILE *f = fopen(PKG ".part", "wb");
    if (!f) { up_error = -2; return false; }
    bool ok = want_sha[0] && get(dl, url, f, NULL, 0);
    if (!want_sha[0]) up_error = -4; /* release has no checksum */
    if (fclose(f)) ok = false;
    char magic[4] = { 0 };
    size_t size = 0;
    if (ok && (f = fopen(PKG ".part", "rb"))) {
        if (fread(magic, 1, 4, f) != 4) magic[0] = 0;
        fseek(f, 0, SEEK_END); size = ftell(f);
        fclose(f);
    }
    if (!ok || memcmp(magic, "\x7f" "CNT", 4)) { remove(PKG ".part"); return false; }
    char got[65];
    if (!sha256_file(PKG ".part", got) || strcmp(got, want_sha)) { up_error = -5; remove(PKG ".part"); return false; }
    remove(PKG);
    if (rename(PKG ".part", PKG)) { up_error = -3; return false; }

    up_state = UP_INSTALLING;
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_APP_INST_UTIL);
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_BGFT);
    up_step = 1;
    TRY(sceAppInstUtilInitialize());
    up_step = 2;
    static OrbisBgftInitParams init;
    if (!init.heap) {
        init.heapSize = 1024 * 1024;
        init.heap = malloc(init.heapSize);
        TRY(sceBgftServiceIntInit(&init));
    }
    OrbisBgftDownloadParamEx p;
    memset(&p, 0, sizeof p);
    p.params.packageType = "PS4GD"; /* CATEGORY "gd" from param.sfo */
    p.params.packageSubType = "";
    p.params.userId = user_id;
    p.params.entitlementType = 5;
    p.params.id = CONTENT_ID;
    p.params.contentUrl = "/user" PKG; /* /data as the system service sees it */
    p.params.contentName = "Gyro Aim";
    p.params.iconPath = "";
    p.params.playgoScenarioId = "0";
    p.params.option = ORBIS_BGFT_TASK_OPT_DISABLE_CDN_QUERY_PARAM;
    p.params.packageSize = (uint32_t)size;
    OrbisBgftTaskId task = -1;
    up_step = 3;
    TRY(sceBgftServiceIntDownloadRegisterTaskByStorageEx(&p, &task));
    up_step = 4;
    TRY(sceBgftServiceDownloadStartTask(task));
    return true;
}
static void *install_thread(void *arg) {
    if (!install()) { /* success stays UP_INSTALLING */
        up_cleanup();
        up_state = UP_FAILED;
    }
    return arg;
}

static void start(void *(*fn)(void *), int state) {
    pthread_t t;
    up_state = state; up_error = 0; up_percent = 0; up_step = 0; up_ssl = 0;
    if (pthread_create(&t, NULL, fn, NULL)) up_state = UP_FAILED;
    else pthread_detach(t);
}
void up_check(void) { if (up_state != UP_DOWNLOADING && up_state != UP_INSTALLING && up_state != UP_CHECKING) start(check_thread, UP_CHECKING); }
void up_install(int user) { if (up_state == UP_AVAILABLE) { user_id = user; start(install_thread, UP_DOWNLOADING); } }
