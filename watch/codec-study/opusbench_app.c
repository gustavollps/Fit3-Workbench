/* Opus benchmark app ("Opus bench", a normal .f3x built by build_bench.py): measures, on the real band, what it costs to decode Opus (CELT-only, 48 kHz stereo, 20 ms) with a
   fixed-point libopus and to re-encode the result to SBC, with the RTOS tick (lv_tick_get, ms) as the stopwatch. Nothing is played and no Bluetooth is touched.
   Two files must be on the band before it runs (fixed paths, pushed with scripts/band-install push, docs/install.md; storage rows in docs/band-storage.md):
     /user/opusclip.f3oc    the test clip (opuspack.py), about 122 KB for 10 s at 96 kbps
     /user/appdata/music/opuscodec.f3x    the codec plugin, an F3LB library file (plugin_build.py, header contract in docs/band-storage.md): libopus CELT decoder + libsbc encoder + benchmark thread
   The app loads the plugin (header, CRC and ABI checks in f3lb_loader.h, relocation into an app_malloc block of exactly its size), allocates the decoder/SBC/PCM blocks, starts an RTOS thread
   at the Music engine's priority whose entry lives IN THE PLUGIN, then only polls the shared BenchCtx and draws it. The plugin block, the context and the thread stay until the band restarts
   (no thread exit is known, docs/music-app.md "Lifetime"); the clip and the decoder blocks are freed once the run is done. So closing the app is safe, and every further run costs the
   plugin block plus the thread stack until a band restart: restart the band after a few runs. The result text is also written to /user/opusbench.txt (one fixed path, under 400 B).
   Freestanding like every band app: no libc, no libgcc, no globals. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "codec_api.h"
#include "f3lb_loader.h"
#include "../musicdir.h"

#define CLIP_PATH "/user/opusclip.f3oc"
#define PLUGIN_PATH MUSIC_DIR "/opuscodec.f3x"
#define RESULT_PATH "/user/opusbench.txt"
#define RESULT_MAX 1024u              /* bounded text, far under the 4 KiB read limit of the companion */
#define PLUGIN_MAX (256u * 1024u)    /* the push cap (BandLibs.CATALOG maxBytes) */
#define CLIP_MAX (200u * 1024u)
#define CLIP_HDR 32u
#define BENCH_STACK 0x6000u          /* RTOS-allocated; libopus CELT uses VLAs on the stack, the plugin measures the real use */
#define BENCH_PRIO 10                /* the Music engine's priority (watch/music_app.c THREAD_PRIO): same competition for the CPU as the real player */
#define OS_THREAD_NEW 0x2c2bde08u
#define OS_THREAD_NEW_ROM 0x002d3931u
#define OS_DELAY 0x2c2be4f8u
#define OS_DELAY_ROM 0x002ccaa9u
#define os_delay(n) F(OS_DELAY, u32, (u32))(n)
typedef struct { const char *name; u32 attr_bits; void *cb_mem; u32 cb_size; void *stack_mem; u32 stack_size; i32 priority; u32 tz_module; u32 reserved; } OsThreadAttr;
typedef void *(*os_thread_new_t)(u32 func, void *arg, const OsThreadAttr *attr);

/* Everything the thread or the RTOS keeps pointing at lives in one block that is never freed (the RTOS may keep the name pointer; the thread keeps the context). */
typedef struct { OsThreadAttr attr; char tname[16]; BenchCtx ctx; } Keep;
typedef struct {
    lv_obj_t *l[9]; char c[9][TXT_MAX]; lv_timer_t *timer;
    Keep *keep; const CodecApi *api; u8 *clip; u32 plugin_len; int started, cleaned;
    u32 shown_done;
} Bench;

static int veneer_ok(u32 a, u32 rom) { const volatile u32 *p = (const volatile u32 *)a; return p[0] == 0x4802b401u && p[1] == 0xbc014684u && p[2] == 0xbf004760u && p[3] == rom; }
static u32 rd32(const u8 *p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static void wr32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
static u32 isqrt(u32 v) { u32 r = 0, b = 1u << 30; while (b > v) b >>= 2; while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; } return r; }
static int read_all(i32 fd, void *p, u32 n) { u32 got = 0; while (got < n) { i32 r = f_read(fd, (u8 *)p + got, n - got); if (r <= 0) return 0; got += (u32)r; } return 1; }
static int peek(const char *path, void *buf, u32 n) { i32 fd = f_open(path, "r"); int ok; if (fd < 0) return 0; ok = read_all(fd, buf, n); f_close(fd); return ok; }
/* the whole file in a block of exactly n bytes; the file must be exactly that long */
static u8 *load_n(const char *path, u32 n) {
    i32 fd = f_open(path, "r"); u8 *b; u8 extra;
    if (fd < 0) return 0;
    b = (u8 *)app_malloc(n); if (!b) { f_close(fd); return 0; }
    if (!read_all(fd, b, n) || f_read(fd, &extra, 1) > 0) { f_close(fd); app_free(b); return 0; }
    f_close(fd); return b;
}
/* the plugin: an F3LB file (64-byte header, image, relocation list); relocated in place to its own address. Returns the CodecApi anchor or 0. The whole block stays allocated (the code runs inside it). */
static const CodecApi *plugin_load(Bench *b, const char **why) {
    u8 hdr[LB_HDR], *f; u32 len; LbInfo in; int r; const CodecApi *api; u8 *img;
    if (!peek(PLUGIN_PATH, hdr, LB_HDR)) { *why = "no plugin file"; return 0; }
    len = LB_HDR + lb_rd32(hdr + 24);
    if (len < LB_HDR + 16u || len > PLUGIN_MAX) { *why = "plugin size"; return 0; }
    f = load_n(PLUGIN_PATH, len); if (!f) { *why = "plugin read/mem"; return 0; }
    r = lb_check(f, len, "opuscodec", CB_ABI, PLUGIN_MAX, &in);
    if (r) { static const char *const names[] = { "ok", "plugin short", "plugin magic", "plugin hdr crc", "plugin version", "plugin ABI", "plugin id", "plugin sizes", "plugin crc", "plugin reserved", "plugin reloc" }; app_free(f); *why = names[r]; return 0; }
    img = f + in.image_off;
    if (((u32)img & 3u) || lb_relocate(img, in.image_size, f + in.reloc_off, in.reloc_len, (u32)img - LB_LINK_BASE)) { app_free(f); *why = "relocation failed"; return 0; }
    api = (const CodecApi *)(img + in.app_off);
    if (api->magic != CB_MAGIC || api->abi != CB_ABI) { app_free(f); *why = "plugin ABI"; return 0; }
    b->plugin_len = len; return api;
}
/* the clip: F3OC header says how long the file is; the plugin validates the packets */
static u8 *clip_load(u32 *len) {
    u8 hdr[CLIP_HDR]; u32 n;
    if (!peek(CLIP_PATH, hdr, CLIP_HDR) || hdr[0] != 'F' || hdr[1] != '3' || hdr[2] != 'O' || hdr[3] != 'C') return 0;
    n = CLIP_HDR + rd32(hdr + 20);
    if (n < CLIP_HDR + 4u || n > CLIP_MAX) return 0;
    *len = n; return load_n(CLIP_PATH, n);
}
static void show(Bench *b, int i, const char *t) { set_txt(b->l[i], b->c[i], t); }
static char *dec1(char *q, u32 tenths) { q = putn(q, tenths / 10u, 1); q = put(q, "."); return putn(q, tenths % 10u, 1); }
/* result lines into out[9][TXT_MAX]; returns the number of lines */
static void result_lines(const BenchCtx *c, char out[][TXT_MAX]) {
    char *q; u32 fr = c->frames ? c->frames : 1u;
    q = put(out[0], c->state == CB_DONE ? "DONE " : c->state == CB_ERROR ? "ERROR " : "run "); q = putn(q, c->pass, 1); q = put(q, "/"); q = putn(q, c->passes, 1); q = put(q, " pk "); putn(q, c->packet, 1);
    q = put(out[1], "dec "); q = dec1(q, c->dec_ms * 10u / fr); q = put(q, " ms/20ms "); q = putn(q, c->dec_ms * 5u / fr, 1); put(q, "%");
    q = put(out[2], "max "); q = putn(q, c->max_dec_ms, 1); q = put(q, " ms late "); putn(q, c->late_frames, 1);
    q = put(out[3], "sbc "); q = dec1(q, c->enc_ms * 10u / fr); q = put(q, " ms/20ms "); q = putn(q, c->enc_ms * 5u / fr, 1); put(q, "%");
    q = put(out[4], "tot "); q = putn(q, (c->dec_ms + c->enc_ms) * 5u / fr, 1); q = put(q, "% wall "); putn(q, c->wall_ms, 1);
    q = put(out[5], "stack "); q = putn(q, c->stack_used, 1); q = put(q, " err "); putn(q, c->err, 1);
    q = put(out[6], "rms "); q = putn(q, isqrt(c->rms) * 16u, 1); q = put(q, " pk "); putn(q, c->peak, 1);
    q = put(out[7], "hist "); { int i; for (i = 0; i < CB_HIST; i++) { q = putn(q, c->hist[i] * 100u / fr, 1); if (i < CB_HIST - 1) q = put(q, " "); } }
    q = put(out[8], "loop kit/ms "); putn(q, c->calib_kiter_per_ms, 1);
}
static void write_result(const BenchCtx *c) {
    char lines[9][TXT_MAX], buf[9 * TXT_MAX + 16], *q = buf; int i;
    result_lines(c, lines);
    for (i = 0; i < 9; i++) { q = put(q, lines[i]); q = put(q, "\n"); }
    q = put(q, "hist: ms 0,1,2,3-4,5-8,9-16,17-20,>20 in % of frames\n");
    if ((u32)(q - buf) <= RESULT_MAX) blob_save(RESULT_PATH, buf, (u32)(q - buf));
}
static void release_run_blocks(Bench *b) {                          /* the thread is parked: it only reads dly_per_ms from the context from now on */
    BenchCtx *c = &b->keep->ctx;
    if (b->cleaned) return;
    b->cleaned = 1;
    if (c->decoder) app_free(c->decoder); if (c->sbc) app_free(c->sbc); if (c->pcm) app_free(c->pcm); if (c->fifo) app_free(c->fifo); if (b->clip) app_free(b->clip);
    c->decoder = c->sbc = c->pcm = c->fifo = 0; c->clip = 0; b->clip = 0;
}
static void tick(lv_timer_t *tm) {
    Bench *b = (Bench *)timer_user_data(tm); BenchCtx *c; char lines[9][TXT_MAX]; int i;
    if (!b->started) return;
    c = &b->keep->ctx;
    result_lines(c, lines);
    for (i = 0; i < 9; i++) show(b, i, lines[i]);
    if ((c->state == CB_DONE || c->state == CB_ERROR) && !b->shown_done) { b->shown_done = 1; write_result(c); release_run_blocks(b); }
}
static void start(Bench *b, u32 mode) {
    Keep *k; BenchCtx *c; const char *why = 0; u32 clip_len = 0;
    if (b->started) { show(b, 0, "restart band to rerun"); return; }
    if (!veneer_ok(OS_THREAD_NEW, OS_THREAD_NEW_ROM) || !veneer_ok(OS_DELAY, OS_DELAY_ROM)) { show(b, 0, "RTOS veneers differ"); return; }
    if (!b->api) { b->api = plugin_load(b, &why); if (!b->api) { show(b, 0, why); return; } }       /* kept after a later failure: the next press does not load it twice */
    if (!b->clip) { b->clip = clip_load(&clip_len); if (!b->clip) { show(b, 0, "no clip file"); return; } }
    if (!b->keep) { b->keep = (Keep *)app_malloc(sizeof(Keep)); if (!b->keep) { show(b, 0, "no memory"); return; } fill8(b->keep, 0, sizeof(Keep)); }
    k = b->keep; c = &k->ctx;
    if (!c->clip_len) { c->clip_len = clip_len ? clip_len : CLIP_HDR + rd32(b->clip + 20); }
    c->magic = CB_MAGIC; c->clip = b->clip; c->mode = mode; c->passes = 3; c->stack_bytes = BENCH_STACK;
    if (!c->decoder) c->decoder = app_malloc(b->api->decoder_bytes());
    if (!c->sbc) c->sbc = app_malloc(b->api->sbc_bytes());
    if (!c->pcm) c->pcm = app_malloc(CB_FRAME * 4u);
    if (!c->fifo) c->fifo = app_malloc((CB_FRAME + CB_SBC_SAMPLES) * 4u);
    if (!c->decoder || !c->sbc || !c->pcm || !c->fifo) { show(b, 0, "no memory"); return; }
    fill8(c->sbc, 0, b->api->sbc_bytes());
    { u32 t0 = lv_tick_get(), e; os_delay(20000u); e = lv_tick_get() - t0; c->dly_per_ms = e ? 20000u / e : 1000u; if (!c->dly_per_ms) c->dly_per_ms = 1; }   /* osDelay is not in ms (docs/music-app.md) */
    put(k->tname, "opus_bench"); k->attr.name = k->tname; k->attr.stack_size = BENCH_STACK; k->attr.priority = BENCH_PRIO; k->attr.tz_module = 1;
    b->started = 1;
    if (!((os_thread_new_t)(OS_THREAD_NEW | 1u))((u32)b->api->bench_thread, c, &k->attr)) { b->started = 0; show(b, 0, "thread failed"); }
}
static void on_decode(lv_event_t *e) { if (lv_event_get_code(e) == EV_CLICKED) start((Bench *)lv_event_get_user_data(e), CB_MODE_DECODE); }
static void on_sbc(lv_event_t *e) { if (lv_event_get_code(e) == EV_CLICKED) start((Bench *)lv_event_get_user_data(e), CB_MODE_DECODE_SBC); }
static void on_calib(lv_event_t *e) { if (lv_event_get_code(e) == EV_CLICKED) start((Bench *)lv_event_get_user_data(e), CB_MODE_CALIB); }

static void *ob_create(lv_obj_t *root) {
    Bench *b = (Bench *)app_malloc(sizeof(Bench)); int i;
    if (!b) return 0;
    fill8(b, 0, sizeof *b);
    mk_text(root, 0, 4, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Opus bench");
    for (i = 0; i < 9; i++) b->l[i] = mk_text(root, 6, 30 + i * 26, 244, FT_SMALL, C_MUTED, ALIGN_LEFT, "-");
    mk_pill(root, 6, 268, 244, "Decode only", 0, on_decode, b);
    mk_pill(root, 6, 324, 118, "+ SBC", 0, on_sbc, b);
    mk_pill(root, 132, 324, 118, "Clock", 0, on_calib, b);
    show(b, 0, "ready: press a button");
    b->timer = lv_timer_create(tick, 500, b);
    return b;
}
static int ob_back(void *s) { (void)s; return 0; }
static void ob_destroy(void *st) {
    Bench *b = (Bench *)st; u32 t;
    if (!b) return;
    if (b->timer) lv_timer_del(b->timer);
    t = lv_tick_get(); while (lv_tick_get() - t < 30u) { }
    if (!b->started) { if (b->clip) app_free(b->clip); if (b->keep) { BenchCtx *c = &b->keep->ctx; if (c->decoder) app_free(c->decoder); if (c->sbc) app_free(c->sbc); if (c->pcm) app_free(c->pcm); if (c->fifo) app_free(c->fifo); app_free(b->keep); } }
    else if (b->keep->ctx.state == CB_DONE || b->keep->ctx.state == CB_ERROR) release_run_blocks(b);   /* else: the thread still runs and owns its blocks; they stay */
    app_free(b);                                                  /* the plugin, the keep block and the thread stay (see the file comment) */
}
APP_EXPORT(opus_bench, "Opus bench", 0, ob_create, ob_back, ob_destroy)
