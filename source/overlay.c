/* Draws the menu bitmap onto the game's frame with a compute pass (method from VCFG, MIT). */
#include <Common.h>
#include <orbis/libkernel.h>
#include <stdbool.h>
#include <string.h>
#include "menu.h"
#include "osd8.h"

#define NBM 5
#define LABEL 0xF000 /* between the tables and the bitmaps */
#define BM_STEP ((MENU_BM_MAX + 0xFFF) & ~0xFFF)
#define SCRATCH (0x10000 + (size_t)NBM * BM_STEP)
#define MEM_SZ 0x400000
_Static_assert(SCRATCH + MENU_SCRATCH <= MEM_SZ, "menu buffers");

typedef struct { uint32_t format, tiling, aspect, width, height, pitch, option, reserved; } VoAttr;
int32_t sceGnmSubmitCommandBuffers(uint32_t, void **, uint32_t *, void **, uint32_t *);
int32_t sceGnmSubmitAndFlipCommandBuffers(uint32_t, void **, uint32_t *, void **, uint32_t *, uint32_t, uint32_t, uint32_t, int64_t);
int32_t sceGnmSubmitAndFlipCommandBuffersForWorkload(uint32_t, uint32_t, void **, uint32_t *, void **, uint32_t *, uint32_t, uint32_t, uint32_t, int64_t);
int32_t sceVideoOutRegisterBuffers(int32_t, int32_t, void *const *, int32_t, const VoAttr *);
int32_t sceVideoOutSubmitFlip(int32_t, int32_t, int32_t, int64_t);
int neo_mode(void) __asm__("sceKernelIsNeoMode");

HOOK_INIT(sceVideoOutRegisterBuffers);
HOOK_INIT(sceVideoOutSubmitFlip);
HOOK_INIT(sceGnmSubmitAndFlipCommandBuffers);
HOOK_INIT(sceGnmSubmitAndFlipCommandBuffersForWorkload);

static VoAttr attr;
static void *frames[16];
static uint8_t *mem;
static unsigned frame_no;

static int32_t sceVideoOutRegisterBuffers_hook(int32_t h, int32_t start, void *const *a, int32_t n, const VoAttr *at) {
    int32_t r = HOOK_CONTINUE(sceVideoOutRegisterBuffers, int32_t (*)(int32_t, int32_t, void *const *, int32_t, const VoAttr *), h, start, a, n, at);
    if (r >= 0 && a && at) {
        attr = *at;
        for (int i = 0; i < n && start + i < 16; i++) frames[start + i] = a[i];
    }
    return r;
}

#define PKT3(op, n, st) (0xC0000000u | (((n) - 1u) << 16) | ((op) << 8) | ((st) << 1))
#define ACQUIRE(cntl) do { *p++ = PKT3(0x58u, 6u, 0u); *p++ = (cntl); *p++ = 0xFFFFFFFFu; *p++ = 0; *p++ = 0; *p++ = 0; *p++ = 0x0A; } while (0)
#define EVENT(e) do { *p++ = PKT3(0x46u, 1u, 0u); *p++ = (e); } while (0)

static void make_v(uint32_t *v, const void *a, uint32_t bytes) {
    uint64_t x = (uint64_t)(uintptr_t)a;
    v[0] = (uint32_t)x; v[1] = (uint32_t)(x >> 32) & 0xFFFF; v[2] = bytes; v[3] = 0x00027FAC;
}

/* Builds the draw commands for frame `index`; returns the number of dwords, 0 if it cannot draw. */
static uint32_t build(uint32_t index, uint32_t **dcb, uint32_t done) { /* done != 0: signal when drawn */
    if (!mem || !menu_visible() || index >= 16 || !frames[index] || attr.width < 1280) return 0;
    uint32_t dfmt = (attr.format >> 24) == 0x80 ? 10 : (attr.format >> 24) == 0x88 ? 9 : 0;
    if (!dfmt) return 0;

    uint8_t *bm = mem + 0x10000 + (size_t)(frame_no % NBM) * BM_STEP;
    uint32_t *tb = (uint32_t *)(mem + 0x1000 + (frame_no % 16) * 0x800), *p = tb + 0x100;
    frame_no++;
    int level = attr.width >= 1900 ? 2 : attr.width >= 1500 ? 1 : 0, pw, ph;
    menu_render(bm, mem + SCRATCH, attr.format == 0x80002200, level, &pw, &ph);

    uint32_t ss = 0, w = pw, h = ph, x0 = attr.width - w - 24, y0 = 24; /* drawn at frame size: 1:1 */
    uint64_t img = (uint64_t)(uintptr_t)frames[index], tbl = (uint64_t)(uintptr_t)tb, pgm = (uint64_t)(uintptr_t)mem;
    uint32_t tile = attr.tiling == 0 ? 10 : 8;

    memset(tb, 0, 0x240);
    uint32_t *t = tb + 8; /* image descriptor of the game's frame */
    t[0] = (uint32_t)(img >> 8);
    t[1] = (uint32_t)((img >> 40) & 0xFF) | (dfmt << 20);
    t[2] = (attr.width - 1) | ((attr.height - 1) << 14);
    t[3] = 4u | (5u << 3) | (6u << 6) | (7u << 9) | (tile << 20) | (9u << 28);
    t[4] = (attr.pitch - 1) << 13;
    t[6] = neo_mode() && tile != 8 ? (1u << 24) : 0;
    make_v(tb + 128, bm, 1024);
    make_v(tb + 132, bm + 1024, w * h);
    tb[138] = x0 | (ss << 12) | (y0 << 16);
    tb[139] = (w / 16) | ((h / 16) << 8) | (255u << 16) | (2u << 24);

    *dcb = p;
    EVENT(0x407); EVENT(0x410);         /* wait for the game's compute and pixel work */
    ACQUIRE(0x82003FC0);                /* flush colour buffers */
    ACQUIRE(0x80C40000);
    ACQUIRE(0x88400000);                /* shader caches */
    *p++ = PKT3(0x76u, 4u, 1u); *p++ = 0x204; *p++ = 0; *p++ = 0; *p++ = 0;
    *p++ = PKT3(0x76u, 4u, 1u); *p++ = 0x207; *p++ = 64; *p++ = 1; *p++ = 1;
    *p++ = PKT3(0x76u, 3u, 1u); *p++ = 0x20C; *p++ = (uint32_t)(pgm >> 8); *p++ = (uint32_t)(pgm >> 40);
    *p++ = PKT3(0x76u, 3u, 1u); *p++ = 0x212; *p++ = 0x002C00C2; *p++ = 0x00000184;
    *p++ = PKT3(0x76u, 3u, 1u); *p++ = 0x240; *p++ = (uint32_t)tbl; *p++ = (uint32_t)(tbl >> 32);
    *p++ = PKT3(0x15u, 4u, 1u); *p++ = (w + 7) / 8; *p++ = (h + 7) / 8; *p++ = 1; *p++ = 1;
    EVENT(0x407);
    ACQUIRE(0x80C40000);                /* write the result back */
    if (done) { /* end-of-pipe write of `done` to the label */
        uint64_t l = (uint64_t)(uintptr_t)(mem + LABEL);
        *p++ = PKT3(0x47u, 5u, 0u); *p++ = 0x514; *p++ = (uint32_t)l;
        *p++ = ((uint32_t)(l >> 32) & 0xFFFF) | (1u << 29); *p++ = done; *p++ = 0;
    }
    return (uint32_t)(p - *dcb);
}

/* Insert our commands just before the 64-dword flip packet that ends the game's last buffer.
   Any unexpected layout returns 0 and the frame is passed through untouched. */
typedef struct { void *d[17], *c[17]; uint32_t ds[17], cs[17], n; } Submit;
static int splice(Submit *s, uint32_t count, void **dcb, uint32_t *dsz, void **ccb, uint32_t *csz, uint32_t index) {
    if (!count || count > 15 || !dcb || !dsz) return 0;
    uint32_t last = count - 1, n = dsz[last] / 4;
    if (n < 64) return 0;
    uint32_t *tail = (uint32_t *)dcb[last] + n - 64;
    if (tail[0] != 0xC03E1000u || (tail[1] >> 8) != 0x687507u) return 0;
    uint32_t *ours, len = build(index, &ours, 0);
    if (!len) return 0;
    memcpy(ours + len, tail, 256);
    for (uint32_t i = 0; i < count; i++) {
        s->d[i] = dcb[i]; s->ds[i] = dsz[i];
        s->c[i] = ccb ? ccb[i] : NULL; s->cs[i] = csz ? csz[i] : 0;
    }
    uint32_t at = count;
    if (n == 64) at = last; else s->ds[last] = (n - 64) * 4;
    s->d[at] = ours; s->ds[at] = (len + 64) * 4; s->c[at] = NULL; s->cs[at] = 0;
    s->n = at + 1;
    return 1;
}

typedef int32_t (*FlipFn)(uint32_t, void **, uint32_t *, void **, uint32_t *, uint32_t, uint32_t, uint32_t, int64_t);
static int32_t sceGnmSubmitAndFlipCommandBuffers_hook(uint32_t count, void **dcb, uint32_t *dsz, void **ccb, uint32_t *csz,
                                                      uint32_t vo, uint32_t index, uint32_t mode, int64_t arg) {
    Submit s;
    if (splice(&s, count, dcb, dsz, ccb, csz, index))
        return HOOK_CONTINUE(sceGnmSubmitAndFlipCommandBuffers, FlipFn, s.n, s.d, s.ds, s.c, s.cs, vo, index, mode, arg);
    return HOOK_CONTINUE(sceGnmSubmitAndFlipCommandBuffers, FlipFn, count, dcb, dsz, ccb, csz, vo, index, mode, arg);
}
typedef int32_t (*FlipWFn)(uint32_t, uint32_t, void **, uint32_t *, void **, uint32_t *, uint32_t, uint32_t, uint32_t, int64_t);
static int32_t sceGnmSubmitAndFlipCommandBuffersForWorkload_hook(uint32_t wl, uint32_t count, void **dcb, uint32_t *dsz, void **ccb, uint32_t *csz,
                                                                 uint32_t vo, uint32_t index, uint32_t mode, int64_t arg) {
    Submit s;
    if (splice(&s, count, dcb, dsz, ccb, csz, index))
        return HOOK_CONTINUE(sceGnmSubmitAndFlipCommandBuffersForWorkload, FlipWFn, wl, s.n, s.d, s.ds, s.c, s.cs, vo, index, mode, arg);
    return HOOK_CONTINUE(sceGnmSubmitAndFlipCommandBuffersForWorkload, FlipWFn, wl, count, dcb, dsz, ccb, csz, vo, index, mode, arg);
}
/* games that flip through VideoOut */
static int32_t sceVideoOutSubmitFlip_hook(int32_t h, int32_t index, int32_t mode, int64_t arg) {
    static uint32_t seq;
    if (!++seq) seq = 1;
    uint32_t *ours, len = build((uint32_t)index, &ours, seq);
    if (len) {
        void *d[1] = { ours }, *c[1] = { NULL };
        uint32_t ds[1] = { len * 4 }, cs[1] = { 0 };
        /* A CPU flip does not wait for the GPU: without this the top of the menu flickers. */
        if (!sceGnmSubmitCommandBuffers(1, d, ds, c, cs))
            for (int i = 0; i < 200 && *(volatile uint32_t *)(mem + LABEL) != seq; i++) sceKernelUsleep(100);
    }
    return HOOK_CONTINUE(sceVideoOutSubmitFlip, int32_t (*)(int32_t, int32_t, int32_t, int64_t), h, index, mode, arg);
}

void overlay_load(void) {
    off_t phys = 0; void *addr = NULL;
    if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), MEM_SZ, 0x200000, 0, &phys) ||
        sceKernelMapDirectMemory(&addr, MEM_SZ, 0x33, 0, phys, 0x200000)) return;
    mem = addr;
    memcpy(mem, osd8_code, sizeof osd8_code);
    HOOK32(sceVideoOutRegisterBuffers);
    HOOK32(sceVideoOutSubmitFlip);
    HOOK32(sceGnmSubmitAndFlipCommandBuffers);
    HOOK32(sceGnmSubmitAndFlipCommandBuffersForWorkload);
}
void overlay_unload(void) {
    if (!mem) return;
    UNHOOK(sceVideoOutRegisterBuffers);
    UNHOOK(sceVideoOutSubmitFlip);
    UNHOOK(sceGnmSubmitAndFlipCommandBuffers);
    UNHOOK(sceGnmSubmitAndFlipCommandBuffersForWorkload);
}
