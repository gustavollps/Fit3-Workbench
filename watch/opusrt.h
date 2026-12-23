/* Opus runtime of the Music engine: loads the codec plugin (/user/appdata/music/opuscodec.f3x, an F3LB file, opuscodec_api.h) into an app_malloc block, allocates the decoder, encoder
   and feed state in a second block, and hands the engine one OpusRt. Pure logic over callbacks for the file system and the allocator (the band passes f_open/f_read and
   app_malloc, the host test passes memory files and a fake heap), so every failure path is tested. Header-only, C99, 32-bit maths. docs/music-opus.md "Opus playback".
   Memory: two blocks, freed together by opusrt_free; nothing is allocated after load. The two blocks together stay within HG_OPUS_BLOCKS (heapguard.h) and the load is refused while the Map is open
   (the two-sided heap guard: OrIo.map_live / opus_live are MsvShared.pad bytes). The file's 64-byte header is fully checked before anything is allocated. Include after <string.h>. */
#ifndef OPUSRT_H
#define OPUSRT_H
#include <stdint.h>
#include <string.h>
#include "opuscodec_api.h"
#include "opusfeed.h"
#include "heapguard.h"
#include "musicdir.h"
#include "codec-study/f3lb_loader.h"    /* shared with the benchmark app (unmodified): header and CRC checks, relocation */

#define OR_PLUGIN_PATH MUSIC_DIR "/opuscodec.f3x"    /* moved from /user/opuscodec.f3x by the companion (BandMigration.MUSIC) */
#define OR_PLUGIN_MAX (80u * 1024u)     /* the largest plugin file the engine maps (header included); the current build is 58,370 B. The companion's push cap (BandLibs.CATALOG maxBytes) is larger: a bigger file is refused here, not on the band's disk */
#define OR_DEC_MAX (64u * 1024u)        /* sanity bounds on what the plugin reports (decoder state is about 18 KB) */
#define OR_SBC_MAX (4u * 1024u)
/* why a load failed; the engine maps these to Music screen texts */
enum { OR_OK = 0, OR_NO_FILE, OR_SIZE, OR_NO_MEM, OR_READ, OR_DAMAGED, OR_VERSION, OR_STATE, OR_MAP_OPEN };   /* OR_MAP_OPEN: the Map is open, nothing was allocated */

typedef struct OrIo {
    int32_t (*open)(const char *path);                       /* a descriptor, or < 0 */
    int32_t (*read)(int32_t fd, void *p, uint32_t n);        /* bytes read, <= 0 at the end or on error */
    void (*close)(int32_t fd);
    void *(*alloc)(uint32_t n);                              /* 0 on failure; the result must be 8-aligned (checked here too) */
    void (*release)(void *p);
    volatile uint8_t *map_live, *opus_live;                  /* MsvShared.pad bytes (heapguard.h), or 0 = no guard (host tests) */
} OrIo;

typedef struct OpusRt {
    const OpusCodecApi *api; void *plugin_blk, *state_blk;
    void *dec, *sbc; OpusFeed *feed; uint32_t plugin_bytes, state_bytes;
} OpusRt;

static int or_read_all(const OrIo *io, int32_t fd, uint8_t *p, uint32_t n) {
    uint32_t got = 0;
    while (got < n) { int32_t r = io->read(fd, p + got, n - got); if (r <= 0) return 0; got += (uint32_t)r; }
    return 1;
}
static uint32_t or_up8(uint32_t n) { return (n + 7u) & ~7u; }
static int or_aligned(const void *p) { return p && !((uintptr_t)p & 7u); }

/* The 64-byte header checked on its own, before any memory is allocated: magic, header CRC, version, ABI, id, reserved bytes, and sizes that agree and are within OR_PLUGIN_MAX.
   OR_OK or the reason. The same rules as lb_check (the payload CRC and the file length are checked after the read). */
static int or_hdr(const uint8_t *h) {
    uint32_t psize, isize, aoff, rlen, i;
    if (h[0] != 'F' || h[1] != '3' || h[2] != 'L' || h[3] != 'B' || lb_crc32(h, 60) != lb_rd32(h + 60)) return OR_DAMAGED;
    if ((h[4] | (uint32_t)h[5] << 8) != 1u || (h[6] | (uint32_t)h[7] << 8) != OC_ABI || !lb_id_is(h + 8, OC_ID)) return OR_VERSION;
    for (i = 44; i < 60; i++) if (h[i]) return OR_DAMAGED;
    psize = lb_rd32(h + 24); isize = lb_rd32(h + 32); aoff = lb_rd32(h + 36); rlen = lb_rd32(h + 40);
    if (psize > OR_PLUGIN_MAX - LB_HDR || psize < 16u) return OR_SIZE;
    if (isize > psize || rlen != psize - isize || (isize & 3u) || isize < 16u || (aoff & 3u) || aoff >= isize) return OR_DAMAGED;
    return OR_OK;
}
/* Reads the plugin file, checks it (header first, then sizes, payload CRC, id, ABI), relocates it in place and returns its anchor in *api. On failure nothing stays allocated;
   a damaged or foreign header costs no allocation at all. */
static int or_map(const OrIo *io, const char *path, void **blk, const OpusCodecApi **api, uint32_t *bytes) {
    uint8_t hdr[LB_HDR], *f; uint32_t len; LbInfo in; int32_t fd; int r; uint8_t extra;
    fd = io->open(path); if (fd < 0) return OR_NO_FILE;
    if (!or_read_all(io, fd, hdr, LB_HDR)) { io->close(fd); return OR_SIZE; }
    r = or_hdr(hdr);
    if (r) { io->close(fd); return r; }
    len = LB_HDR + lb_rd32(hdr + 24);
    f = (uint8_t *)io->alloc(len);
    if (!or_aligned(f)) { io->close(fd); if (f) io->release(f); return OR_NO_MEM; }
    memcpy(f, hdr, LB_HDR);
    if (!or_read_all(io, fd, f + LB_HDR, len - LB_HDR) || io->read(fd, &extra, 1) > 0) { io->close(fd); io->release(f); return OR_READ; }   /* short, or longer than its header says */
    io->close(fd);
    r = lb_check(f, len, OC_ID, OC_ABI, OR_PLUGIN_MAX, &in);
    if (r) { io->release(f); return r == LB_ABI || r == LB_ID || r == LB_VERSION ? OR_VERSION : OR_DAMAGED; }
    if (((uintptr_t)(f + in.image_off) & 3u) || in.app_off + 8u + 4u * OC_FUNCS > in.image_size) { io->release(f); return OR_DAMAGED; }
    if (lb_relocate(f + in.image_off, in.image_size, f + in.reloc_off, in.reloc_len, (uint32_t)(uintptr_t)(f + in.image_off) - LB_LINK_BASE)) { io->release(f); return OR_DAMAGED; }
    *api = (const OpusCodecApi *)(f + in.image_off + in.app_off);
    if ((*api)->magic != OC_MAGIC || (*api)->abi != OC_ABI) { io->release(f); return OR_VERSION; }
    *blk = f; *bytes = len;
    return OR_OK;
}
/* Allocates the state block for an already mapped plugin and resets the codec. Returns the runtime in *out (it lives at the start of the state block). */
static int or_state(const OrIo *io, void *plugin_blk, const OpusCodecApi *api, uint32_t plugin_bytes, OpusRt **out) {
    uint32_t db = api->decoder_bytes(), sb = api->sbc_bytes(), total; uint8_t *b; OpusRt *rt;
    if (db < 64u || db > OR_DEC_MAX || sb < 16u || sb > OR_SBC_MAX) { io->release(plugin_blk); return OR_VERSION; }
    total = or_up8((uint32_t)sizeof(OpusRt)) + or_up8(db) + or_up8(sb) + or_up8((uint32_t)sizeof(OpusFeed));
    if (or_up8(plugin_bytes) + total > HG_OPUS_BLOCKS) { io->release(plugin_blk); return OR_VERSION; }   /* the Map's budget (heapguard.h) assumes the two blocks stay within HG_OPUS_BLOCKS */
    b = (uint8_t *)io->alloc(total);
    if (!or_aligned(b)) { if (b) io->release(b); io->release(plugin_blk); return OR_NO_MEM; }
    memset(b, 0, total);
    rt = (OpusRt *)b; rt->api = api; rt->plugin_blk = plugin_blk; rt->state_blk = b; rt->plugin_bytes = plugin_bytes; rt->state_bytes = total;
    rt->dec = b + or_up8((uint32_t)sizeof(OpusRt)); rt->sbc = (uint8_t *)rt->dec + or_up8(db); rt->feed = (OpusFeed *)((uint8_t *)rt->sbc + or_up8(sb));
    if (api->init(rt->dec, rt->sbc)) { io->release(b); io->release(plugin_blk); return OR_STATE; }
    *out = rt;
    return OR_OK;
}
typedef int (*OrLoadFn)(const OrIo *io, OpusRt **out);
static int or_load_blocks(const OrIo *io, OpusRt **out) {
    void *blk = 0; const OpusCodecApi *api = 0; uint32_t bytes = 0; int r = or_map(io, OR_PLUGIN_PATH, &blk, &api, &bytes);
    return r ? r : or_state(io, blk, api, bytes, out);
}
/* The two-sided heap guard around a load (`fn` is or_load_blocks; the host test passes stand-ins): opus_live is set before anything is allocated, and the load is refused (OR_MAP_OPEN,
   `fn` not called, nothing allocated) when the Map's mark is set. opus_live stays set while the blocks live and is cleared by opusrt_free or by any failure of `fn`. */
static int or_guarded(const OrIo *io, OpusRt **out, OrLoadFn fn) {
    int r;
    if (!hg_opus_acquire(io->map_live, io->opus_live)) return OR_MAP_OPEN;
    r = fn(io, out);
    if (r) hg_opus_release(io->opus_live);
    return r;
}
static int opusrt_load(const OrIo *io, OpusRt **out) { return or_guarded(io, out, or_load_blocks); }
/* frees both blocks (the plugin's code must not be running: the engine thread is the only caller into it) and clears the Opus mark */
static void opusrt_free(const OrIo *io, OpusRt *rt) { void *p = rt->plugin_blk, *s = rt->state_blk; io->release(s); io->release(p); hg_opus_release(io->opus_live); }
#endif
