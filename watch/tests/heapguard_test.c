/* Host test of the two-sided heap guard between the Map and the Music engine's Opus memory (watch/heapguard.h; docs/music-opus.md "Memory").
   - the pad bytes it uses are in the MsvShared the firmware hooks never read, and nothing the flashed firmware depends on moved;
   - the Map side: open / budget / close, the size estimate against HG_MAP_BUDGET_OPUS, map sizes that fit and that do not;
   - the protocol: every interleaving of "engine marks, engine looks at the Map" with "Map marks, Map looks at the engine" leaves at least one side restrained;
   - wiring: the source of map_app.c and music_app.c calls the guard (map_app.c and music_app.c only build for the band, so this is a text check, not a run).
   Run from watch/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <assert.h>
#include "../heapguard.h"
#include "../mapfile.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static void test_layout(void) {
    /* the bytes are the old reserved pad: same offset and size, so MSV_ABI 3, the 0x37c size and the hook word of the flashed firmware are untouched */
    CHECK(offsetof(MsvShared, pad) == 10 && sizeof(((MsvShared *)0)->pad) == 2 && offsetof(MsvShared, band_source) == 8 && offsetof(MsvShared, native) == 12);
    CHECK(MSV_ABI == 3 && MSV_SHARED_SIZE == 0x37c && sizeof(MsvShared) == 0x37c && MSV_HOOK_WORD == 0x037c0003u && MSV_SLOT_ADDR == 0x200f6be8u);
    CHECK(HG_MAP_LIVE == 0 && HG_OPUS_LIVE == 1);
}
static void test_budget_numbers(void) {
    CHECK(HG_SAFE_TOTAL == 1024u * 1024u && HG_SAFE_TOTAL + 96u * 1024u == 1120u * 1024u);   /* 96 KiB under the measured block (docs/band-hardware.md#heap-ceiling) */
    CHECK(HG_MAP_BUDGET_OPUS == HG_SAFE_TOTAL - HG_MUSIC_RESIDENT - HG_OPUS_BLOCKS - HG_MAP_RESIDENT - HG_BATTERY_RESIDENT);
    CHECK(HG_MAP_BUDGET_MUSIC == HG_SAFE_TOTAL - HG_MUSIC_RESIDENT - HG_MAP_RESIDENT - HG_BATTERY_RESIDENT);
    CHECK(HG_MAP_RESIDENT >= 4096u + 0x1000u + 1600u + 256u);                                          /* the Map worker: RTOS stack + code slice + its struct (mapresident.h; map_app.c asserts it exactly) */
    CHECK(HG_OPUS_BLOCKS >= 86770u);                                                          /* the current build's two blocks */
    printf("  Map budget with Opus live: %u B (%u KiB)\n", (unsigned)HG_MAP_BUDGET_OPUS, (unsigned)(HG_MAP_BUDGET_OPUS / 1024u));
}
static void test_map_side(void) {
    MsvShared sh; uint32_t fixed = 2608u + 256u * 402u * 2u + 1621u + 1u, b;   /* sizeof(MapApp) 2,608 B (ARM build probe 2026-12-10) + the 402-row picture + MR_MAX_BYTES + 1 */
    memset(&sh, 0, sizeof sh);
    CHECK(hg_map_open(0) == 0 && hg_map_budget(0) == 0);                                      /* no resident player: no limit, nothing to mark */
    hg_map_close(0);
    CHECK(hg_map_open(&sh) == HG_MAP_BUDGET_MUSIC && hg_map_budget(&sh) == HG_MAP_BUDGET_MUSIC && sh.pad[HG_MAP_LIVE] == 1 && sh.pad[HG_OPUS_LIVE] == 0);    /* the mark is set, no Opus memory: the player's budget */
    hg_map_close(&sh); CHECK(sh.pad[HG_MAP_LIVE] == 0);
    sh.pad[HG_OPUS_LIVE] = 1;
    b = hg_map_open(&sh); CHECK(b == HG_MAP_BUDGET_OPUS && sh.pad[HG_MAP_LIVE] == 1 && sh.pad[HG_OPUS_LIVE] == 1);   /* Opus live: the budget, and the Map does not touch Opus's byte */
    hg_map_close(&sh); CHECK(sh.pad[HG_MAP_LIVE] == 0 && sh.pad[HG_OPUS_LIVE] == 1);
    /* the estimate: struct + picture + route buffer (fixed), the file block (+1), road boxes (8 per road + 8), route classes (1 per point + 1) */
    CHECK(hg_map_need(1000, 500, 0, 0) == 1501u && hg_map_need(1000, 500, 10, 0) == 1501u + 88u && hg_map_need(1000, 500, 10, 20) == 1501u + 88u + 21u);
    CHECK(hg_map_fits(0, 0xFFFFFFFFu) && hg_map_fits(100, 100) && !hg_map_fits(100, 101));
    /* with Opus live: a legacy 96 KiB map fits; the worst case (512 KiB file of 2-point roads, about 52,000 roads, boxes about 410 KiB) does not, before and after the file is read */
    CHECK(hg_map_fits(HG_MAP_BUDGET_OPUS, hg_map_need(fixed, 96u * 1024u, 9000u, 100u)));
    CHECK(hg_map_fits(HG_MAP_BUDGET_OPUS, hg_map_need(fixed, MF_MAX_BYTES, 0, 0)));                                   /* stage 1 (before the file is read, boxes unknown): even 512 KiB fits ... */
    CHECK(!hg_map_fits(HG_MAP_BUDGET_OPUS, hg_map_need(fixed, MF_MAX_BYTES, 52000u, 0)));                              /* ... stage 2 (boxes known) refuses the worst case: 512 KiB with 52,000 roads */
    CHECK(hg_map_fits(HG_MAP_BUDGET_OPUS, hg_map_need(fixed, 400u * 1024u, 14000u, 0)) && !hg_map_fits(HG_MAP_BUDGET_OPUS, hg_map_need(fixed, 400u * 1024u, 40000u, 0)));
    printf("  with Opus live a 512 KiB map is accepted up to %u roads, a 400 KiB map up to %u roads\n",
           (unsigned)((HG_MAP_BUDGET_OPUS - fixed - MF_MAX_BYTES - 1u - 8u) / 8u), (unsigned)((HG_MAP_BUDGET_OPUS - fixed - 400u * 1024u - 1u - 8u) / 8u));
    CHECK(hg_map_fits(0, hg_map_need(fixed, MF_MAX_BYTES, 52000u, 0)));                                                                                       /* no player: no limit */
    /* the player alone: the worst case is over with its road boxes, and every map fits without them (load() then drops the index and never has to refuse) */
    CHECK(!hg_map_fits(HG_MAP_BUDGET_MUSIC, hg_map_need(fixed, MF_MAX_BYTES, 52000u, 0)) && hg_map_fits(HG_MAP_BUDGET_MUSIC, hg_map_need(fixed, MF_MAX_BYTES, 0, 0)));
    printf("  with the player alone a 512 KiB map keeps its road index up to %u roads\n", (unsigned)((HG_MAP_BUDGET_MUSIC - fixed - MF_MAX_BYTES - 1u - 8u) / 8u));
    { uint32_t k; for (k = 0; k + 1 < 8; k++) CHECK(hg_map_need(fixed, (k + 1u) * 64u * 1024u, 0, 0) > hg_map_need(fixed, k * 64u * 1024u, 0, 0)); }          /* monotonic in the file size */
    /* the picture fallback: with Opus live the full 402-row framebuffer plus the fixed parts alone is far below the budget, so it is the file that is refused, not the picture */
    CHECK(hg_map_fits(HG_MAP_BUDGET_OPUS, fixed));
}
/* The protocol of the two sides. Engine: E1 set opus_live, E2 read map_live (loads if it is clear, else clears opus_live). Map: M1 set map_live, M2 read opus_live (restrained if set).
   Run every order that keeps E1 before E2 and M1 before M2: the engine never holds Opus blocks while the Map runs unrestrained. */
static void test_protocol(void) {
    static const int order[6][4] = { {0,1,2,3}, {0,2,1,3}, {0,2,3,1}, {2,0,1,3}, {2,0,3,1}, {2,3,0,1} };   /* 0 E1, 1 E2, 2 M1, 3 M2 */
    int o, k;
    for (o = 0; o < 6; o++) {
        uint8_t map = 0, opus = 0; int engine_loads = 0, map_free = 0;
        for (k = 0; k < 4; k++) switch (order[o][k]) {
            case 0: opus = 1; break;
            case 1: if (map) opus = 0; else engine_loads = 1; break;
            case 2: map = 1; break;
            default: map_free = !opus; break;
        }
        CHECK(!(engine_loads && map_free));
    }
    /* Catalog allocation borrows the Opus mark and preserves a pre-existing one. */
    { MsvShared sh; int had; memset(&sh, 0, sizeof sh);
      CHECK(hg_catalog_begin(&sh,&had) && !had && sh.pad[HG_OPUS_LIVE]);
      CHECK(hg_map_open(&sh)==HG_MAP_BUDGET_OPUS); hg_map_close(&sh);
      hg_catalog_end(&sh,had); CHECK(!sh.pad[HG_OPUS_LIVE]);
      CHECK(hg_map_open(&sh)==HG_MAP_BUDGET_MUSIC); CHECK(!hg_catalog_begin(&sh,&had)); hg_map_close(&sh);
      sh.pad[HG_OPUS_LIVE]=1; CHECK(hg_catalog_begin(&sh,&had) && had);
      hg_catalog_end(&sh,had); CHECK(sh.pad[HG_OPUS_LIVE]); }
    /* and with the real functions, one side after the other, both ways round */
    { MsvShared sh; memset(&sh, 0, sizeof sh);
      CHECK(hg_opus_acquire(&sh.pad[HG_MAP_LIVE], &sh.pad[HG_OPUS_LIVE]) && hg_map_open(&sh) == HG_MAP_BUDGET_OPUS);                 /* Opus first: the Map is restrained */
      hg_map_close(&sh); hg_opus_release(&sh.pad[HG_OPUS_LIVE]);
      CHECK(hg_map_open(&sh) == HG_MAP_BUDGET_MUSIC && !hg_opus_acquire(&sh.pad[HG_MAP_LIVE], &sh.pad[HG_OPUS_LIVE]) && sh.pad[HG_OPUS_LIVE] == 0);   /* the Map first: Opus is refused */
      CHECK(hg_opus_acquire(0, 0)); hg_opus_release(0); }                                                                              /* no guard: allowed */
}
static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb"); long n; char *b; CHECK(f);
    fseek(f, 0, SEEK_END); n = ftell(f); rewind(f); b = (char *)malloc((size_t)n + 1u); CHECK(b && fread(b, 1, (size_t)n, f) == (size_t)n); b[n] = 0; fclose(f); return b;
}
static void test_wiring(void) {
    char *map = slurp("map_app.c"), *mus = slurp("music_app.c"), *nat = slurp("music_native.c");
    CHECK(strstr(map, "#include \"heapguard.h\"") && strstr(map, "hg_map_open(msv_player())") && strstr(map, "hg_map_close(msv_player())"));
    CHECK(strstr(map, "hg_map_fits(hg_map_budget(msv_player()), hg_map_need(map_fixed(a), cap, 0, 0))") && strstr(map, "hg_map_need(map_fixed(a), got, m.nroads, m.nroute)") && strstr(map, "budget == HG_MAP_BUDGET_OPUS) { app_free(file); return MF_STOP_OPUS; }"));
    CHECK(strstr(mus, "io->map_live = &s->sh.pad[HG_MAP_LIVE]") && strstr(mus, "io->opus_live = &s->sh.pad[HG_OPUS_LIVE]") && strstr(mus, "OR_MAP_OPEN ? NOTE_MAP"));
    CHECK(strstr(mus, "hg_resident_check") && strstr(mus, "ep_stack_for(plugin_file_present())") && strstr(mus, "ep_may_decode(s->stack_bytes)"));
    CHECK(strstr(mus, "ep_reconn_ready(") && strstr(mus, "ep_session_pending(") && strstr(mus, "ep_track_end(&s->empty_run, s->sent)"));
    CHECK(!strstr(nat, "pad"));                                                                                                       /* the firmware hooks never touch the guard bytes */
    CHECK(!strstr(map, "pad[") && !strstr(mus, "->pad[") );                                                                          /* only through heapguard.h and the OrIo pointers */
    free(map); free(mus); free(nat);
}
int main(void) {
    test_layout(); test_budget_numbers(); test_map_side(); test_protocol(); test_wiring();
    CHECK(strcmp(mf_error_text(MF_STOP_OPUS), "Stop Opus music first, then open the map") == 0);
    puts("heapguard_test ok"); return 0;
}
