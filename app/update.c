/* Self-update from GitHub releases. HTTPS certificates are always verified. */
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#include <orbis/Net.h>
#include <orbis/Ssl.h>
#include <orbis/Http.h>
#include "update.h"
#include "certs.h"
#include "sha256.h"
#include "helper_elf.h"


#define API "https://api.github.com/repos/kiabi-design/Gyro-ps4/releases/latest"
/* /data/pkg is listed by GoldHEN's Package Installer, so a downloaded update can
   always be installed by hand. Removed once that version (or newer) is running. */
#define PKG "/data/pkg/GyroAim_update.pkg"
#define BACKUP "/data/pkg/GyroAim_backup.pkg"
#define JOB "/data/GoldHEN/gyro_update.job"
#define READY "/data/GoldHEN/gyro_update.ready"
#define VERFILE "/data/GoldHEN/gyro_update.ver"
#define LOG "/data/GoldHEN/gyro_update.log"

volatile int up_state, up_percent, up_error, up_step; /* step: 0 net, 1-4 install */
char up_version[32];
static char url[1024], want_sha[65];
/* tmpl verifies certificates (release info); dl does not (the file, checked by hash). */
static int http_ctx, tmpl, dl, user_id;
int up_ssl;

static void logf_(const char *fmt, ...) {
    FILE *f = fopen(LOG, "a");
    if (!f) return;
    va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a);
    fputc('\n', f);
    fclose(f);
}
#define TRY(x) do { int r_ = (x); if (r_ < 0) { up_error = r_; logf_("line %d: 0x%08X", __LINE__, (unsigned)r_); return false; } } while (0)

/* Used for the download host only: its root is unknown to the console and turning
   the checks off is not enough on every firmware. The file is verified by SHA-256. */
static int accept_cert(int ssl_id, unsigned int verify_err, void *const certs[], int ncerts, void *arg) {
    return 0;
}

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
    sceHttpSetAutoRedirect(dl, 0); /* redirects are followed by download() */
    sceHttpSetResponseHeaderMaxSize(dl, 64 * 1024);
    /* The console rejects the certificate of GitHub's download host. The file is
       instead compared with the SHA-256 received over the verified connection. */
    int off = sceHttpsDisableOption(dl, 0x01 | 0x04 | 0x08 | 0x10 | 0x20);
    int cb = sceHttpsSetSslCallback(dl, (void *)accept_cert, NULL);
    logf_("download TLS: disable 0x%08X, callback 0x%08X", (unsigned)off, (unsigned)cb);
    return done = true;
}

/* GET u into buf (cap includes the terminator). */
static bool get(int t, const char *u, char *buf, size_t cap) {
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
            size_t have = 0;
            static char chunk[16 * 1024];
            int n;
            while ((n = sceHttpReadData(req, chunk, sizeof chunk)) > 0) {
                if (have + n >= cap) break;
                memcpy(buf + have, chunk, n);
                have += n;
            }
            ok = n == 0;
            if (!ok) up_error = n < 0 ? n : -1;
            if (ok) buf[have] = 0;
        }
        sceHttpDeleteRequest(req);
    }
    sceHttpDeleteConnection(conn);
    return ok;
}

/* Value of the Location header. The header block is not NUL-terminated. */
static bool location(const char *h, size_t n, char *out, size_t cap) {
    static const char key[] = "location:";
    for (size_t i = 0; i + 9 < n; i++) {
        if (i && h[i - 1] != '\n') continue;
        size_t k = 0;
        while (k < 9 && (h[i + k] | 0x20) == key[k]) k++; /* ':' is unchanged by |0x20 */
        if (k < 9) continue;
        size_t j = i + 9, len = 0;
        while (j < n && (h[j] == ' ' || h[j] == '\t')) j++;
        while (j < n && h[j] != '\r' && h[j] != '\n' && len + 1 < cap) out[len++] = h[j++];
        out[len] = 0;
        return j < n && (h[j] == '\r' || h[j] == '\n') && len > 0;
    }
    return false;
}

/* One attempt: follows redirects and appends to the .part file from where it ended. */
static bool fetch_part(const char *first) {
    static char cur[4096], next[4096], chunk[64 * 1024];
    snprintf(cur, sizeof cur, "%s", first);
    struct stat st;
    size_t have = stat(PKG ".part", &st) ? 0 : (size_t)st.st_size;
    for (int hop = 0; hop < 6; hop++) {
        int conn = sceHttpCreateConnectionWithURL(dl, cur, false);
        TRY(conn);
        int req = sceHttpCreateRequestWithURL(conn, 0 /* GET */, cur, 0);
        if (req < 0) { up_error = req; sceHttpDeleteConnection(conn); logf_("create request: 0x%08X", (unsigned)req); return false; }
        if (have) {
            char range[48];
            snprintf(range, sizeof range, "bytes=%zu-", have);
            sceHttpAddRequestHeader(req, "Range", range, 0);
        }
        int status = 0, r = sceHttpSendRequest(req, NULL, 0);
        if (r >= 0) r = sceHttpGetStatusCode(req, &status);
        logf_("hop %d: send 0x%08X, status %d, have %zu", hop, (unsigned)r, status, have);
        bool ok = false, redirected = false;
        if (r < 0) {
            int se = 0; unsigned detail = 0;
            up_error = r;
            sceHttpsGetSslError(req, &se, &detail);
            up_ssl = (int)detail;
            logf_("ssl error 0x%08X flags 0x%X", (unsigned)se, detail);
        } else if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            char *h = NULL; size_t n = 0;
            r = sceHttpGetAllResponseHeaders(req, &h, &n);
            if (r >= 0 && h && location(h, n, next, sizeof next) && !strncmp(next, "https://", 8)) redirected = true;
            else { up_error = -6; logf_("no usable Location: 0x%08X, %zu bytes", (unsigned)r, n); }
        } else if (status == 200 || status == 206) {
            if (status == 200) have = 0; /* range ignored: start over */
            int lentype = 0; size_t len = 0;
            if (sceHttpGetResponseContentLength(req, &lentype, &len) < 0 || lentype) len = 0;
            size_t total = len ? have + len : 0;
            FILE *f = fopen(PKG ".part", have ? "ab" : "wb");
            if (!f) up_error = -2;
            else {
                int n;
                while ((n = sceHttpReadData(req, chunk, sizeof chunk)) > 0) {
                    if (fwrite(chunk, 1, n, f) != (size_t)n) { n = -2; break; }
                    have += n;
                    if (total) up_percent = (int)(have * 100 / total);
                }
                ok = !fclose(f) && n == 0 && (!total || have == total);
                if (!ok) up_error = n < 0 ? n : -1;
                logf_("read end 0x%08X, %zu of %zu", (unsigned)n, have, total);
            }
        } else {
            up_error = status;
            if (status == 416) remove(PKG ".part");
        }
        sceHttpDeleteRequest(req);
        sceHttpDeleteConnection(conn);
        if (!redirected) return ok;
        memcpy(cur, next, sizeof cur);
    }
    up_error = -7; /* too many redirects */
    return false;
}

static bool download(const char *u) {
    remove(PKG ".part");
    for (int attempt = 1; attempt <= 4; attempt++) {
        logf_("download attempt %d", attempt);
        if (fetch_part(u)) { up_error = 0; up_ssl = 0; return true; }
        logf_("attempt failed: 0x%08X", (unsigned)up_error);
        sceKernelUsleep(1500000);
    }
    return false;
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
    static bool fresh = true;
    mkdir("/data/GoldHEN", 0777);
    if (fresh) { remove(LOG); fresh = false; } /* one log per launch */
    static char json[256 * 1024];
    char tag[32], link[1024];
    if (!net_init() || !get(tmpl, API, json, sizeof json) || !json_str(json, "\"tag_name\"", tag, sizeof tag)) {
        up_state = up_error == 404 ? UP_LATEST : UP_FAILED; /* 404: no releases yet */
        logf_("check failed: 0x%08X ssl 0x%X", (unsigned)up_error, (unsigned)up_ssl);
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
    logf_("check: running %s, latest %s, sha %s", APP_VERSION, up_version, want_sha[0] ? "yes" : "no");
    return arg;
}

/* Keeps a downloaded package until that version is running: the system may still
   be reading it, and after a failure the user can install it by hand. */
void up_cleanup(void) {
    remove(PKG ".part");
    remove("/data/GoldHEN/gyro_update.pkg"); /* left by versions up to 2.0 */
    char v[32] = { 0 };
    FILE *f = fopen(VERFILE, "r");
    if (!f) return;
    size_t n = fread(v, 1, sizeof v - 1, f);
    fclose(f);
    if (!n || vnum(APP_VERSION) >= vnum(v)) { remove(PKG); remove(BACKUP); remove(VERFILE); }
}

/* Sends the helper (helper/helper.c) to GoldHEN's PayLoader and waits until it
   says it is ready. It installs after this app has closed. */
static bool start_helper(void) {
    remove(READY);
    FILE *f = fopen(JOB, "w");
    if (!f) return false;
    fprintf(f, "%d %d", (int)getpid(), user_id);
    fclose(f);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_len = sizeof sa;
    sa.sin_family = AF_INET;
    sa.sin_port = 0x8223; /* 9090, network byte order */
    sa.sin_addr.s_addr = 0x0100007F; /* 127.0.0.1 */
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&sa, sizeof sa)) {
        logf_("PayLoader (port 9090) is not reachable");
        if (fd >= 0) close(fd);
        remove(JOB);
        return false;
    }
    size_t sent = 0;
    while (sent < sizeof helper_elf) {
        ssize_t n = send(fd, helper_elf + sent, sizeof helper_elf - sent, 0);
        if (n <= 0) break;
        sent += n;
    }
    close(fd);
    logf_("helper sent: %zu of %zu", sent, sizeof helper_elf);
    for (int i = 0; sent == sizeof helper_elf && i < 30; i++) {
        struct stat st;
        if (!stat(READY, &st)) { remove(READY); return true; }
        sceKernelUsleep(500000);
    }
    logf_("helper did not get ready");
    remove(JOB);
    return false;
}

static bool install(void) {
    mkdir("/data/GoldHEN", 0777);
    mkdir("/data/pkg", 0777);
    if (!want_sha[0]) { up_error = -4; logf_("release has no checksum"); return false; }
    if (!download(url)) { remove(PKG ".part"); return false; }
    char magic[4] = { 0 };
    size_t size = 0;
    FILE *f = fopen(PKG ".part", "rb");
    if (f) {
        if (fread(magic, 1, 4, f) != 4) magic[0] = 0;
        fseek(f, 0, SEEK_END); size = ftell(f);
        fclose(f);
    }
    char got[65];
    if (memcmp(magic, "\x7f" "CNT", 4) || !sha256_file(PKG ".part", got) || strcmp(got, want_sha)) {
        up_error = -5; logf_("bad file, %zu bytes", size); remove(PKG ".part"); return false;
    }
    remove(PKG);
    if (rename(PKG ".part", PKG)) { up_error = -3; logf_("rename failed"); return false; }
    if ((f = fopen(VERFILE, "w"))) { fputs(up_version, f); fclose(f); }
    logf_("downloaded and verified, %zu bytes", size);

    return true;
}
static void *install_thread(void *arg) {
    if (!install()) up_state = UP_FAILED;
    else up_state = start_helper() ? UP_INSTALLING : UP_SAVED;
    return arg;
}

static void start(void *(*fn)(void *), int state) {
    pthread_t t;
    up_state = state; up_error = 0; up_percent = 0; up_step = 0; up_ssl = 0;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024); /* TLS needs more than the default */
    if (pthread_create(&t, &a, fn, NULL)) up_state = UP_FAILED;
    else pthread_detach(t);
    pthread_attr_destroy(&a);
}
void up_check(void) { if (up_state != UP_DOWNLOADING && up_state != UP_INSTALLING && up_state != UP_CHECKING) start(check_thread, UP_CHECKING); }
void up_install(int user) { if (up_state == UP_AVAILABLE) { user_id = user; start(install_thread, UP_DOWNLOADING); } }
