/* Music: plays pre-encoded SBC files from the band's own storage to Bluetooth headphones (A2DP source). Docs: docs/music-app.md.
   Files, all in the app data folder /user/appdata/music (watch/musicdir.h MUSIC_DIR; every engine creates it with mkdir_p in eng_init before any write): tNNN.f3sb
   (NNN = 000..254, no fixed song count: watch/musicpage.h; layout watch/sbc_file.h, packed by watch/sbcpack.py) and addr.txt with the headphone address as text ("AA:BB:CC:DD:EE:FF", the companion writes it; there is no scan on the band). Tracks must share the first track's SBC parameters.

   Two parts in one image:
   - the ENGINE (eng_*, bt_*): files, ring, pacing, AVDTP, and AVRCP for the headphone volume (watch/avrcp.h). It never touches LVGL. It reads commands from a queue and publishes its status in
     MsvShared (watch/musicsvc.h). Everything that touches the Bluetooth stack runs in the BT thread through call_func_in_bt_thread, where the
     L2CAP callbacks also run.
   - the UI (ui_*): LVGL widgets that show MsvShared and push taps into the queue. It attaches to and detaches from the engine.
   Background (resident) mode: on the first open the UI loads a second copy of this same .f3x from /user/hub (f3x_same_build proves it is
   the same build), initialises the engine in that copy and starts an RTOS thread running eng_step there. The copy, the engine and the thread
   stay until the band restarts (no thread-exit call of this firmware is verified), so closing the UI or turning the screen off does not stop
   playback. The slot word MSV_SLOT_ADDR lets a later UI find it. If any guard fails (firmware bytes, slot word, self-load, thread creation)
   the UI runs its own engine from its LVGL timer as before: foreground only, freed when the window closes.
   Native Music control (optional firmware package, watch/music_native.c): while the player is active the engine injects PROTO_MUSIC
   frames into the stock Music state and takes the stock controller's key presses from MsvShared.native.
   No libc, no writable globals except one pointer slot inside the image (the stack callbacks carry no user data). Hardware status: docs/status.md. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include <string.h>
#include "ui.h"
static int m_streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static unsigned m_strlen(const char *s) { unsigned n = 0; while (s[n]) n++; return n; }
static char *m_strncpy(char *d, const char *s, unsigned n) { unsigned i = 0; while (i < n && s[i]) { d[i] = s[i]; i++; } while (i < n) d[i++] = 0; return d; }
static int m_memcmp(const void *a, const void *b, unsigned n) { const u8 *x = (const u8 *)a, *y = (const u8 *)b; while (n--) { if (*x != *y) return *x - *y; x++; y++; } return 0; }
#define memcpy(d, s, n) mcopy(d, s, n)
#define memset(d, v, n) fill8(d, (u8)(v), n)
#define strlen(s) m_strlen(s)
#define strncpy(d, s, n) m_strncpy(d, s, n)
#define memcmp(a, b, n) m_memcmp(a, b, n)
static void *m_memmove(void *d, const void *s, unsigned n) { u8 *a = (u8 *)d; const u8 *b = (const u8 *)s; if (a <= b || a >= b + n) { while (n--) *a++ = *b++; } else { a += n; b += n; while (n--) *--a = *--b; } return d; }
#define memmove(d, s, n) m_memmove(d, s, n)
#include "sbc_file.h"
#include "avsrc.h"
#include "avrcp.h"
#include "player.h"
#include "mqueue.h"      /* the stock list page's queue file and its announcement frames */
#include "btfw.h"
#include "musicsvc.h"
#include "music_bt_discovery.h"
#include "music_bt_name.h"
#define MO_BT_DISCOVER 240u
#define MO_BT_SELECT 241u
#define MO_BT_RESCAN 242u
#define MO_BT_CANCEL 243u
#define MO_BT_DISCONNECT 244u
#include "music_icons.h"
#include "opusrt.h"
#include "equalizer.h"
#include "heapguard.h"
#include "enginepolicy.h"
#include "musicsilence.h"
#include "musicpage.h"
#include "musicrefresh.h"
#include "musicdiscovery.h"
#include "musiclog.h"
#include "musiclists.h"
#include "musicindex.h"
#include "musichash.h"      /* the batch hash worker (eng_poll, eng_hash): request MRF2, result MH_RES_PATH */
#ifndef MUSIC_HASH_PROBE
#define MUSIC_HASH_PROBE 0
#endif
#include "spaceprobe.h"
#include "spacefile.h"      /* the background storage refresh (eng_space): guarded measurement + /user/space.txt, shared with the Space probe */

#define RING_FRAMES 512u            /* power of two: 512 x 120 B = 60 KiB, about 1.5 s at bitpool 35 */
#define RING_SLOT 120u              /* one SBC frame (at most 119 bytes at bitpool 53) */
#define ADDR_FILE MUSIC_DIR "/addr.txt"   /* "AA:BB:CC:DD:EE:FF", then optionally a newline and the name: at most ADDR_FILE_MAX bytes, rewritten in place */
#define SAVED_NAME_MAX 40
#define ADDR_FILE_MAX (17 + 1 + SAVED_NAME_MAX - 1)
#define BT_SAVED_ROW 0xffu   /* MO_BT_SELECT argument: the saved headphones, which need no inquiry result */
#define GUARD_MS 800
#define FG_TICK_MS 25               /* foreground engine: the UI timer drives it */
#define UI_TICK_MS 100              /* resident engine: the UI only redraws */
#define MAX_PENDING 4u
#define STALL_MS 5000u              /* a full in-flight window without a single TX_DONE for this long: the link is dead */
#define SELF_MAX_IMAGE 0x20000u
#define SELF_MAX_RELOC 0x2000u
/* why the engine will not or cannot play a track, shown on the Music screen (published in MsvShared.av_error while the stream is idle or failed; AE_* use the values below 32) */
enum { NOTE_NONE = 0, NOTE_NO_PLUGIN = 32, NOTE_BAD_PLUGIN, NOTE_PLUGIN_VER, NOTE_NO_MEM, NOTE_DECODE, NOTE_BAD_FILE, NOTE_NO48, NOTE_FG, NOTE_MAP, NOTE_STACK, NOTE_EMPTY, NOTE_PLAYLIST, NOTE_NO_LINK };

/* ---- RTOS calls: ROM veneers (16 bytes each: push r0; ldr r0,[pc]; mov r12,r0; pop r0; bx r12; nop; ROM target). Static analysis only. ---- */
#include "rtos.h"            /* the binary semaphore veneers the engine and the pacer park on (rt_sem_supported) */
#define OS_THREAD_NEW 0x2c2bde08u   /* osThreadNew(func, arg, attr): stock thread_gui_init 0x2c14b534 calls it with the 9-word attr at 0x2c2ef714 */
#define OS_THREAD_NEW_ROM 0x002d3931u
#define OS_DELAY 0x2c2be068u        /* osDelay: blocks the thread. 102 stock callers; stock threads park with osDelay(0xffffffff) (decomp 2c14c1b0.c). NOT 0x2c2be4f8 (ROM 0x2ccaa9, 142 callers): that is a microsecond BUSY-WAIT (stock callers pass ms * 1000; hal_sys_timer group), which never yields, see docs/music-app.md "Background player" */
#define OS_DELAY_ROM 0x002d3cc1u
#define MUSIC_RX 0x2c115528u        /* stock PROTO_MUSIC handler (sid, data, len): first bytes 2809 d005 2201 2003 */
typedef struct { const char *name; u32 attr_bits; void *cb_mem; u32 cb_size; void *stack_mem; u32 stack_size; i32 priority; u32 tz_module; u32 reserved; } OsThreadAttr;
/* The engine thread's stack is RTOS-allocated (like 7 of the 11 stock threads) and chosen once, at resident start, by ep_stack_for (enginepolicy.h): THREAD_STACK_OPUS (24 KiB: the Opus decode runs in this
   thread, benchmark peak 15.3 KiB, docs/music-opus.md "Where it runs") only if the plugin file /user/appdata/music/opuscodec.f3x opens, else THREAD_STACK_SBC (6 KiB, the SBC pass-through) so SBC-only users do not pay for it. */
#define THREAD_PRIO 42              /* just above the stock GUI thread (41): at 10 a menu redraw starved the decoder and the ring ran dry (band log 2026-12-11, 131 underruns, fill 0). The old freeze at 40 was the busy-wait osDelay (docs/music-app.md); it sleeps for real now, but this is the unproven part: revert to 10 if the phone link or the UI misbehaves */

static int veneer_ok(u32 a, u32 rom) { const volatile u32 *p = (const volatile u32 *)a; return p[0] == 0x4802b401u && p[1] == 0xbc014684u && p[2] == 0xbf004760u && p[3] == rom; }
static int resident_possible(void) {
    return veneer_ok(OS_THREAD_NEW, OS_THREAD_NEW_ROM) && veneer_ok(OS_DELAY, OS_DELAY_ROM) && *(const volatile u32 *)MSV_SLOT_FLASH == 0u;
}
typedef void *(*os_thread_new_t)(u32 func, void *arg, const OsThreadAttr *attr);
static void os_delay(u32 ms) { F(OS_DELAY, u32, (u32))(ms); }
/* the optional firmware package: P1 at proto_api_send is a b.w to a hook preceded by (MSV_HOOK_ID, MSV_HOOK_WORD), the sid-9 rx entry points into the free flash */
static int native_present(void) {
    const volatile u16 *p1 = (const volatile u16 *)0x2c10cbccu; u32 t; const volatile u32 *id;
    if (((const volatile u32 *)MUSIC_RX)[0] != 0xd0052809u || ((const volatile u32 *)MUSIC_RX)[1] != 0x20032201u) return 0;
    t = msv_decode_bw(0x2c10cbccu, p1[0], p1[1]);
    if (t < 0x2c3a0524u + 8u || t >= 0x2c3af920u || (t & 3u)) return 0;
    id = (const volatile u32 *)(t - 8u);
    if (id[0] != MSV_HOOK_ID || id[1] != MSV_HOOK_WORD) return 0;           /* a hook built for another MsvShared layout is not used */
    t = *(const volatile u32 *)0x2c2e0e50u;                     /* 0x0c alias | Thumb bit in stock (0x0c115529) */
    return (t & 1u) && (t & ~1u) + 0x20000000u >= 0x2c3a0524u && (t & ~1u) + 0x20000000u < 0x2c3af920u;
}

typedef struct Engine Engine;
struct Engine {
    MsvShared sh;                   /* first: the versioned part the UI and the firmware hooks read */
    Player pl; unsigned ntracks, fl; i32 fd; int fw_ok, has_addr, seen_err;
    u32 list_hash_a[MP_SLOTS], list_hash_b[MP_SLOTS]; u8 playlist_active;
    /* the track list (watch/musicpage.h): one byte per track (its file slot) and one bit (its stream group); a header is read again when it is needed, `cur` caches the latest one */
    u8 slot_of[MP_SLOTS], grp_of[(MP_SLOTS + 7u) / 8u]; SbfInfo cur; u32 cur_t, title_t, lib_sum;
    u32 q_sum; u8 q_state, q_pub, q_echo, q_force;   /* stock queue file (eng_queue): the lib_sum it holds, 0 none / 1 written / 2 failed, 0x19 sent for it, the {09} our own 0x20 causes, a request to announce */
    u8 gen, wpage, pub_vol;         /* wpage: the page of the list shown in sh.title[1..]; pub_vol: the stock-scale volume last given to the stock window (0xff: none) */
    /* Opus and the 48 kHz stream (engine only; MsvShared and the firmware hooks do not see them): grp_bp = the bitpool of each stream group (0 = 44.1 kHz SBC of a v1 file, 1 = 48 kHz from Opus),
       0 = no track; grp = group of the current track, cur_grp = group the connection was set up for; hold: the ring waits for a reconnect to the other group */
    u8 grp_bp[2], grp, cur_grp, no48, plug_fail, note, hold, reconn, resident, rc_try; u32 rate_hz, rc_t0, note_at;
    OpusRt *op; OfIo oio;
    EqState eq; volatile int8_t eq_gain[EQ_BANDS]; volatile uint8_t eq_on;
    u32 close_pending, last_step, pub_ms, pub_track, pub_st; int pub_force;
    u32 seek_target, seek_base, seek_serial, seek_scanned; uint32_t seek_left; volatile u32 seek_flush; u8 seek_active;
    u32 stack_bytes, await_sess; uint32_t reconn_wait, empty_run;   /* thread stack chosen at resident start (0 = foreground), settle wait before a reconnect, track ends that sent nothing, the BT thread's session count we wait for */
    volatile u32 started;           /* sessions the BT thread has started (bt_connect); writer: BT thread */
    /* shared with the BT thread: each field has one writer */
    volatile uint32_t wr, rd;      /* ring frame counters (monotonic): wr by the engine, rd by the BT thread */
    volatile u32 sent;              /* frames sent since the track started (BT thread; reset through bt_flush) */
    volatile u32 eof;               /* engine: the file is fully in the ring */
    volatile u32 pending, pump_posted, fit, close_issued;
    /* BT thread side */
    AvSrc av; AvsIo io; AvPacer pacer; RtpState rtp; volatile u32 sig_h, media_h; u32 last_tick, owed, silence_left; u8 bd[6];
    /* channels to close later: a close from inside a stack callback (a peer or link loss event) is deferred to the next bt_pump (docs/music-avrcp.md, "Link loss") */
    volatile u32 reap[4], reap_any; u32 in_cb, stall_ms;
    /* AVRCP (BT thread; the engine only reads rc through avr_level_pct / avr_can_step, as it reads av.state): rc_h is the AVCTP channel,
       keys carries the headphone's own button presses to the engine (writer: BT thread, reader: engine) */
    AvRc rc; ArIo rio; volatile u32 rc_h; MsvQueue keys;
    /* resident mode */
    OsThreadAttr attr, pattr; char tname[16], pname[16]; void *thread, *img, *pacer_thread; u32 dly_per_ms;
    MlBtRing lg_bt; MlEnRing lg_en; MlSummary lg_sum; u32 lg_t0, lg_last, lg_seen, lg_st, lg_und_t, lg_step_t; char lg_buf[MLG_FILE_MAX];   /* diagnostic log (musiclog.h): rings, last write tick, events at the last write, last state key */
    volatile u32 pacer_on, pacer_tried;          /* the pacer thread runs: it is the only poster of bt_pump (pump_kick stops) and gap_max_ms is measured in bt_pump (writer: BT thread) */
    /* background storage refresh (eng_space; resident thread only): the figures last written, the tick of the thread start or last measurement, measured once, guard failed (never retry) */
    SpReport sp_last; u32 sp_armed; u8 sp_n, sp_off; char sp_buf[SP_FILE_MAX], sp_tmp[SP_FILE_MAX];
    u8 ring[RING_FRAMES][RING_SLOT]; u8 fr[16 * RING_SLOT]; u8 pkt[RTP_HDR + RTP_SBC_HDR + 16 * RING_SLOT];
    u8 rescan_pending; /* UI requests survive a busy player; private, not part of MsvShared */
    volatile u8 library_updating;
    MusicDiscovery discovery;
    u32 refresh_polled;
    u8 refresh_seen[MRF_BYTES];
    /* batch hash worker (eng_poll, eng_hash; resident thread only): while mh_live the result image lives in lg_buf (eng_log waits), reads go through fr (idle-only, see eng_hash) */
    MusicFileVerify hash_job; i32 hash_fd; u32 mh_t0, mh_fast_t;
    u8 mh_live, mh_fast, mh_idx, mh_dirty, mh_primed, mh_seen[MH_TOKEN_BYTES];
    u8 *index_scan; /* temporary, guarded by the existing unused Opus allocation budget */
    u32 index_crc, index_pending_crc, index_write_at;
    i32 index_write_fd;
    u8 index_published;
#if MUSIC_HASH_PROBE
    /* Diagnostic build only. The GUI sends local commands; the resident worker owns the file and buffer (hash_job and hash_fd are shared with the batch worker, never both at once). */
    u8 *hash_buf;
    u32 hash_started;
    volatile u32 hash_ms, hash_size, hash_bytes;
    volatile u8 hash_slot, hash_seq, hash_status;
#endif
    BpResident *bt_discovery; uint32_t bt_attempted, bt_select_result; u8 bt_selected_addr, bt_scan_requested, bt_switch_pending, bt_cancel_requested, bt_target[6]; uint32_t bt_select_generation, bt_switch_started;
    u8 saved_addr[6], has_saved, save_pending; char saved_name[SAVED_NAME_MAX], target_name[SAVED_NAME_MAX];   /* the last connected headphones (ADDR_FILE), and the name to save once a connection to bt_target is up */
    /* parking (resident only; enginepolicy.h EP_PARK_*, layout marker 0x08 in sh.native_ok): ui_open is written by Music screens (GUI thread: +1 on attach, -1 on close, then a give of wake);
       wake / pwake: the engine's and the pacer's binary semaphores (0: timed sleeps as before); lease_end: awake until this tick; quiet_t: the last tick the engine had something to do */
    volatile u32 ui_open; void *volatile wake, *volatile pwake; volatile u32 pacer_parked;
    u32 ui_seen, lease_end, quiet_t, park_t0, park_beats;
};

/* The resident player's footprint that the Map's budget (heapguard.h HG_MUSIC_RESIDENT) subtracts: the Engine struct, the biggest engine thread stack, and room for the image copy (enforced by watch/build.py). The compile-time assertion includes the bounded playlist identity arrays. */
#define RESIDENT_IMAGE_ALLOW 0xd9b0u
typedef char mh_scratch_fits[MH_RES_BYTES <= 16u * RING_SLOT && MH_RES_BYTES <= MLG_FILE_MAX ? 1 : -1];   /* eng_hash: the result image in lg_buf, a carried copy built in fr */
typedef char hg_resident_check[sizeof(Engine) + sizeof(BpResident) + THREAD_STACK_OPUS + THREAD_STACK_PACER + RESIDENT_IMAGE_ALLOW + ML_MAX_BYTES <= HG_MUSIC_RESIDENT ? 1 : -1];

/* The stack callbacks carry no user pointer, so the engine pointer lives in one word inside the loaded image (an app_malloc block in RAM).
   Each image copy has its own word: the resident copy's points to the resident engine. */
static volatile u32 g_slot __attribute__((section(".text.slot"), used)) = 0;
#define S_ ((Engine *)g_slot)
#ifdef F3X_BUILD
extern const App f3x_app;
#endif

/* ---------- BT thread ---------- */
static void bt_stop_sniff(Engine *s) {
    const u8 *conn = (const u8 *)FW(btm_conn_t, FW_CONN)(s->bd);
    if (conn && conn[BTM_CONN_SNIFF] == 1) FW(me_stop_sniff_t, FW_SNIFF)((u32)(conn[BTM_CONN_HCI_HANDLE] | conn[BTM_CONN_HCI_HANDLE + 1] << 8));
}
static int io_open_sig(void *c);
static int io_open_media(void *c);
static int io_send(void *c, const u8 *p, unsigned n) { Engine *s = (Engine *)c; return s->sig_h ? (int)FW(l2_send_t, FW_SEND)(s->sig_h, p, n, 0) : 1; }
/* AVCTP (AVRCP) channel: opened after the media channel, closed with the stream; its loss never touches the AVDTP state */
/* Close a channel now, or, inside a stack callback, later from bt_pump: l2cap_close from within the event of a closing link re-enters the stack (a close in state <= 4 delivers its event
   synchronously, a close in a later state sends a Disconnection Request into a link that may be gone). The handle is already zeroed by the caller. */
static void close_h(Engine *s, u32 h) {
    unsigned k;
    if (!h) return;
    if (!s->in_cb) { FW(l2_close_t, FW_CLOSE)(h); return; }
    for (k = 0; k < 4; k++) if (!s->reap[k]) { s->reap[k] = h; s->reap_any = 1; return; }
}
static void rc_close(void *c) { Engine *s = (Engine *)c; u32 h = s->rc_h; s->rc_h = 0; close_h(s, h); }   /* zero first, as in io_close */
static int rc_send(void *c, const u8 *p, unsigned n) { Engine *s = (Engine *)c; return s->rc_h ? (int)FW(l2_send_t, FW_SEND)(s->rc_h, p, n, 0) : 1; }
static void rc_key(void *c, unsigned key) { msvq_push(&((Engine *)c)->keys, key, 0); }
static int rc_open(void *c);
/* AvsIo close_channels, and the teardown of everything: AVRCP first (it rides on the same link), then media and signalling */
static void io_close(void *c) {
    Engine *s = (Engine *)c; u32 m = s->media_h, g = s->sig_h;
    avr_close(&s->rc); rc_close(s);                                /* avr_close closes rc_h only when its state is not idle */
    s->media_h = 0; s->sig_h = 0;                                  /* zero first: the closed events must not match a stale handle */
    close_h(s, m); close_h(s, g);
}
static void on_data(u32 dev, u32 handle, bt_pkt_t *p) {
    Engine *s = S_; u8 b[64]; unsigned n;
    (void)dev; if (!s || !handle) return;
    n = p->len; if (n == 0 || n > sizeof b) return;               /* fragmented or oversized PDUs are ignored (b holds AVR_MAX_PDU) */
    s->in_cb++;
    if (handle == s->sig_h) { mcopy(b, BT_PKT_DATA(p), n); avs_sig_rx(&s->av, b, n); }
    else if (handle == s->rc_h) { mcopy(b, BT_PKT_DATA(p), n); avr_rx(&s->rc, b, n); }
    s->in_cb--;
}
static int on_event_body(Engine *s, u32 ev, u32 handle);
static int on_event(u32 dev, u32 ev, u32 handle, void *arg, u32 reason) {
    Engine *s = S_; int r; (void)dev; (void)arg;
    if (!s) return 0;
    if (ev == L2EV_CLOSED) MLG_ADD(&s->lg_bt, MLG_BT_N, lv_tick_get(), LK_CLOSE, handle && handle == s->sig_h ? 1u : handle && handle == s->media_h ? 2u : handle && handle == s->rc_h ? 3u : 0u, s->pl.pos_ms / 1000u, reason, s->pending, s->av.state);
    s->in_cb++; r = on_event_body(s, ev, handle); s->in_cb--;
    return r;
}
static int on_event_body(Engine *s, u32 ev, u32 handle) {
    if (ev == L2EV_OPEN_INIT) {
        if (handle && handle == s->sig_h) { bt_stop_sniff(s); avs_sig_up(&s->av); }
        else if (handle && handle == s->media_h) {
            u32 mtu = FW(l2_mtu_t, FW_MTU)(handle), cap = (mtu > 672u ? 672u : mtu) - 4u;
            s->fit = rtp_frames_fit(cap, s->fl);
            if (s->fit == 0) avs_fail(&s->av, AE_MEDIA_FAILED);
            else {
                s->silence_left = ~0u;  /* initialise for this session, not an old stream group */
                rtp_init(&s->rtp, 0xF3F3F3F3u, 128); pacer_init(&s->pacer, s->rate_hz, 128); s->owed = 0; s->pending = 0; s->last_tick = lv_tick_get(); bt_stop_sniff(s); avs_media_up(&s->av);
                if (s->media_h && s->av.state != AS_FAILED && s->av.state != AS_IDLE) avr_connect(&s->rc);   /* the ACL and its authentication are up now */
            }
        }
        else if (handle && handle == s->rc_h) avr_chan_up(&s->rc);
    } else if (ev == L2EV_TX_DONE) { if (handle == s->media_h && s->pending) s->pending--; if (handle == s->media_h) s->stall_ms = 0; }
    else if (ev == L2EV_CLOSED) {
        { unsigned k; for (k = 0; k < 4; k++) if (handle && s->reap[k] == handle) s->reap[k] = 0; }   /* the stack reports it dead: never close it again */
        if (handle && handle == s->rc_h) { s->rc_h = 0; avr_link_down(&s->rc); }   /* volume only: the stream is not told */
        else if (handle && (handle == s->sig_h || handle == s->media_h)) {
            if (handle == s->sig_h) s->sig_h = 0; else s->media_h = 0;
            avs_link_down(&s->av);
            if (s->av.state == AS_FAILED || s->av.state == AS_IDLE) io_close(s);   /* drop the other channel too */
        }
    }
    return 0;
}
static int io_open_sig(void *c) { Engine *s = (Engine *)c; s->sig_h = FW(l2_open_t, FW_OPEN)(s->bd, PSM_AVDTP, L2TYPE_SIG, on_event, on_data); return s->sig_h == 0; }
static int io_open_media(void *c) { Engine *s = (Engine *)c; s->media_h = FW(l2_open_t, FW_OPEN)(s->bd, PSM_AVDTP, L2TYPE_MEDIA, on_event, on_data); return s->media_h == 0; }
/* PSM 0x17 gets the fixed local CID 0x7040 whatever the type (docs/music-avrcp.md, "AVCTP channel in the stock stack"); type 1 avoids the type-10 case */
static int rc_open(void *c) { Engine *s = (Engine *)c; s->rc_h = FW(l2_open_t, FW_OPEN)(s->bd, AVCTP_PSM, L2TYPE_SIG, on_event, on_data); return s->rc_h == 0; }

/* run the deferred closes now (BT thread, outside any callback): a new connection reuses the fixed local CIDs, so the old channels must be gone first */
static void reap_now(Engine *m) {
    if (m->reap_any) {
        unsigned k; m->reap_any = 0;
        for (k = 0; k < 4; k++) { u32 h = m->reap[k]; m->reap[k] = 0; if (h) FW(l2_close_t, FW_CLOSE)(h); }
    }
}
/* Send-ahead: the sink holds LEAD_MS of audio more than real time, so a delay of the pump (the stock threads on a screen on or off, measured 140-190 ms, band log 2026-12-11) drains that buffer instead of the headphones' own */
#define LEAD_MS 400u
static u32 lead_frames(const Engine *m) { return m->rate_hz * LEAD_MS / 128000u; }
static void bt_connect(u32 s, u32 a1, u32 a2, u32 a3) { Engine *m = (Engine *)s; (void)a1; (void)a2; (void)a3; reap_now(m); avs_connect(&m->av); m->started++; }   /* started last: the AVDTP state now belongs to the new session */
static void bt_start(u32 s, u32 a1, u32 a2, u32 a3) { Engine *m = (Engine *)s; (void)a1; (void)a2; (void)a3; reap_now(m); m->owed = 0; m->last_tick = lv_tick_get(); avs_start(&m->av); }
static void bt_suspend(u32 s, u32 a1, u32 a2, u32 a3) { (void)a1; (void)a2; (void)a3; avs_suspend(&((Engine *)s)->av); }
static void bt_close(u32 s, u32 a1, u32 a2, u32 a3) { Engine *m = (Engine *)s; (void)a1; (void)a2; (void)a3; reap_now(m); avs_close(&m->av); m->close_issued = 1; }
static void bt_kill(u32 s, u32 a1, u32 a2, u32 a3) { Engine *m = (Engine *)s; (void)a1; (void)a2; (void)a3; m->av.state = AS_IDLE; io_close(m); reap_now(m); }   /* the foreground UI is closing: drop all three channels now */
static void bt_vol(u32 s, u32 dir, u32 a2, u32 a3) { (void)a2; (void)a3; avr_step(&((Engine *)s)->rc, dir == 1u ? 1 : -1); }   /* dir 1 up, 2 down */
static void bt_vol_set(u32 s, u32 pct, u32 a2, u32 a3) { (void)a2; (void)a3; avr_set_volume(&((Engine *)s)->rc, (pct > 100u ? 100u : pct) * AVR_VOL_MAX / 100u); }
static void bt_flush(u32 s, u32 target, u32 a2, u32 a3) {
    Engine *m = (Engine *)s; (void)a2; (void)a3;
    if ((i32)(target - m->rd) > 0) m->rd = target;
    m->sent = 0; m->owed = lead_frames(m); m->silence_left = ~0u;
}
static void bt_seek_flush(u32 s, u32 serial, u32 a2, u32 a3) { Engine *m = (Engine *)s; (void)a2; (void)a3; m->sent = 0; m->seek_flush = serial; }
static void bt_pump(u32 s, u32 a1, u32 a2, u32 a3) {
    Engine *m = (Engine *)s; u32 now = lv_tick_get(), el = now - m->last_tick, n, avail, i;
    (void)a1; (void)a2; (void)a3;
    if (m->pacer_on && m->av.state == AS_STREAMING && el > m->sh.gap_max_ms) m->sh.gap_max_ms = el;   /* longest gap between pumps while streaming (before the clamp); single writer */
    if (m->av.state == AS_STREAMING && m->pl.state == PL_STREAMING && m->media_h) {
        if (el > 100u) { m->lg_sum.h100++; if (el > 250u) m->lg_sum.h250++; if (el > 1000u) m->lg_sum.h1000++;
            MLG_ADD(&m->lg_bt, MLG_BT_N, now, LK_GAP, m->lg_sum.over_last > 255u ? 255u : m->lg_sum.over_last, m->pl.pos_ms / 1000u, el, m->pending, m->wr - m->rd); }
    }
    m->pump_posted = 0; m->last_tick = now; if (el > 200u) el = 200u;
    reap_now(m);                                                    /* channels whose close was deferred out of a stack callback */
    avs_tick(&m->av, el); avr_tick(&m->rc, el);
    if (m->av.state != AS_STREAMING || !m->media_h || !m->fit) { m->owed = lead_frames(m); m->stall_ms = 0; return; }   /* the lead is owed from the first streaming pump */
    /* watchdog: the headphone vanished (switched off, out of range) and the stack has not reported it, so no TX_DONE arrives and the window of in-flight packets stays full:
       after STALL_MS treat the link as lost and drop all channels (the stack's own timeout can take much longer) */
    if (m->pending >= MAX_PENDING) { u32 was = m->stall_ms; m->stall_ms += el;
        if (was < 1000u && m->stall_ms >= 1000u) MLG_ADD(&m->lg_bt, MLG_BT_N, now, LK_STALL, 0, m->pl.pos_ms / 1000u, 0, m->pending, m->wr - m->rd);
        if (m->stall_ms >= STALL_MS) {
            MLG_ADD(&m->lg_bt, MLG_BT_N, now, LK_LOST, 0, m->pl.pos_ms / 1000u, m->stall_ms, m->pending, 0);
            m->stall_ms = 0;
            FW(btif_disc_t, FW_DISC)(m->bd);   /* drop the headphone's ACL link: closing the L2CAP channels leaves it up and its TX buffers held (docs/music-avrcp.md, "Link loss") */
            avs_fail(&m->av, AE_LINK_LOST); return;
        } } else m->stall_ms = 0;
    m->owed += pacer_due(&m->pacer, el * 1000u);
    { u32 cap = 2u * m->fit + lead_frames(m); if (m->owed > cap) m->owed = cap; }
    if (m->owed >= m->fit && m->wr == m->rd && !m->eof) { m->sh.underruns++; if (now - m->lg_und_t > 1000u) { m->lg_und_t = now; MLG_ADD(&m->lg_bt, MLG_BT_N, now, LK_UND, 0, m->pl.pos_ms / 1000u, m->sh.underruns, 0, m->wr - m->rd); } }   /* due frames, empty ring: the reader fell behind */
    while (m->pending < MAX_PENDING) {
        int silent;
        if (m->silence_left == ~0u) m->silence_left = m->fl == MUSIC_SILENCE_BYTES && m->grp_bp[m->cur_grp] == 35u ? lead_frames(m) : 0;
        silent = m->silence_left != 0;
        if (silent && (m->fl != MUSIC_SILENCE_BYTES || !music_silence_frame(m->fr, m->rate_hz, m->grp_bp[m->cur_grp]))) {
            m->silence_left = 0; silent = 0;  /* never transmit stale bytes after a format change */
        }
        avail = silent ? m->silence_left : m->wr - m->rd; n = m->owed < m->fit ? m->owed : m->fit; if (n > avail) n = avail;
        if (n == 0 || (n < 3u && !m->eof && !silent)) break;
        for (i = 0; i < n; i++) {
            if (silent) mcopy(m->fr + i * m->fl, m->fr, MUSIC_SILENCE_BYTES);
            else mcopy(m->fr + i * m->fl, m->ring[(m->rd + i) & (RING_FRAMES - 1u)], m->fl);
        }
        { size_t len = rtp_packet(&m->rtp, m->pkt, m->fr, n, m->fl);
          if (FW(l2_send_t, FW_SEND)(m->media_h, m->pkt, (u32)len, 1)) break; }     /* a refused packet is retried with the same frames */
        m->pending++; if (silent) m->silence_left -= n; else { m->rd += n; m->sent += n; } m->owed -= n;
    }
}
static void post(Engine *s, bt_fn_t fn, u32 a1) { FW(bt_call_t, FW_CALL)((u32)s, a1, 0, 0, fn); }
/* start a session: until the BT thread has run bt_connect the AVDTP state still shows the previous session (a stale AS_FAILED), which eng_step must not read as a failure of this one */
static void post_connect(Engine *s) { s->await_sess = s->started + 1u; post(s, bt_connect, 0); }

/* ---------- engine (no LVGL) ---------- */
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
/* "AA:BB:CC:DD:EE:FF" -> the stack's byte order (least significant byte first, as on the wire); a leading "r:" keeps the text order instead (in case the guess is wrong) */
static int read_addr_name(u8 *bd, char *name) {
    char t[ADDR_FILE_MAX + 1]; u8 a[6]; i32 fd = f_open(ADDR_FILE, "r"), r; int i = 0, n = 0, rev = 1; unsigned k = 0;
    if (name) for (; k < SAVED_NAME_MAX; k++) name[k] = 0;
    k = 0;
    if (fd < 0) return 0;
    r = f_read(fd, t, ADDR_FILE_MAX); f_close(fd); if (r < 17) return 0; t[r] = 0;
    if (t[0] == 'r' && t[1] == ':') { rev = 0; i = 2; }
    for (; n < 6; n++, i += 3) { int h = hexv(t[i]), l = hexv(t[i + 1]); if (h < 0 || l < 0) return 0; a[n] = (u8)(h << 4 | l); }
    for (n = 0; n < 6; n++) bd[n] = rev ? a[5 - n] : a[n];
    if (name && rev && t[17] == '\n') { for (i = 18; t[i] && k + 1 < SAVED_NAME_MAX; i++) name[k++] = t[i]; name[k] = 0; }
    return 1;
}
static int read_addr(u8 *bd) { return read_addr_name(bd, 0); }
/* rewrite ADDR_FILE with the connected headphones (one fixed path, one write per new connection) */
static void write_saved(Engine *s) {
    static const char hex[] = "0123456789ABCDEF"; char t[ADDR_FILE_MAX]; unsigned n = 0, i; i32 fd;
    for (i = 0; i < 6; i++) { u8 b = s->saved_addr[5 - i]; if (i) t[n++] = ':'; t[n++] = hex[b >> 4]; t[n++] = hex[b & 15]; }
    if (s->saved_name[0]) { t[n++] = '\n'; for (i = 0; s->saved_name[i] && n < sizeof t; i++) t[n++] = s->saved_name[i]; }
    fd = f_open(ADDR_FILE, "w"); if (fd < 0) return;
    f_write(fd, t, n); f_close(fd);
}
/* stream group of track t (bit set at scan): 0 = 44.1 kHz SBC of a v1 file, 1 = 48 kHz from Opus */
static unsigned track_group(const Engine *s, unsigned t) { return (s->grp_of[t >> 3] >> (t & 7u)) & 1u; }
/* the SBC frame length of a group: all its tracks share the header byte and the bitpool (scan), and a header's frame_len is derived from them */
static unsigned group_fl(const Engine *s, unsigned g) { return sbc_frame_len(g ? SBF_OPUS_B1 : 0xBD, s->grp_bp[g]); }
/* the header of track t; 0 if its file cannot be read now */
static int read_header(const Engine *s, unsigned t, SbfInfo *out) {
    char path[MP_PATH_BYTES]; u8 hdr[SBF_HEADER_SIZE]; i32 fd, r;
    fd = f_open(mp_slot_path(path, s->slot_of[t]), "r");
    if (fd < 0) return 0;
    r = f_read(fd, hdr, SBF_HEADER_SIZE); f_close(fd);
    return r == SBF_HEADER_SIZE && !sbf_parse_header(hdr, 1u << 30, out);
}
/* The catalog is read into a bounded temporary block and validated before any entry is used. */
static u8 *read_catalog(MlList *lists, unsigned *count) {
    i32 fd, r; unsigned n=0; u8 *p=(u8 *)app_malloc(ML_MAX_BYTES);
    if (!p) return 0;
    fd=f_open(ML_PATH,"r"); if (fd<0) { app_free(p); return 0; }
    while (n<ML_MAX_BYTES) { r=f_read(fd,p+n,ML_MAX_BYTES-n); if (r<=0) break; n+=(unsigned)r; }
    if (n==ML_MAX_BYTES) { u8 extra; r=f_read(fd,&extra,1); if (r>0) { f_close(fd); app_free(p); return 0; } }
    f_close(fd);
    if (!ml_parse(p,n,lists,count)) { app_free(p); return 0; }
    return p;
}
static int slot_hash(unsigned slot, u32 *a, u32 *b) {
    char path[MP_PATH_BYTES]; u8 buf[256]; unsigned left=ML_PREFIX; i32 fd=f_open(mp_slot_path(path,slot),"r"), r;
    u32 x=2166136261u, y=0x9e3779b9u; unsigned n=0, i;
    if (fd<0) return 0;
    while (left) { unsigned want=left<sizeof buf ? left : sizeof buf; r=f_read(fd,buf,want); if (r<=0) break;
        for(i=0;i<(unsigned)r;i++) { x=(x^buf[i])*16777619u; y=(y^buf[i])*16777619u; } left-=(unsigned)r; n+=(unsigned)r; }
    f_close(fd); *a=x; *b=y; return n>=SBF_HEADER_SIZE;
}
/* the header of track t through the one-entry cache; 0 if unreadable */
static const SbfInfo *track_info(Engine *s, unsigned t) {
    if (t >= s->ntracks) return 0;
    if (s->cur_t == t) return &s->cur;
    s->cur_t = ~0u;
    if (!read_header(s, t, &s->cur)) return 0;
    s->cur_t = t; return &s->cur;
}
/* One fixed slot, one open/read/close. No file handle survives a step. Returns whether it opened. */
static int scan_slot(MusicDiscovery *out) {
    char path[MP_PATH_BYTES]; u8 hdr[SBF_HEADER_SIZE]; i32 fd, r;
    fd = f_open(mp_slot_path(path, out->next), "r");
    if (fd < 0) { md_step(out, 0, RING_SLOT); return 0; }
    r = f_read(fd, hdr, SBF_HEADER_SIZE); f_close(fd);
    md_step(out, r == SBF_HEADER_SIZE ? hdr : 0, RING_SLOT);
    return 1;
}
/* The index uses only the existing local read API. A failed open is unknown, not absent.
   A read error or close failure cannot produce a valid header/fingerprint record. */
static int index_read(void *ctx, u8 *buf, unsigned n) { return f_read(*(i32 *)ctx, buf, n); }
/* Experimental AZA3 file-size candidate. Guard checked against the supplied stock image;
   matching bytes do not establish runtime semantics (one band run matched, docs/band-data-paths.md). Only call on a successful local open. */
static int local_size_ok(void) {
    const volatile u32 *code = (const volatile u32 *)0x2c143144u;
    return code[0] == 0xb53723b4u && code[1] == 0xf4f3fb90u && code[2] == 0x0414fb03u && code[3] == 0x46052c0eu;
}
static u32 local_size_candidate(i32 fd) {
    uint64_t n;
    if (fd < 0 || !local_size_ok()) return MI_UNKNOWN_SIZE;
    n = F(0x2c143144u, uint64_t, (i32))(fd);
    return n <= SBF_SLOT_BYTES ? (u32)n : MI_UNKNOWN_SIZE;
}
static u32 index_size(i32 fd) {
#if MI_EXPERIMENTAL_LOCAL_SIZE
    return local_size_candidate(fd);
#else
    (void)fd; return MI_UNKNOWN_SIZE;
#endif
}
static void index_slot(Engine *s) {
    unsigned slot = s->discovery.next; char path[MP_PATH_BYTES]; u8 hdr[SBF_HEADER_SIZE];
    u8 *r = mi_record(s->index_scan, slot); i32 fd = f_open(mp_slot_path(path, slot), "r");
    int ok = 0, bad = fd < 0;
    if (!bad) {
        u32 size = index_size(fd);
        ok = mi_inspect(r, index_read, &fd, hdr, size);
        bad = size != MI_UNKNOWN_SIZE && index_size(fd) != size;   /* the size moved during the read */
        bad |= f_close(fd) != 0;
    }
    if (bad) { mi_set(r, MI_UNKNOWN, MI_UNKNOWN_SIZE, 0, 0, 0, 0); ok = 0; }
    md_step(&s->discovery, ok ? hdr : 0, RING_SLOT);
}
static void index_discard(Engine *s) {
    if (!s->index_scan) return;
    if (s->index_write_fd >= 0) { f_close(s->index_write_fd); s->index_write_fd = -1; s->index_published = 0; }
    app_free(s->index_scan); s->index_scan = 0; hg_opus_release(&s->sh.pad[HG_OPUS_LIVE]);
}
/* library work (rescan, index, hashing) only while the player and the audio link are idle */
static int lib_idle(const Engine *s) {
    return ep_library_idle(s->pl.state == PL_IDLE || s->pl.state == PL_ERROR,
        s->av.state == AS_IDLE || s->av.state == AS_FAILED, s->close_pending || s->reconn || s->reap_any || s->seek_active);
}
static int discovery_idle(const Engine *s) {
    return ep_discovery_idle(s->pl.state==PL_IDLE || s->pl.state==PL_ERROR,
        s->av.state==AS_IDLE || s->av.state==AS_FAILED,s->close_pending,s->reconn,s->reap_any,s->seek_active,s->started,s->await_sess);
}
/* the stored-file adapter of musicfileverify.h for hash_fd (batch worker and probe) */
static int hash_size_cb(void *ctx, uint32_t *size) {
    Engine *s = (Engine *)ctx; *size = local_size_candidate(s->hash_fd); return *size != MI_UNKNOWN_SIZE;
}
static int hash_read_cb(void *ctx, uint8_t *buf, unsigned n) { return f_read(((Engine *)ctx)->hash_fd, buf, n); }
static int hash_close_cb(void *ctx) {
    Engine *s = (Engine *)ctx; i32 fd = s->hash_fd; s->hash_fd = -1; return (int)f_close(fd);
}
#if MUSIC_HASH_PROBE
/* The probe never consumes an RFCOMM request or publishes a remote checksum. It is started
   by a physical tap in a special build, on the current Music slot only. A successful result
   is diagnostic: compare all bytes/size against an independently known local source. */
#define HASH_PROBE_LAYOUT 0x04u
#define HASH_PROBE_MS 12u
#define HASH_PROBE_STEPS 8u
#define HASH_PROBE_TIMEOUT_MS 120000u
static int hash_idle(Engine *s) { return s->resident && !s->mh_live && lib_idle(s); }   /* never alongside the batch worker */
static void hash_release(Engine *s) {
    if (!s->hash_buf) return;
    app_free(s->hash_buf); s->hash_buf = 0; hg_opus_release(&s->sh.pad[HG_OPUS_LIVE]);
}
static void hash_finish(Engine *s) {
    s->hash_ms = lv_tick_get() - s->hash_started;
    s->hash_bytes = s->hash_job.sha.bytes;
    hash_release(s);
    s->hash_status = (u8)s->hash_job.state; /* publish terminal state after the digest and counters */
}
static void hash_cancel(Engine *s) {
    if (!s->hash_buf) return;
    mv_cancel(&s->hash_job); hash_finish(s);
}
static void hash_begin(Engine *s, unsigned seq) {
    MusicVerifyIo io = {s, hash_size_cb, hash_read_cb, hash_close_cb}; char path[MP_PATH_BYTES]; u32 size;
    hash_cancel(s);
    s->hash_status = MV_IDLE; s->hash_seq = (u8)seq; s->hash_size = s->hash_bytes = s->hash_ms = 0;
    s->hash_slot = 255u;
    if (!hash_idle(s) || s->pl.track >= s->ntracks) { s->hash_status = MV_FAILED; return; }
    s->hash_slot = s->slot_of[s->pl.track];
    /* Release index storage before reserving scratch. Do not disturb an Opus decoder's reservation. */
    index_discard(s); md_begin(&s->discovery);
    if (s->op || s->sh.pad[HG_OPUS_LIVE] || !hg_opus_acquire(&s->sh.pad[HG_MAP_LIVE], &s->sh.pad[HG_OPUS_LIVE])) { s->hash_status = MV_FAILED; return; }
    s->hash_buf = app_malloc(MV_CHUNK);
    if (!s->hash_buf) { hg_opus_release(&s->sh.pad[HG_OPUS_LIVE]); s->hash_status = MV_FAILED; return; }
    s->hash_fd = f_open(mp_slot_path(path, s->hash_slot), "r"); s->hash_started = lv_tick_get();
    if (s->hash_fd < 0) { hash_release(s); s->hash_status = MV_FAILED; return; }
    size = local_size_candidate(s->hash_fd);
    if (size == MI_UNKNOWN_SIZE || size < SBF_HEADER_SIZE) { hash_close_cb(s); hash_release(s); s->hash_status = MV_FAILED; return; }
    s->hash_size = size;
    if (!mv_begin(&s->hash_job, &io, size)) { hash_finish(s); return; }
    s->hash_status = MV_READING;
}
static void hash_step(Engine *s) {
    unsigned i; u32 now = lv_tick_get();
    if (!s->hash_buf) return;
    if (!hash_idle(s) || now - s->hash_started >= HASH_PROBE_TIMEOUT_MS) { hash_cancel(s); return; }
    for (i = 0; i < HASH_PROBE_STEPS && s->hash_job.state == MV_READING; i++) {
        mv_step(&s->hash_job, s->hash_buf, MV_CHUNK);
        if (lv_tick_get() - now >= HASH_PROBE_MS) break;
    }
    s->hash_bytes = s->hash_job.sha.bytes;
    if (s->hash_job.state != MV_READING) hash_finish(s);
}
#endif
static void index_begin(Engine *s) {
    /* Never compete with a live decoder or a Map that already took its unrestricted budget.
       Holding HG_OPUS_LIVE reserves the existing 88 KiB allowance, of which we use <24 KiB.
       A command discards this temporary allocation before it can start the decoder. */
    if (s->op || s->sh.pad[HG_OPUS_LIVE] || !hg_opus_acquire(&s->sh.pad[HG_MAP_LIVE], &s->sh.pad[HG_OPUS_LIVE])) return;
    s->index_scan = app_malloc(MI_BYTES);
    if (!s->index_scan) { hg_opus_release(&s->sh.pad[HG_OPUS_LIVE]); return; }
    s->index_write_fd = -1; s->index_write_at = 0; mi_begin(s->index_scan);
    if (mrf_valid(s->refresh_seen, MRF_BYTES)) mi_token(s->index_scan, s->refresh_seen + 4);
}
/* Only complete scans publish. An interrupted write has no valid trailing CRC. No per-slot
   publication; unchanged snapshots do not rewrite NAND during this resident lifetime. */
static int index_publish_step(Engine *s) {
    u32 now = lv_tick_get(); unsigned i;
    if (s->index_write_fd < 0) {
        s->index_pending_crc = mi_finish(s->index_scan);
        if (s->index_published && s->index_crc == s->index_pending_crc) return 1;
        s->index_write_fd = f_open(MI_PATH, "w"); if (s->index_write_fd < 0) return 1;
        s->index_published = 0;
    }
    for (i = 0; i < 4u && s->index_write_at < MI_BYTES; ++i) {
        unsigned n = MI_BYTES - s->index_write_at; if (n > 1024u) n = 1024u;
        if (f_write(s->index_write_fd, s->index_scan + s->index_write_at, n) != (i32)n) return 1;
        s->index_write_at += n;
        if (lv_tick_get() - now >= MRF_SCAN_MS) break;
    }
    if (s->index_write_at < MI_BYTES) return 0;
    s->index_published = (u8)(f_close(s->index_write_fd) == 0); s->index_write_fd = -1;
    if (s->index_published) s->index_crc = s->index_pending_crc;
    return 1;
}
/* Initial fast scan (also the foreground fallback). The resident worker follows with a complete bounded scan. */
static void scan_initial(MusicDiscovery *out) {
    md_begin(out);
    while (out->next < MP_SLOTS) if (!mp_scan_step(&out->miss, scan_slot(out))) break;
}
/* ---------- Opus (v2 files): plugin, feed and per-track stream group (docs/music-opus.md "Opus playback") ---------- */
static int32_t or_f_open(const char *path) { return f_open(path, "r"); }
static int32_t or_f_read(int32_t fd, void *p, uint32_t n) { return f_read(fd, p, n); }
static void or_f_close(int32_t fd) { f_close(fd); }
static void *or_f_alloc(uint32_t n) { void *p = app_malloc(n); if (p && !msv_ptr_ok((u32)p)) { app_free(p); return 0; } return p; }   /* the same pointer test as the player block */
static void or_f_release(void *p) { app_free(p); }
static void or_io_set(OrIo *io, Engine *s) {
    io->open = or_f_open; io->read = or_f_read; io->close = or_f_close; io->alloc = or_f_alloc; io->release = or_f_release;
    io->map_live = &s->sh.pad[HG_MAP_LIVE]; io->opus_live = &s->sh.pad[HG_OPUS_LIVE];      /* the two-sided heap guard (heapguard.h) */
}
static int plugin_file_present(void) { i32 fd = f_open(OR_PLUGIN_PATH, "r"); if (fd < 0) return 0; f_close(fd); return 1; }
/* callbacks of the feed (opusfeed.h): the engine's open file and the loaded plugin */
static int of_read(void *c, uint8_t *d, uint32_t n) { Engine *s = (Engine *)c; return s->fd < 0 ? -1 : (int)f_read(s->fd, d, n); }
static int of_init(void *c) { Engine *s = (Engine *)c; return s->op ? s->op->api->init(s->op->dec, s->op->sbc) : -1; }
static int of_dec(void *c, const uint8_t *p, uint32_t n, int16_t *pcm) { Engine *s = (Engine *)c; return s->op ? s->op->api->decode(s->op->dec, p, n, pcm) : -1; }
static int of_enc(void *c, const int16_t *pcm, uint8_t *out) {
    Engine *s = (Engine *)c; int16_t filtered[OF_BLOCK * 2u];
    if (!s->op) return -1;
    memcpy(filtered, pcm, sizeof filtered); eq_process(&s->eq, filtered, OF_BLOCK);
    return s->op->api->encode(s->op->sbc, filtered, s->grp_bp[1], out, RING_SLOT);
}
static void opus_unload(Engine *s) {
    OrIo io; OpusRt *rt = s->op;
    if (!rt) return;
    s->op = 0; or_io_set(&io, s); opusrt_free(&io, rt);
}
/* 0 = the plugin is loaded, else the NOTE_ to show. A failure other than memory is remembered until the next rescan (no retry loop on every Play). */
static unsigned opus_ready(Engine *s) {
    OrIo io; int r; unsigned n;
    if (s->op) return 0;
    if (!ep_may_decode(s->stack_bytes)) return NOTE_STACK;        /* never decode on the small stack */
    or_io_set(&io, s); r = opusrt_load(&io, &s->op);
    if (r == OR_OK) return 0;
    s->op = 0;
    n = r == OR_NO_FILE ? NOTE_NO_PLUGIN : r == OR_NO_MEM ? NOTE_NO_MEM : r == OR_MAP_OPEN ? NOTE_MAP : r == OR_VERSION ? NOTE_PLUGIN_VER : NOTE_BAD_PLUGIN;
    if (n != NOTE_NO_MEM && n != NOTE_MAP) s->plug_fail = (u8)n;   /* memory and the Map are retried at the next Play; the rest is remembered until a rescan */
    return n;
}
/* why track t cannot be played now (a NOTE_), or 0 */
static unsigned track_note(const Engine *s, unsigned t) {
    if (s->playlist_active) { u32 a,b; if (!slot_hash(s->slot_of[t],&a,&b) || a!=s->list_hash_a[t] || b!=s->list_hash_b[t]) return NOTE_PLAYLIST; }
    if (track_group(s, t) == 0) return 0;
    if (!s->resident) return NOTE_FG;                            /* the decode needs the resident thread's stack, not the GUI thread's */
    if (!ep_may_decode(s->stack_bytes)) return plugin_file_present() ? NOTE_STACK : NOTE_NO_PLUGIN;   /* this thread was created without the big stack: a plugin pushed since needs a band restart */
    if (s->no48) return NOTE_NO48;
    return s->plug_fail;
}
/* the stream the next connection is set up for: that of the current track (only while the AVDTP state is idle or failed: the BT thread reads these during a session) */
static void session_setup(Engine *s) {
    s->cur_grp = s->grp; s->rate_hz = s->grp ? 48000u : 44100u;
    if (s->ntracks) { s->fl = group_fl(s, track_group(s, s->pl.track < s->ntracks ? s->pl.track : 0)); avs_set_stream(&s->av, s->grp_bp[s->grp], s->rate_hz); }
}
/* sh.title[0] / artist[0]: the playing track (a UI shows it whichever page of the list is open) */
static void pub_playing(Engine *s) {
    const SbfInfo *in = track_info(s, s->pl.track);
    m_strncpy(s->sh.title[0], in ? in->title : "", MSV_TXT - 1); s->sh.title[0][MSV_TXT - 1] = 0;
    m_strncpy(s->sh.artist[0], in ? in->artist : "", MSV_TXT - 1); s->sh.artist[0][MSV_TXT - 1] = 0;
    s->title_t = s->pl.track;
}
/* sh.title[1..] / artist[1..]: the rows of `page` (one header read per row; the page number itself is published by eng_status, after the rows are in place) */
static void fill_page(Engine *s, unsigned page) {
    unsigned r, rows = mp_rows_in(s->ntracks, page); SbfInfo in;
    for (r = 0; r < MP_ROWS; r++) {
        int ok = r < rows && read_header(s, page * MP_ROWS + r, &in);
        m_strncpy(s->sh.title[1 + r], ok ? in.title : "", MSV_TXT - 1); s->sh.title[1 + r][MSV_TXT - 1] = 0;
        m_strncpy(s->sh.artist[1 + r], ok ? in.artist : "", MSV_TXT - 1); s->sh.artist[1 + r][MSV_TXT - 1] = 0;
    }
}
/* track list, address and stream parameters; only while nothing is connected. An unchanged track list keeps the player's place (track,
   position, open file), so Play after a link loss resumes where it stopped (the UI asks for a rescan on every open). */
static void eng_apply_library(Engine *s, const MusicDiscovery *found) {
    PlMode mode = s->pl.mode; u32 before = s->lib_sum; int loaded = s->sh.magic == MSV_MAGIC;   /* eng_init sets magic after the first load */
    s->no48 = 0; s->plug_fail = 0; s->note = 0;                  /* a new look at the library: try the plugin and 48 kHz again */
    unsigned old_slot = s->pl.track < s->ntracks ? s->slot_of[s->pl.track] : MP_SLOTS;
    unsigned selected = md_find_slot(found, old_slot);
    u32 sum = md_sum(found);
    if (!s->bt_selected_addr) s->has_addr = read_addr(s->bd);
    if (!s->has_saved && !s->save_pending) { u8 a[6]; char n[SAVED_NAME_MAX]; if (read_addr_name(a, n) && n[0]) { for (unsigned k = 0; k < SAVED_NAME_MAX; k++) s->saved_name[k] = 0; memcpy(s->saved_addr, a, 6); memcpy(s->saved_name, n, sizeof n); s->has_saved = 1; } }   /* a file without a name (the old companion's address-only file) is no saved device; never overwrites a connection made since */
    if (loaded && sum == before && s->ntracks == found->count && !memcmp(s->slot_of, found->slots, found->count)) return;
    s->library_updating = 1;
    s->ntracks = found->count; s->lib_sum = sum; s->cur_t = ~0u;
    memcpy(s->slot_of, found->slots, sizeof s->slot_of);
    memcpy(s->grp_of, found->groups, sizeof s->grp_of);
    memcpy(s->grp_bp, found->bitpool, sizeof s->grp_bp);
    s->playlist_active = 0; player_set_order(&s->pl, 0, 0);
    if (s->fd >= 0) { f_close(s->fd); s->fd = -1; }
    opus_unload(s);
    player_init(&s->pl, s->ntracks); s->grp = 0;
    if (s->ntracks) {
        const SbfInfo *in = track_info(s, selected);
        s->grp = (u8)track_group(s, selected); s->fl = group_fl(s, s->grp); s->pl.track = selected; s->pl.duration_ms = in ? sbf_duration_ms(in) : 0;
    }
    s->pl.mode = mode;
    s->hold = s->reconn = 0; s->rate_hz = 44100u;
    avs_init(&s->av, &s->io, s, s->ntracks ? s->grp_bp[s->grp] : 35);
    session_setup(s);
    s->wpage = (u8)mp_page_of(s->pl.track); fill_page(s, s->wpage); pub_playing(s);
    s->sh.ntracks = (u8)s->ntracks; s->pub_force = 1; s->gen++; s->sh.gen = s->gen; s->library_updating = 0;
}

/* runs in the image copy that will own the engine (the resident copy, or the UI's own image in foreground mode) */
static void eng_init(Engine *s, u32 resident) {
    fill8(s, 0, sizeof(Engine)); s->fd = -1; s->pub_vol = 0xffu; s->pub_track = ~0u; s->pub_st = ~0u; s->cur_t = s->title_t = ~0u;
    s->resident = (u8)(resident != 0u); s->rate_hz = 44100u;
    s->oio.read = of_read; s->oio.init = of_init; s->oio.decode = of_dec; s->oio.encode = of_enc; s->oio.ctx = s;
    s->fw_ok = fw_check();
    if (s->fw_ok) appdata_ensure(MUSIC_DIR);   /* before the first write of any engine (resident or foreground); the companion cannot create the folder */
    s->io.open_signalling = io_open_sig; s->io.open_media = io_open_media; s->io.send_sig = io_send; s->io.close_channels = io_close;
    s->rio.open = rc_open; s->rio.send = rc_send; s->rio.close = rc_close; s->rio.key = rc_key; avr_init(&s->rc, &s->rio, s);
    s->sh.vol_pct = MSV_VOL_UNKNOWN;
    scan_initial(&s->discovery); eng_apply_library(s, &s->discovery);
    md_begin(&s->discovery);
    s->rescan_pending = s->resident; /* discover sparse files after the first fast screen, not in the GUI callback */
    s->refresh_polled = lv_tick_get(); s->hash_fd = -1;
    s->sh.native_ok = (u8)(0xfau | (resident && s->fw_ok && native_present()));   /* 0x08: the parking layout (ui_open, wake); a UI without it must not attach */
#if MUSIC_HASH_PROBE
    s->sh.native_ok |= HASH_PROBE_LAYOUT;
#endif
    eq_init(&s->eq); s->eq_on = 1;
    s->sh.flags = (u8)(MF_PAGED | (resident ? MF_RESIDENT : 0) | (s->fw_ok ? MF_FW_OK : 0));   /* FW_OK from the start: the UI must not say "unsupported firmware" until the first step */
    s->sh.abi = MSV_ABI; s->sh.size = (u16)sizeof(MsvShared);
    if (s->fw_ok) g_slot = (u32)s;
    s->sh.magic = MSV_MAGIC;
}
/* Opens track t and positions the file at its first frame or packet. Returns 0, or the NOTE_ that stops the player (an Opus track whose plugin or feed cannot start).
   A v1 track returns the Opus memory to the heap; an Opus track loads the plugin (once: it stays while the player keeps a place, see eng_step). */
static unsigned load_track(Engine *s, unsigned t) {
    char path[MP_PATH_BYTES]; u8 hdr[SBF_HEADER_SIZE]; unsigned g = track_group(s, t), why = 0; const SbfInfo *in = track_info(s, t);
    if (s->fd >= 0) { f_close(s->fd); s->fd = -1; }
    post(s, bt_flush, s->wr);                                    /* drop what the BT thread has not sent of the old track */
    s->eof = 0; s->seek_active = 0; s->seek_base = 0; s->pl.duration_ms = in ? sbf_duration_ms(in) : 0; s->pl.pos_ms = 0; s->grp = (u8)g;
    if (g == 0) opus_unload(s);
    s->fd = in ? f_open(mp_slot_path(path, s->slot_of[t]), "r") : -1;
    if (s->fd >= 0 && f_read(s->fd, hdr, SBF_HEADER_SIZE) != SBF_HEADER_SIZE) { f_close(s->fd); s->fd = -1; }
    if (s->fd < 0) s->eof = 1;
    else if (g) {
        why = opus_ready(s);
        if (!why && of_begin(s->op->feed, &s->oio, in->frames, in->pkt_max, in->pre_skip, in->frame_len)) why = NOTE_BAD_PLUGIN;
        if (why) { f_close(s->fd); s->fd = -1; s->eof = 1; }
    }
    return why;
}
static void eng_act(Engine *s, unsigned a) {
    if (a & PA_LOAD_TRACK) {
        unsigned why = track_note(s, s->pl.track);
        s->note = 0;
        if (!why) why = load_track(s, s->pl.track);
        if (why) { s->note = (u8)why; s->hold = s->reconn = 0; a = player_cmd(&s->pl, PC_STOP); }   /* cannot play it: stop with the reason on screen, never retry in a loop */
        else if (s->grp != s->cur_grp && s->av.state != AS_IDLE && s->av.state != AS_FAILED) {
            /* the open connection carries the other stream (44.1 kHz SBC against 48 kHz from Opus, set at SetConfiguration): close it and connect again for this track.
               The player shows "connecting" and keeps the user's intent to play; eng_step reconnects when the close is done. */
            int play = s->pl.state == PL_STREAMING;
            s->hold = 1; s->reconn = 1; s->pl.state = PL_CONNECTING; s->pl.want_play = play;
            a &= ~(unsigned)(PA_START_STREAM | PA_CONNECT | PA_SUSPEND);
            if (s->av.state != AS_CLOSING && !s->close_pending) { s->close_issued = 0; s->close_pending = 1; post(s, bt_close, 0); }
        }
    }
    if (a & PA_CONNECT) { if (!s->has_addr || !s->fw_ok) { player_cmd(&s->pl, PC_LINK_FAIL); } else { session_setup(s); post_connect(s); } }
    if (a & PA_START_STREAM) {
        if (s->av.state == AS_READY) post(s, bt_start, 0);
        else if (s->av.state == AS_IDLE || s->av.state == AS_FAILED) { s->pl.state = PL_CONNECTING; s->pl.want_play = 1; session_setup(s); post_connect(s); }
    }
    if (a & PA_SUSPEND) post(s, bt_suspend, 0);
    if (a & PA_DISCONNECT) { s->seek_active = 0; s->close_issued = 0; s->close_pending = 1; post(s, bt_close, 0); }
}
/* going forward (next, end of a track): a track that cannot be played now (Opus without its plugin or without 48 kHz) is skipped; if a whole lap finds none, eng_act stops with the reason */
static unsigned eng_skip(Engine *s, unsigned a) {
    unsigned n = 0;
    while ((a & PA_LOAD_TRACK) && track_note(s, s->pl.track) && n++ < s->ntracks) a = player_cmd(&s->pl, PC_NEXT);
    return a;
}
/* Reopen and scan in bounded chunks: the firmware exposes only sequential reads. */
static void eng_seek(Engine *s, unsigned forward, u32 amount) {
    u32 pos, end, target, units, scanned = 0; unsigned why;
    if (s->fd < 0 || s->reconn || !s->pl.duration_ms ||
        ((s->pl.state == PL_IDLE || s->pl.state == PL_ERROR) && !s->pl.resume)) return;
    pos = s->seek_active ? s->seek_target : s->pl.pos_ms;
    end = s->pl.duration_ms > 100u ? s->pl.duration_ms - 100u : 0;
    if (pos > end) pos = end;
    target = forward ? (amount >= end - pos ? end : pos + amount) : (amount >= pos ? 0 : pos - amount);
    if (s->grp) units = target / 20u;
    else { u32 frames = (target / 1280u) * 441u + (target % 1280u) * 441u / 1280u;
        units = frames * s->fl; target = frames * 1280u / 441u; }
    /* A later forward request can extend the scan already in progress. A backward
       request must reopen because the firmware file API only reads forward. */
    if (s->seek_active) {
        if (s->grp) scanned = s->op->feed->packets_done;
        else scanned = s->seek_scanned;
        if (units >= scanned) { s->seek_target = target; s->pl.pos_ms = target; s->seek_left = units - scanned; return; }
    }
    why = load_track(s, s->pl.track);
    if (why || s->fd < 0) { s->note = why ? (u8)why : NOTE_BAD_FILE; eng_act(s, player_cmd(&s->pl, PC_STOP)); return; }
    s->seek_target = target; s->pl.pos_ms = target; s->seek_active = 1; s->seek_scanned = 0;
    if (!++s->seek_serial) ++s->seek_serial;
    post(s, bt_seek_flush, s->seek_serial);
    s->seek_left = units;
}
static unsigned eng_seek_step(Engine *s) {
    unsigned n = 0;
    if (!s->seek_active) return 0;
    if (s->grp) {
        if (of_seek_packets(s->op->feed, &s->oio, &s->seek_left, 256u)) return NOTE_BAD_FILE;
    } else {
        u8 buf[512];
        while (s->seek_left && n++ < 32u) { u32 count = s->seek_left < sizeof buf ? s->seek_left : sizeof buf; i32 got = f_read(s->fd, buf, count);
            if (got <= 0) return NOTE_BAD_FILE;
            s->seek_left -= (u32)got; s->seek_scanned += (u32)got;
        }
    }
    if (!s->seek_left && s->seek_flush == s->seek_serial) { s->seek_base = s->seek_target; s->seek_active = 0; }
    return 0;
}
static int eng_busy(const Engine *s) { return !s->ntracks || !s->fw_ok || s->close_pending || s->av.state == AS_CLOSING; }
/* No headphone link (the player is idle or its last connect failed; the band owns the only link, so this is known without connecting):
   Play and choosing a track say so for a few seconds instead of connecting. Returns whether there is no link. */
static int no_link(Engine *s) {
    if (s->pl.state != PL_IDLE && s->pl.state != PL_ERROR) return 0;
    if (s->pl.tracks) { s->note = NOTE_NO_LINK; s->note_at = lv_tick_get(); }
    return 1;
}
static void eng_cmd(Engine *s, unsigned op, unsigned arg) {
    if(op==MO_BT_DISCONNECT) {
        s->bt_scan_requested=0; s->bt_cancel_requested=1; s->bt_switch_pending=0;
        s->reconn=0; s->hold=0; s->seek_active=0; s->reconn_wait=0;
        if(s->pl.state!=PL_IDLE) eng_act(s,player_cmd(&s->pl,PC_STOP));
        return;
    }
    if(op==MO_BT_CANCEL) { s->bt_scan_requested=0; s->bt_cancel_requested=1; return; }
    if(op==MO_BT_DISCOVER || op==MO_BT_RESCAN) {
        if(!s->resident) return;
        if(op==MO_BT_RESCAN || discovery_idle(s)) {
            s->bt_scan_requested=1; s->bt_cancel_requested=0;
            if(op==MO_BT_RESCAN) { s->reconn=0; s->hold=0; s->seek_active=0; s->reconn_wait=0; }
            if(op==MO_BT_RESCAN && s->pl.state!=PL_IDLE && s->pl.state!=PL_ERROR) eng_act(s,player_cmd(&s->pl,PC_STOP));
        }
        return;
    }
#if MUSIC_HASH_PROBE
    if (op == MO_HASH_PROBE) { hash_begin(s, arg); return; }
    if (op == MO_HASH_CANCEL) { if (s->hash_seq == arg) hash_cancel(s); return; }
    if (op != MO_RESCAN && op != MO_PAGE) hash_cancel(s); /* user playback/control wins */
#endif
    if (s->index_scan && op != MO_RESCAN) { index_discard(s); md_begin(&s->discovery); }
    if(op==MO_BT_SELECT) {
        BpResident *r=__atomic_load_n(&s->bt_discovery,__ATOMIC_ACQUIRE); BpEvent event; unsigned i;
        if(!s->ntracks) { __atomic_store_n(&s->bt_select_result,3u,__ATOMIC_RELEASE); return; }
        if(arg==BT_SAVED_ROW) {
            if(!s->fw_ok || !s->has_saved) { __atomic_store_n(&s->bt_select_result,2u,__ATOMIC_RELEASE); return; }
            for(i=0;i<6;i++) s->bt_target[i]=s->saved_addr[i];
            for(i=0;i<SAVED_NAME_MAX;i++) s->target_name[i]=s->saved_name[i];
        } else {
            if(!s->fw_ok || !r || !mdb_event(r,arg,&event,__atomic_load_n(&s->bt_select_generation,__ATOMIC_ACQUIRE)) || event.kind!=BP_FOUND) { __atomic_store_n(&s->bt_select_result,2u,__ATOMIC_RELEASE); return; }
            for(i=0;i<6;i++) s->bt_target[i]=event.addr[i];
            for(i=0;i<SAVED_NAME_MAX;i++) s->target_name[i]=0;
            music_bt_name(s->target_name,sizeof s->target_name,event.name,event.name_len);
            if(!s->target_name[0]) { static const char hex[]="0123456789ABCDEF"; unsigned k,o=0; const char *d="Device "; while(*d) s->target_name[o++]=*d++; for(k=0;k<6;k++) { u8 b=event.addr[5-k]; if(k) s->target_name[o++]=':'; s->target_name[o++]=hex[b>>4]; s->target_name[o++]=hex[b&15]; } s->target_name[o]=0; }   /* an unnamed scan result is listed as "Device AA:BB:..": save that label */
        }
        s->reconn=0; s->hold=0; s->seek_active=0; s->reconn_wait=0;
        s->bt_switch_started=lv_tick_get(); s->bt_switch_pending=1; s->bt_scan_requested=0; s->bt_cancel_requested=1;
        if(s->pl.state!=PL_IDLE && s->pl.state!=PL_ERROR) eng_act(s,player_cmd(&s->pl,PC_STOP));
        return;
    }
    if (op == MO_PLAY_PAUSE || op == MO_NEXT || op == MO_PREV || op == MO_SELECT || op == MO_CONNECT) s->empty_run = 0;   /* the user's own command starts a new count */
    switch (op) {
    case MO_SEEK_FORWARD: case MO_SEEK_BACK: eng_seek(s, op == MO_SEEK_FORWARD, arg * 100u); return;
    case MO_PLAY_PAUSE:
        if (eng_busy(s) || (s->playlist_active && !s->pl.order_count)) return;
        if (s->pl.state == PL_CONNECTING) { s->pl.want_play = !s->pl.want_play; return; }
        if (no_link(s)) return;                                    /* Play never connects the headphones; Connect does */
        eng_act(s, player_cmd(&s->pl, PC_PLAY_PAUSE)); return;
    case MO_NEXT: case MO_PREV:
        if (s->ntracks && s->fw_ok && !(s->playlist_active && !s->pl.order_count)) { unsigned a = player_cmd(&s->pl, op == MO_NEXT ? PC_NEXT : PC_PREV); eng_act(s, op == MO_NEXT ? eng_skip(s, a) : a); }
        return;
    case MO_CONNECT:
        if (!s->fw_ok || s->close_pending || s->av.state == AS_CLOSING) return;
        if (s->bt_discovery && bp_load(&s->bt_discovery->phase)!=BP_DONE && bp_load(&s->bt_discovery->phase)!=BP_FAILED) return;
        if (s->note == NOTE_NO_LINK) s->note = 0;
        eng_act(s, player_cmd(&s->pl, (s->pl.state == PL_IDLE || s->pl.state == PL_ERROR) ? PC_CONNECT : PC_STOP)); return;
    case MO_SELECT: {
        unsigned a, i;
        if (eng_busy(s) || arg >= s->ntracks || (s->playlist_active && !s->pl.order_count)) return;
        if (s->pl.order_count) { for (i=0; i<s->pl.order_count && s->pl.order[i]!=arg; i++) {} if (i==s->pl.order_count) return; }
        a = player_select(&s->pl, arg);
        if (s->pl.state == PL_IDLE || s->pl.state == PL_ERROR) { eng_act(s, a & (unsigned)(PA_PUSH_META | PA_PUSH_STATE)); no_link(s); }   /* the track is chosen (Connect loads it); playing it needs the headphones connected first */
        else {
            eng_act(s, a);
            if (s->pl.state == PL_PAUSED) eng_act(s, player_cmd(&s->pl, PC_PLAY_PAUSE));
            else if (s->pl.state == PL_CONNECTING) s->pl.want_play = 1;
        }
        return; }
    case MO_ALL:
        s->playlist_active=0; player_set_order(&s->pl,0,0); return;
    case MO_ARTIST: {
        SbfInfo first, cur; u8 order[MP_SLOTS]; unsigned i,n=0;
        if (arg>=s->ntracks || !read_header(s,arg,&first)) return;
        for (i=0;i<s->ntracks;i++) if (read_header(s,i,&cur) && !memcmp(cur.artist,first.artist,SBF_ARTIST_MAX+1u)) order[n++]=(u8)i;
        if (n) { s->playlist_active=0; player_set_order(&s->pl,order,n); } return; }
    case MO_PLAYLIST: {
        MlList lists[ML_MAX_LISTS]; unsigned count=0, i,j,n=0; u8 order[MP_SLOTS]; u8 *data; int had_opus;
        s->playlist_active=1; player_set_order(&s->pl,0,0);
        if (!hg_catalog_begin(&s->sh,&had_opus)) { s->note=NOTE_MAP; eng_act(s,player_cmd(&s->pl,PC_STOP)); return; }
        data=read_catalog(lists,&count);
        if (!data) { hg_catalog_end(&s->sh,had_opus); s->note=NOTE_PLAYLIST; eng_act(s,player_cmd(&s->pl,PC_STOP)); return; }
        if (arg<count) for (i=0;i<lists[arg].count;i++) {
            const u8 *p=lists[arg].entries+i*ML_ENTRY_BYTES;
            for (j=0;j<s->ntracks && s->slot_of[j]!=p[0];j++) {}
            if (j<s->ntracks) {
                s->list_hash_a[j]=ml_u32(p+1); s->list_hash_b[j]=ml_u32(p+5); order[n++]=(u8)j;
            }
        }
        app_free(data);
        hg_catalog_end(&s->sh,had_opus);
        if (n) { player_set_order(&s->pl,order,n); s->playlist_active=1; }
        else { s->note=NOTE_PLAYLIST; eng_act(s,player_cmd(&s->pl,PC_STOP)); }
        return; }
    case MO_PAGE:                                                   /* the rows of a page into the shared titles first, then the page number (eng_status) */
        if (arg < mp_pages(s->ntracks)) { fill_page(s, arg); s->wpage = (u8)arg; }
        return;
    case MO_EQ: { unsigned band = arg / 13u; int gain = (int)(arg % 13u) - 6;
        if (band < EQ_BANDS) { eq_set(&s->eq, band, gain); s->eq_gain[band] = (int8_t)gain; }
        return; }
    case MO_EQ_ON: eq_enable(&s->eq, (int)arg); s->eq_on = arg ? 1 : 0; return;
    case MO_MODE: s->pl.mode = (PlMode)(((unsigned)s->pl.mode + 1u) % 3u); return;
    case MO_VOL_UP: case MO_VOL_DOWN:                              /* to the BT thread, where rc lives; not through Player (the headphone owns the level) */
        if (s->fw_ok && s->rc.state == AR_READY) post(s, bt_vol, op == MO_VOL_UP ? 1u : 2u);
        return;
    case MO_VOL_SET:
        if (s->fw_ok && s->rc.state == AR_READY) post(s, bt_vol_set, arg > 100u ? 100u : arg);
        return;
    case MO_RESCAN:
        s->rescan_pending = 1;
        return;
    }
}
/* wake the BT thread's pump (it runs the pacer and sends from the ring); idle and error cost no posts */
static int pump_wanted(const Engine *s) {
    return ep_pump_wanted(s->pl.state == PL_CONNECTING || s->pl.state == PL_STREAMING || s->pl.state == PL_PAUSED, s->close_pending != 0, s->reap_any != 0);   /* reap_any: deferred closes after a link loss */
}
static void pump_kick(Engine *s) {
    if (ep_kick_posts(s->pacer_on != 0, pump_wanted(s), s->pump_posted != 0)) { s->pump_posted = 1; post(s, bt_pump, 0); }   /* with the pacer thread running it posts instead */
    else if (s->pacer_on && s->pacer_parked && pump_wanted(s)) { void *w = s->pwake; if (w) F(RT_SEM_GIVE, i32, (void *))(w); }   /* the parked pacer: wake it (it re-checks pump_wanted after marking itself parked) */
}
/* Opus: the second producer into the ring, instead of refill (the track's group decides; never both). Decodes ahead to OF_FILL frames, at most OF_PKTS_PER_STEP packets per call, and wakes the
   pump before each packet: a decode is a burst of several ms and the pacer (BT thread, higher priority) must keep sending from the ring meanwhile. Returns a NOTE_ when the track must be given up. */
static unsigned refill_opus(Engine *s) {
    OfRing r; unsigned i; int st = 0; OpusFeed *f;
    if (!s->op || s->fd < 0 || s->eof || s->hold) return 0;
    f = s->op->feed; r.base = &s->ring[0][0]; r.slot = RING_SLOT; r.count = RING_FRAMES; r.wr = &s->wr; r.rd = &s->rd;
    for (i = 0; i < OF_PKTS_PER_STEP && !st; i++) {
        if (s->wr != s->rd) pump_kick(s);
        if (!of_refill(f, &s->oio, &r, OF_FILL, 1, &st) && !st) break;   /* the ring is full enough */
    }
    if (st == OF_END) s->eof = 1;
    return st == OF_FATAL ? (f->err == OFE_FILE ? NOTE_BAD_FILE : NOTE_DECODE) : 0;
}
static void refill(Engine *s) {
    u8 buf[8 * RING_SLOT]; unsigned fl = s->fl, k, got, chunks = 4;
    if (s->hold) return;
    while (chunks-- && s->fd >= 0 && !s->eof && s->wr - s->rd + 8u <= RING_FRAMES) {
        i32 r = f_read(s->fd, buf, 8u * fl);
        if (r <= 0) { s->eof = 1; break; }
        got = (unsigned)r / fl;
        for (k = 0; k < got; k++) mcopy(s->ring[(s->wr + k) & (RING_FRAMES - 1u)], buf + k * fl, fl);
        s->wr += got;
        if (got < 8u) { s->eof = 1; break; }
    }
}
/* Native Music control: the band player owns the stock Music UI while it is connecting, playing or paused (and the firmware hooks exist).
   Frames go straight into the stock PROTO_MUSIC handler, the same function the PROTO thread calls for the phone's frames. */
static void music_rx(const u8 *f, size_t n) { F(MUSIC_RX, void, (u32, const u8 *, u32))(9, f, (u32)n); }
static unsigned pub_state_code(const Player *p) { return p->state == PL_STREAMING ? 3u : p->state == PL_PAUSED ? 2u : p->state == PL_CONNECTING ? 6u : 1u; }
static void eng_publish(Engine *s) {
    u8 f[200]; size_t n; u32 now; unsigned st; int active, sent_state = 0;
    if (!(s->sh.native_ok & 1u)) return;
    active = s->pl.state == PL_CONNECTING || s->pl.state == PL_STREAMING || s->pl.state == PL_PAUSED;
    if (!active) {
        if (s->sh.band_source) {                                 /* hand the stock UI back to the phone: last frame says stopped */
            Player stopped; stopped.state = PL_IDLE; stopped.pos_ms = 0;
            n = pm_state(f, &stopped); music_rx(f, n);
            s->sh.band_source = 0; s->pub_track = ~0u; s->pub_st = ~0u;
        }
        return;
    }
    if (!s->sh.band_source) { s->sh.band_source = 1; s->pub_force = 1; }   /* set first: the stock handler's own requests to the phone are then consumed by the hook */
    now = lv_tick_get(); st = pub_state_code(&s->pl);
    if (s->pub_force || s->pub_track != s->pl.track) {
        const SbfInfo *in = track_info(s, s->pl.track);
        n = pm_meta(f, in ? in->title : "", in ? in->artist : "", s->pl.duration_ms); music_rx(f, n); s->pub_track = s->pl.track;
    }
    if (s->pub_force || st != s->pub_st || (st == 3u && now - s->pub_ms >= 1000u)) { n = pm_state(f, &s->pl); music_rx(f, n); s->pub_st = st; s->pub_ms = now; sent_state = 1; }
    /* the queue for the stock list page (mqueue.h): the file name and count (0x19) once per file, then the queue info (0x20) with each state frame, which makes an open list page read the file
       (a firmware hook that decodes {09} also gets MO_QUEUE and answers on request). The 0x20 handler sends a {09} back, which the hook turns into MO_QUEUE: q_echo skips that one. */
    if (s->q_state == 1u && s->q_sum == s->lib_sum && (sent_state || s->q_force)) {
        unsigned qn = s->ntracks < MQ_MAX ? s->ntracks : MQ_MAX; char name[10];
        if (!s->q_pub || s->q_force) { mq_name(name, s->q_sum); n = mq_resp(f, qn, name); music_rx(f, n); s->q_pub = 1; }
        n = mq_info(f, qn); s->q_echo = 1; music_rx(f, n);
    }
    s->q_force = 0;
    /* headphone volume for the stock slider: the range once per source start, the level when it changed (the slider restarts from it after a drag, which is how a tap shows) */
    if (s->pub_force) { n = pm_vol_cap(f, MSV_STOCK_VOL_MAX); music_rx(f, n); s->pub_vol = 0xffu; }
    { int pct = avr_level_pct(&s->rc);
      if (pct >= 0) { unsigned v = msv_vol_pct_to_stock((unsigned)pct); if (v != s->pub_vol) { n = pm_vol_state(f, v); music_rx(f, n); s->pub_vol = (u8)v; } } }
    s->pub_force = 0;
}
static void eng_status(Engine *s) {
    u8 fl = (u8)(s->sh.flags & (MF_RESIDENT | MF_PAGED));
    if (s->fw_ok) fl |= MF_FW_OK;
    if (!s->ntracks) fl |= MF_NO_TRACKS;
    if (!s->has_addr) fl |= MF_NO_ADDR;
    if (s->close_pending || s->av.state == AS_CLOSING) fl |= MF_CLOSING;
    if (s->pl.want_play) fl |= MF_WANT_PLAY;
    if (avr_can_step(&s->rc)) fl |= MF_VOL_STEP;
    { int pct = avr_level_pct(&s->rc); s->sh.vol_pct = (u8)(pct < 0 ? MSV_VOL_UNKNOWN : (unsigned)pct); }
    s->sh.rc_state = (u8)s->rc.state; s->sh.rc_mode = (u8)s->rc.mode; s->sh.rc_error = (u8)s->rc.error;
    s->sh.pl_state = (u8)s->pl.state; s->sh.av_state = (u8)s->av.state;
    s->sh.av_error = (u8)(s->note && (s->av.state == AS_IDLE || s->av.state == AS_FAILED) ? (int)s->note : s->av.error);   /* a NOTE_ (>= 32) shows while the stream is down */ s->sh.mode = (u8)mp_mode_enc((unsigned)s->pl.mode, s->wpage);
    if (s->ntracks && s->title_t != s->pl.track) pub_playing(s);
    s->sh.track = (u8)s->pl.track; s->sh.pos_ms = s->pl.pos_ms; s->sh.dur_ms = s->pl.duration_ms; s->sh.flags = fl; s->sh.steps++;
}
/* ---------- batch hash worker (docs/music-app.md "Batch hash worker"; formats docs/band-data-paths.md "Batch hash request and result") ----------
   The result image lives in lg_buf while mh_live (eng_log waits); file reads go through fr, the BT thread's send buffer, which only a stream uses (lib_idle holds whenever this runs).
   No allocation, no heap guard: a kept Opus decoder does not stop hashing, a stream does (BUSY). Not in the --music-hash-probe build (image allowance): it only notes MRF2 tokens. */
#if !MUSIC_HASH_PROBE
static void hash_publish(Engine *s) {
    i32 fd = f_open(MH_RES_PATH, "w");
    s->mh_dirty = 0;
    if (fd < 0) return;
    f_write(fd, s->lg_buf, MH_RES_BYTES); f_close(fd);                /* a failed write: the phone times out and reads back */
}
static void hash_stop(Engine *s) { if (s->hash_job.state == MV_READING) mv_cancel(&s->hash_job); }
/* the band is needed (player, link, seek) or a command took it: say BUSY for everything left, then give lg_buf back */
static void hash_abort(Engine *s) {
    u8 *r = (u8 *)s->lg_buf;
    if (!s->mh_live) return;
    if (s->hash_job.state == MV_READING) { mv_cancel(&s->hash_job); mh_hash_record(r, s->mh_idx, &s->hash_job); }
    mh_busy_all(r); hash_publish(s); s->mh_live = 0;
}
/* a new request (token never seen): a fresh image, DONE entries carried within the same batch, the running slot kept if still named; published at once as the acknowledgement */
static void hash_accept(Engine *s, const MhRequest *q) {
    u8 *r = (u8 *)s->lg_buf; int keep = -1;
    if (s->mh_live) {
        mh_res_init(s->fr, q); mh_res_carry(s->fr, r);                /* fr is free: polling runs only while lib_idle */
        if (s->hash_job.state == MV_READING) keep = mh_find(s->fr, mh_slot(r, s->mh_idx));
        mcopy(r, s->fr, MH_RES_BYTES);
    } else mh_res_init(r, q);
    if (keep < 0) hash_stop(s); else s->mh_idx = (u8)keep;
    s->mh_live = 1;
    if (!local_size_ok()) { hash_stop(s); mh_busy_all(r); }          /* no size routine on this firmware: never hash, answer BUSY (the phone reads back) */
    hash_publish(s);
}
#endif
/* Requests and the MRF1 hint share MRF_PATH; read it at mh_poll_ms (MRF_POLL_MS idle, faster only for MH_FAST_WINDOW_MS after a new MRF2 token). The first read of
   a resident lifetime only notes an MRF2 token (a request from before the engine ran is not answered). Advisory: never authorization, a path or a mutation. */
static void eng_poll(Engine *s, u32 now) {
    u8 buf[MH_REQ_MAX_BYTES + 1u]; i32 fd, n; MhRequest q; unsigned kind; int primed = s->mh_primed;
    if (!s->resident || !mh_poll_due(now, s->refresh_polled, s->mh_fast, s->mh_fast_t)) return;
    s->refresh_polled = now; s->mh_primed = 1;
    if (!mh_fast_active(now, s->mh_fast, s->mh_fast_t)) s->mh_fast = 0;
    fd = f_open(MRF_PATH, "r"); if (fd < 0) return;
    n = f_read(fd, buf, sizeof buf); if (f_close(fd) || n <= 0) return;
    kind = mh_classify(buf, (unsigned)n, s->refresh_seen, s->mh_seen, &q);
    if (kind == MH_REQ_MRF1) { memcpy(s->refresh_seen, buf, MRF_BYTES); s->rescan_pending = 1; s->mh_fast = 0; if (primed) s->lease_end = now; }   /* the phone's end of batch: back to the slow cadence, the transfer lease ends (the rescan keeps the engine busy until done) */
    else if (kind == MH_REQ_MRF2) {
        memcpy(s->mh_seen, q.token, MH_TOKEN_BYTES);
#if !MUSIC_HASH_PROBE
        if (primed) { s->mh_fast = 1; s->mh_fast_t = now; s->lease_end = ep_lease_renew(now, s->lease_end, EP_LEASE_XFER_MS); hash_accept(s, &q); }
#endif
        (void)primed;
    }
}
#if !MUSIC_HASH_PROBE
static int hash_pending(const Engine *s) { return s->mh_live && (s->hash_job.state == MV_READING || mh_next((const u8 *)s->lg_buf) >= 0); }
/* One bounded slice of hashing. Returns 1 when it used this step (the rescan waits: a partial scan is paused, not discarded). */
static int eng_hash(Engine *s) {
    u8 *r = (u8 *)s->lg_buf; u32 now; unsigned k; int i;
    if (!s->mh_live) return 0;
    if (!lib_idle(s)) { hash_abort(s); return 0; }
    if (!hash_pending(s)) {
        if (s->mh_dirty) hash_publish(s);
        if (!s->mh_fast) s->mh_live = 0;                               /* window over: lg_buf back to the log, no carry into a later batch */
        return 0;
    }
    if (s->hash_job.state != MV_READING) {
        MusicVerifyIo io = {s, hash_size_cb, hash_read_cb, hash_close_cb}; char path[MP_PATH_BYTES]; unsigned slot;
        i = mh_next(r); slot = mh_slot(r, (unsigned)i); s->mh_dirty = 1;
        if (slot >= MP_SLOTS || (s->hash_fd = f_open(mp_slot_path(path, slot), "r")) < 0) { mh_mark_failed(r, (unsigned)i); return 1; }
        if (!mh_hash_begin(&s->hash_job, &io)) { mh_mark_failed(r, (unsigned)i); return 1; }   /* size unknown or over the slot limit; the handle is closed */
        s->mh_idx = (u8)i; s->mh_t0 = lv_tick_get();
    }
    now = lv_tick_get();
    if (now - s->mh_t0 >= MH_SLOT_TIMEOUT_MS) mv_cancel(&s->hash_job);   /* cooperative deadline, not a timeout on a blocking call: BUSY */
    for (k = 0; k < MH_SLICE_READS && s->hash_job.state == MV_READING; k++) {
        mv_step(&s->hash_job, s->fr, sizeof s->fr);
        if (lv_tick_get() - now >= MH_SLICE_MS) break;
    }
    if (s->hash_job.state != MV_READING) { mh_hash_record(r, s->mh_idx, &s->hash_job); s->mh_dirty = 1; }
    if (!hash_pending(s)) hash_publish(s);                             /* drained: one write per request */
    return 1;
}
#else
static int hash_pending(const Engine *s) { (void)s; return 0; }
static int eng_hash(Engine *s) { (void)s; return 0; }
#endif
/* Keep pending requests through playback/teardown. Resident scans are staged in small slices; foreground fallback
   retains its original short on-demand scan (no new periodic GUI filesystem work). */
static void eng_rescan(Engine *s) {
    unsigned i; u32 now = lv_tick_get();
    if (!lib_idle(s)) {
        index_discard(s);
        if (s->discovery.next) md_begin(&s->discovery); /* restart a partial scan when idle again */
        return;
    }
    if (!s->rescan_pending) return;
    if (!s->resident) { scan_initial(&s->discovery); }
    else {
        if (!s->discovery.next) index_begin(s);
        for (i = 0; i < MRF_SCAN_SLOTS && s->discovery.next < MP_SLOTS; i++) {
            if (s->index_scan) index_slot(s); else scan_slot(&s->discovery);
            if (lv_tick_get() - now >= MRF_SCAN_MS) break;
        }
        if (s->discovery.next < MP_SLOTS) return;
    }
    if (s->index_scan && !index_publish_step(s)) return;
    index_discard(s);
    eng_apply_library(s, &s->discovery); md_begin(&s->discovery);
    s->rescan_pending = 0;   /* last: the UI says "no songs" only when the list is in place */
}
/* one engine step: every 10 ms while streaming (resident) or every FG_TICK_MS from the UI timer (foreground) */
static void eng_step(Engine *s) {
    unsigned a = 0, op, arg; u32 now = lv_tick_get(), elapsed = s->last_step ? now - s->last_step : 0;
    if (elapsed > 5000u) elapsed = 5000u;                          /* engine time, never a jump of the clock */
    if (s->note == NOTE_NO_LINK && now - s->note_at > 3500u) s->note = 0;   /* shown once per press: cleared after the toast, so the next press shows it again */
    if (s->last_step && now - s->last_step > s->sh.gap_max_ms && s->pl.state == PL_STREAMING && !s->pacer_on) s->sh.gap_max_ms = now - s->last_step;
    if (s->last_step && now - s->last_step > 200u && s->pl.state == PL_STREAMING) MLG_ADD(&s->lg_en, MLG_EN_N, now, LK_ESTEP, 0, s->pl.pos_ms / 1000u, now - s->last_step, 0, s->wr - s->rd);
    s->last_step = now;
    if (s->close_pending && s->close_issued && (s->av.state == AS_IDLE || s->av.state == AS_FAILED)) s->close_pending = 0;
    if (s->reconn) {                                               /* the connection of the other stream group: connect again for the current track once the old one is down, */
        int down = !s->close_pending && (s->av.state == AS_IDLE || s->av.state == AS_FAILED);
        if (ep_reconn_ready(&s->reconn_wait, down, !s->reap_any, elapsed)) {   /* its deferred channel closes have run (reap_now) and EP_RECONN_DELAY_MS have passed */
            s->reconn = 0; s->hold = 0; s->seen_err = 0; s->reconn_wait = 0; session_setup(s); post_connect(s);
        }
    }
    while (msvq_pop(&s->sh.ui, &op, &arg)) eng_cmd(s, op, arg);
    if(s->bt_cancel_requested && s->bt_discovery) {
        unsigned phase=bp_load(&s->bt_discovery->phase);
        if(phase==BP_SCANNING) mdb_cancel(s->bt_discovery);
        else if(!bp_load(&s->bt_discovery->pending) && phase!=BP_CANCELLING) s->bt_cancel_requested=0;
    }
    if(s->bt_scan_requested && discovery_idle(s)) {
        if(!s->bt_discovery && __atomic_load_n(&s->bt_attempted,__ATOMIC_ACQUIRE)!=1u) {
            BpResident *r=mdb_start(); __atomic_store_n(&s->bt_discovery,r,__ATOMIC_RELEASE); __atomic_store_n(&s->bt_attempted,1u,__ATOMIC_RELEASE);
            if(!r) s->bt_scan_requested=0;
        }
        if(s->bt_discovery && mdb_scan(s->bt_discovery)) s->bt_scan_requested=0;
    }
    if(s->bt_switch_pending) {
        unsigned phase=s->bt_discovery?bp_load(&s->bt_discovery->phase):BP_READY;
        int safe=!s->bt_discovery || (!bp_load(&s->bt_discovery->pending) && (phase==BP_DONE || phase==BP_READY));
        unsigned state=ep_bt_switch_state(safe,phase==BP_FAILED,discovery_idle(s),lv_tick_get()-s->bt_switch_started,BP_TIMEOUT_MS);
        if(state==2u) { s->bt_switch_pending=0; __atomic_store_n(&s->bt_select_result,2u,__ATOMIC_RELEASE); }
        if(state==1u) {
            unsigned i,a; for(i=0;i<6;i++) s->bd[i]=s->bt_target[i]; s->has_addr=1; s->bt_selected_addr=1; s->bt_switch_pending=0; s->save_pending=1;
            a=player_cmd(&s->pl,PC_CONNECT); eng_act(s,a); __atomic_store_n(&s->bt_select_result,(a & PA_CONNECT)?1u:3u,__ATOMIC_RELEASE);
        }
    }
    while (msvq_pop(&s->sh.native, &op, &arg)) {
        if (!s->sh.band_source) continue;                          /* stale presses from before a hand-back */
        if (op == MO_REFRESH) s->pub_force = 1;
        else if (op == MO_PLAY_PAUSE || op == MO_NEXT || op == MO_PREV) eng_cmd(s, op, 0);
        else if (op == MO_SELECT) eng_cmd(s, op, arg);              /* skip-to-item from the stock list page: the item id is the track number (bounds checked in eng_cmd) */
        else if (op == MO_QUEUE) { if (!s->q_echo) s->q_force = 1; } /* the list page asks for the queue (an echo of our own 0x20 does not count) */
        else if (op == MO_VOL_UP || op == MO_VOL_DOWN || op == MO_VOL_SET) {   /* the stock window's volume slider (the hook decodes {07,..}) */
            int pct = op == MO_VOL_SET ? -1 : avr_level_pct(&s->rc);
            if (pct >= 0) eng_cmd(s, MO_VOL_SET, msv_vol_stock_step((unsigned)pct, op == MO_VOL_UP));   /* Absolute Volume: one step of the stock grid, so the published level moves with the slider */
            else eng_cmd(s, op, arg);                                                                   /* passthrough (or level unknown): one AVRCP step / the absolute level */
        }
    }
    s->q_echo = 0;                                                 /* the {09} our 0x20 caused was in the queue just popped */
    while (msvq_pop(&s->keys, &op, &arg)) {                        /* the headphone's own buttons (AVRCP passthrough) */
        op = msv_key_op(op, s->pl.state == PL_STREAMING || (s->pl.state == PL_CONNECTING && s->pl.want_play));
        if (op != MO_NONE) eng_cmd(s, op, 0);
    }
    if (s->seek_active) { unsigned why = eng_seek_step(s); if (why) { s->seek_active = 0; s->note = (u8)why; a |= player_cmd(&s->pl, PC_STOP); } }
    else if (s->grp) { unsigned why = refill_opus(s); if (why) { s->note = (u8)why; a |= player_cmd(&s->pl, PC_STOP); } }   /* a track the decoder gave up: stop, say why */
    else refill(s);
    if (s->av.state == AS_FAILED && s->av.error == AE_RATE) s->no48 = 1;                 /* the headphones lack 48 kHz: no more Opus tracks until a rescan */
    if (s->pl.state == PL_CONNECTING && s->av.state == AS_READY) a |= player_cmd(&s->pl, PC_LINK_UP);
    if (s->save_pending && s->av.state == AS_READY && !memcmp(s->bd, s->bt_target, 6)) {     /* the chosen headphones are up: remember them (once; an unchanged device is not rewritten) */
        s->save_pending = 0;
        if (!s->has_saved || memcmp(s->saved_addr, s->bt_target, 6) || memcmp(s->saved_name, s->target_name, SAVED_NAME_MAX)) {
            memcpy(s->saved_addr, s->bt_target, 6); memcpy(s->saved_name, s->target_name, SAVED_NAME_MAX); s->has_saved = 1; write_saved(s);
        }
    }
    /* a stale AS_FAILED of the session being replaced (reconnect waiting, or connect posted and not yet run by the BT thread) is not a failure of the new one */
    if (s->av.state == AS_FAILED && s->pl.state == PL_CONNECTING && !s->seen_err && !s->reconn && !ep_session_pending(s->started, s->await_sess)) { s->seen_err = 1; a |= player_cmd(&s->pl, PC_LINK_FAIL); }
    /* the stream is gone under a playing or paused player (link loss: FAILED; the headphones closed or aborted it: IDLE): go idle, keep the place */
    if ((s->av.state == AS_FAILED || s->av.state == AS_IDLE) && (s->pl.state == PL_STREAMING || s->pl.state == PL_PAUSED) && !s->close_pending) {
        int lost = s->av.state == AS_FAILED && s->av.error == AE_LINK_LOST, was_play = s->pl.state == PL_STREAMING;
        if (s->av.state == AS_FAILED) s->seen_err = 1;
        a |= player_cmd(&s->pl, PC_LINK_DOWN);
        if (lost && !s->rc_try && s->has_addr && s->fw_ok) {          /* an unintended drop: reconnect once, resume where it was; the next drop may try again only after this one held */
            s->rc_try = 1; s->rc_t0 = now; s->hold = 1; s->reconn = 1; s->reconn_wait = 0; s->pl.state = PL_CONNECTING; s->pl.want_play = was_play;
        }
    }
    if (s->rc_try && now - s->rc_t0 > 20000u && (s->pl.state == PL_STREAMING || s->pl.state == PL_PAUSED)) s->rc_try = 0;   /* it held for 20 s: a later drop gets its own try */
    if (s->av.state != AS_FAILED) s->seen_err = 0;
    if (s->pl.state == PL_STREAMING) {
        if (!s->seek_active) s->pl.pos_ms = s->seek_base + (s->rate_hz == 48000u ? s->sent * 8u / 3u : s->sent * 1280u / 441u);   /* frames sent x 128 samples / rate */
        if (s->eof && s->wr == s->rd) {
            if (ep_track_end(&s->empty_run, s->sent)) { s->note = NOTE_EMPTY; a |= player_cmd(&s->pl, PC_STOP); }   /* EP_EMPTY_RUN_MAX track ends in a row that sent nothing: stop, say so, never cycle (and reconnect) forever */
            else a |= eng_skip(s, player_cmd(&s->pl, PC_TRACK_END));
        }
    }
    /* the BT thread is only woken while there is a stream to drive or close: idle and error cost no posts */
    pump_kick(s);
    eng_act(s, a);
    if (s->op && (s->pl.state == PL_IDLE || s->pl.state == PL_ERROR) && !s->pl.resume && !s->close_pending) opus_unload(s);   /* no place to resume: the Opus memory goes back (a kept place keeps the decoder and its read position) */
    if (lib_idle(s)) eng_poll(s, now);                               /* independent of a pending rescan: a batch-end rescan must not hide new requests */
#if MUSIC_HASH_PROBE
    if (s->hash_buf) hash_step(s); else
#endif
    if (!eng_hash(s)) eng_rescan(s);                                 /* hashing first; the rescan resumes where it paused */
    eng_publish(s);
    eng_status(s);
}
/* The screen is off: the stock LCD handler 0x2c14b948 sets the power-state byte to 2 on message 0x601/0x602 (screen off) and to 0 on 0x600 (screen on); static
   analysis of the decompiled handler, docs/music-app.md "Why playback stopped with the screen off". The handler's literal word must name the byte, else this reads
   as "screen on" (the old, faster cadence): another firmware never slows the engine. */
#define LCD_STATE_LIT 0x2c14bc5cu   /* literal pool word of 0x2c14b948: the address of the power-state byte */
#define LCD_STATE_ADDR 0x2010d0b0u
static int screen_dark(void) { return *(const volatile u32 *)LCD_STATE_LIT == LCD_STATE_ADDR && *(const volatile u8 *)LCD_STATE_ADDR == 2u; }
/* the resident thread: never returns (see the file comment) */
/* osDelay's unit is not milliseconds (measured on the band, 2026-12-10: osDelay(1000) returned after about 1 ms, the engine spun at ~960 steps/s and starved the lower-priority
   phone protocol thread). Measure the units per millisecond once with lv_tick_get instead of assuming. */
static u32 dly_measure(u32 units) { u32 t0 = lv_tick_get(); os_delay(units); return lv_tick_get() - t0; }
static u32 dly_calibrate(void) {                                     /* units per ms of the blocking osDelay: one 20-unit sleep (about 20 ms if the unit is the 1 kHz tick: per = 1) */
    u32 e = dly_measure(20u), per = e ? 20u / e : 1u;
    return per < 1u ? 1u : per > 100u ? 100u : per;
}
/* Background refresh of /user/space.txt (docs/space-probe.md "Background refresh"). Only here, in the resident thread, and only while the player is idle or in error with no link or close
   in progress: the yaffs calls take the file-system lock, which a file transfer may hold, and while streaming or connecting a wait would starve the ring. At most one measurement per
   SP_BG_INTERVAL_MS; the file is rewritten only when sp_bg_changed says so (and sp_store skips a byte-identical file). A failed guard calls nothing and switches the job off. */
static void eng_space(Engine *s) {
    SpReport r; u32 now;
    if (s->sp_off || !(s->pl.state == PL_IDLE || s->pl.state == PL_ERROR) || s->close_pending || s->reconn || s->reap_any || !(s->av.state == AS_IDLE || s->av.state == AS_FAILED)) return;
    now = lv_tick_get();
    if (!sp_bg_due(now, s->sp_armed, s->sp_n)) return;
    s->sp_armed = now; s->sp_n = 1;
    sp_measure(&r);
    if (!r.guard) { s->sp_off = 1; return; }
    if (!sp_bg_changed(&s->sp_last, &r)) return;
    s->sp_last = r;
    sp_store(s->sp_buf, sp_file(&r, s->sp_buf), s->sp_tmp);
}
/* The queue file the stock list page reads (mqueue.h, docs/research/stock-music-volume-queue.md "List file format"): one fixed path, at most MQ_FILE_MAX bytes, rewritten in place with one f_open "w"
   only when the track list changed (the name inside is derived from lib_sum, so the stock cache re-reads it) and at most once per list per boot, never append. Resident thread only, never while
   the player connects or streams (the yaffs calls take the file-system lock). A failed write is not retried until the list changes (q_state 2) and nothing is announced for it. */
static void eng_queue(Engine *s) {
    u8 buf[512], rec[MQ_REC_MAX]; char name[10]; unsigned n, i, k; i32 fd; int ok = 1;
    if (!s->resident || !s->fw_ok || !s->ntracks || (s->q_state && s->q_sum == s->lib_sum)) return;
    if (!(s->pl.state == PL_IDLE || s->pl.state == PL_ERROR || s->pl.state == PL_PAUSED) || s->close_pending || s->reconn) return;
    n = s->ntracks < MQ_MAX ? s->ntracks : MQ_MAX; mq_name(name, s->lib_sum);
    s->q_sum = s->lib_sum; s->q_state = 2; s->q_pub = 0;
    fd = f_open(MQ_PATH, "w");
    if (fd < 0) return;
    k = (unsigned)mq_hdr(buf, n, name);
    for (i = 0; i < n && ok; i++) {
        SbfInfo in; unsigned m;
        if (!read_header(s, i, &in)) { in.title[0] = '?'; in.title[1] = 0; in.artist[0] = 0; }
        m = (unsigned)mq_rec(rec, i, in.title, in.artist);
        if (k + m > sizeof buf) { ok = f_write(fd, buf, k) == (i32)k; k = 0; }
        memcpy(buf + k, rec, m); k += m;
    }
    if (ok && k) ok = f_write(fd, buf, k) == (i32)k;
    f_close(fd);
    if (ok) s->q_state = 1;
}
/* The pump pacer (resident mode only, priority THREAD_PRIO_PACER): it was added while the engine thread ran at 10, when the stock threads (GUI 41 on a screen on/off redraw) starved it, so no bt_pump
   was posted and the headphones' buffer drained (inference from code); the engine now runs at THREAD_PRIO (42) and the pacer stays the single poster. This thread does nothing else than post bt_pump to the BT thread (46), at once preempting the GUI: no file I/O, no allocation, no LVGL. */
static void pacer_thread(void *arg) {
    Engine *s = (Engine *)arg; u32 units = s->dly_per_ms ? s->dly_per_ms : 1u;   /* own units per ms, corrected from measured sleeps (ep_pacer_adapt): never trust the one-time calibration at priority 45 */
    for (;;) {
        int fast = s->pl.state == PL_STREAMING || s->pl.state == PL_CONNECTING; u32 want, t0, got;
        if (ep_pump_post(pump_wanted(s), s->pump_posted != 0)) { s->pump_posted = 1; post(s, bt_pump, 0); }
        if (s->pwake && !pump_wanted(s)) {                         /* nothing to post: park until the engine's pump_kick gives (or a heartbeat) */
            void *w = s->pwake; i32 st;
            s->pacer_parked = 1; __sync_synchronize();
            if (!pump_wanted(s)) {                                 /* re-checked after marking: either this sees the new state or pump_kick sees pacer_parked */
                t0 = lv_tick_get(); st = F(RT_SEM_TAKE, i32, (void *, u32))(w, EP_PARK_BEAT_MS * (units < 0xffffffffu / EP_PARK_BEAT_MS ? units : 0xffffffffu / EP_PARK_BEAT_MS)); got = lv_tick_get() - t0;   /* its own corrected units, clamped to u32 */
                if (st != 0 && !(st == -2 && got >= 1000u)) s->pwake = 0;   /* an at-once failure: never spin on it, timed sleeps from now on */
            }
            s->pacer_parked = 0; __sync_synchronize();
            continue;
        }
        want = ep_pacer_period_ms(fast, s->pl.state == PL_PAUSED, s->close_pending != 0, s->reap_any != 0, screen_dark());
        t0 = lv_tick_get(); os_delay(want * units); got = lv_tick_get() - t0;
        s->lg_sum.over_last = got > want ? got - want : 0u; if (s->lg_sum.over_last > s->lg_sum.over_max) s->lg_sum.over_max = s->lg_sum.over_last;
        units = ep_pacer_adapt(units, got, want);
    }
}
static void pacer_start(Engine *s) {
    put(s->pname, "music_pacer");
    s->pattr.name = s->pname; s->pattr.stack_size = THREAD_STACK_PACER; s->pattr.priority = THREAD_PRIO_PACER; s->pattr.tz_module = 1;   /* as the engine thread: RTOS-allocated stack and control block */
    s->pacer_on = 1;                                            /* before the thread can run: pump_kick must not post alongside it */
    s->pacer_thread = ((os_thread_new_t)(OS_THREAD_NEW | 1u))((u32)pacer_thread, s, &s->pattr);   /* this code runs in the resident copy: its function addresses are the copy's (relocated) */
    if (!s->pacer_thread) s->pacer_on = 0;                      /* no pacer: the engine keeps posting as before */
}
/* Diagnostic log (musiclog.h): state changes noted here, the file rewritten whole at MLG_PATH. While streaming at most every 120 s (a yaffs write must not disturb the ring), otherwise every 10 s,
   and only when an event was added. Engine thread only. */
static void eng_log(Engine *s) {
    u32 now = lv_tick_get(), key, n, iv; i32 fd; size_t len;
    key = (u32)s->pl.state | ((u32)s->av.state << 8) | ((u32)s->sh.av_error << 16) | ((u32)s->rc.state << 24);
    if (key != s->lg_st) { s->lg_st = key; MLG_ADD(&s->lg_en, MLG_EN_N, now, LK_STATE, s->pl.state, s->pl.pos_ms / 1000u, s->av.state, s->sh.av_error, s->rc.state); }
    n = s->lg_bt.n + s->lg_en.n; iv = s->pl.state == PL_STREAMING ? 120000u : 10000u;
    if (n == s->lg_seen || now - s->lg_last < iv) return;
    s->lg_sum.up_s = (now - s->lg_t0) / 1000u; s->lg_sum.gap_max = s->sh.gap_max_ms; s->lg_sum.und = s->sh.underruns; s->lg_sum.steps = s->sh.steps;
    s->lg_sum.units = s->dly_per_ms; s->lg_sum.pacer = s->pacer_on; s->lg_sum.ntracks = s->ntracks;
    len = mlg_render(s->lg_buf, sizeof s->lg_buf, &s->lg_sum, &s->lg_bt, &s->lg_en, s->lg_t0);
    s->lg_seen = n; s->lg_last = now;
    fd = f_open(MLG_PATH, "w");
    if (fd < 0) return;
    f_write(fd, s->lg_buf, (u32)len); f_close(fd);
    s->lg_sum.wr_ms = lv_tick_get() - now; if (s->lg_sum.wr_ms > s->lg_sum.wr_max) s->lg_sum.wr_max = s->lg_sum.wr_ms;
}
/* Nothing left to do on its own (resident only): the player and the link idle, no command, key or request queued, no scan, hash, discovery, save
   or log write pending. Anything else keeps quiet_t current, so parking waits EP_PARK_QUIET_MS after the last of it. */
static int eng_quiet(const Engine *s) {
    const BpResident *d = s->bt_discovery;
    if (!lib_idle(s) || !discovery_idle(s) || s->rescan_pending || s->index_scan || s->mh_live) return 0;   /* hash_pending implies mh_live */
    if (s->sh.ui.wr != s->sh.ui.rd || s->sh.native.wr != s->sh.native.rd || s->keys.wr != s->keys.rd) return 0;
    if (s->bt_scan_requested || s->bt_cancel_requested || s->bt_switch_pending || s->save_pending) return 0;
    if (d && (bp_active((BpResident *)d) || bp_load(&d->pending))) return 0;
    return s->lg_bt.n + s->lg_en.n == s->lg_seen;                             /* the log has no events left to write (eng_log, at most every 10 s). The queue file needs
                                                                                 no clause: eng_queue writes it on the first idle step, long before EP_PARK_QUIET_MS */
}
static int eng_park_due(Engine *s) {
    u32 now = lv_tick_get(), open = s->ui_open;
    if (!s->resident || !s->wake) return 0;
    if (open != s->ui_seen) {                                    /* a Music screen attached or closed: renew the UI lease, drop an attach's give taken while awake */
        s->ui_seen = open; s->lease_end = ep_lease_renew(now, s->lease_end, EP_LEASE_UI_MS);
        (void)F(RT_SEM_TAKE, i32, (void *, u32))(s->wake, 0u);   /* timeout 0: a try, never blocks; otherwise the next park would return at once ("PARK 0s woke") */
    }
    if (!ep_lease_on(now, s->lease_end)) s->lease_end = now;     /* an expired lease follows now, so it never turns on again after a 2^31 ms wrap */
    if (!eng_quiet(s) || open) s->quiet_t = now;
    return ep_engine_park(1, open != 0, ep_lease_on(now, s->lease_end), now - s->quiet_t);
}
/* Wait on the engine's semaphore: a Music screen's give (ui_wake) or the heartbeat ends it. Only a screen's wake is logged (a heartbeat log line would
   rewrite the log file once a minute); an at-once failure of the wait switches parking off for this session. */
static void eng_park(Engine *s) {
    void *w = s->wake; u32 t0 = lv_tick_get(), el; i32 st;
    if (!s->park_beats) s->park_t0 = t0;
    st = F(RT_SEM_TAKE, i32, (void *, u32))(w, EP_PARK_BEAT_MS * s->dly_per_ms);
    el = lv_tick_get() - t0;
    if (st == -2 && el >= 1000u) { s->park_beats++; return; }               /* heartbeat: one step, then park again unless something came */
    { u32 secs = (t0 + el - s->park_t0) / 1000u, beats = s->park_beats;   /* log fields are 16-bit: saturate (18 h parked) */
      MLG_ADD(&s->lg_en, MLG_EN_N, t0 + el, LK_PARK, st != 0, 0, secs > 0xffffu ? 0xffffu : secs, beats > 0xffffu ? 0xffffu : beats, 0); }
    s->park_beats = 0;
    if (st != 0) s->wake = 0;
    s->quiet_t = lv_tick_get();                                             /* woken: a fresh quiet period before the next park */
}
static void eng_thread(void *arg) {
    Engine *s = (Engine *)arg;
    s->dly_per_ms = dly_calibrate();
    s->sp_armed = lv_tick_get(); s->lg_t0 = s->lg_last = s->sp_armed; s->quiet_t = s->sp_armed; s->ui_seen = s->ui_open;
    for (;;) {
        u32 ms;
        if (!s->pacer_tried && pump_wanted(s)) { s->pacer_tried = 1; pacer_start(s); }   /* only when playback begins: opening Music never starts it */
        eng_step(s);
#if MUSIC_HASH_PROBE
        if (s->hash_buf) { os_delay(10u * s->dly_per_ms); continue; }
#endif
        if (!s->index_scan && !hash_pending(s)) { eng_space(s); eng_queue(s); if (!s->mh_live) eng_log(s); }   /* lg_buf holds the hash result while mh_live */
        if (eng_park_due(s)) { eng_park(s); continue; }
        ms = ep_engine_period_ms(s->index_scan || hash_pending(s) || s->seek_active || s->pl.state == PL_STREAMING || s->pl.state == PL_CONNECTING || s->close_pending,
                                 s->pl.state == PL_PAUSED, screen_dark());   /* idle with the screen on: 100 ms, so a tap does not wait up to a second; screen off: 1 s */
        os_delay(ms * s->dly_per_ms);
    }
}
/* foreground engine shutdown (the UI that owns it is closing): close the stream and wait (at most 1.5 s) so no stack callback runs into freed code */
static void eng_shutdown(Engine *s) {
    u32 t0;
    if (s->fw_ok && s->av.state != AS_IDLE) {
        post(s, bt_close, 0); t0 = lv_tick_get();
        while ((s->av.state != AS_IDLE && s->av.state != AS_FAILED) && lv_tick_get() - t0 < 1500u) { }
        if (s->sig_h || s->media_h || s->rc_h || s->reap_any) { post(s, bt_kill, 0); t0 = lv_tick_get(); while (lv_tick_get() - t0 < 300u) { } }
    }
    g_slot = 0;
    if (s->fd >= 0) f_close(s->fd);
}

/* ---------- resident start: a second, verified copy of this image runs the engine ---------- */
static int self_read(i32 fd, void *p, u32 n) { u32 got = 0; while (got < n) { i32 r = f_read(fd, (u8 *)p + got, n - got); if (r <= 0) return 0; got += (u32)r; } return 1; }
static int self_same(const char *a, const char *b) { unsigned i; for (i = 0; i < 24u; i++) { if (a[i] != b[i]) return 0; if (!a[i]) return 1; } return 0; }
/* the block of a second copy of this .f3x (from the first /user/hub slot that holds the same build) and the address difference to this copy, or 0 */
static void *self_load(u32 *diff) {
#ifdef F3X_BUILD
    const u8 *me = (const u8 *)&f3x_app; int slot;
    for (slot = 0; slot < F3X_SLOTS; slot++) {
        char path[32], *p; F3xHeader h; u8 chunk[128]; u32 crc = 0, left, run; i32 fd; u8 *img = 0;
        p = put(path, "/user/hub/a"); p = putn(p, (u32)slot, 2); put(p, ".f3x");
        fd = f_open(path, "r"); if (fd < 0) continue;
        if (!self_read(fd, &h, sizeof h) || h.magic != F3X_MAGIC || h.version != 1 || h.fw_id != F3X_FW || h.flags != 0 || h.image_size < 16 || h.image_size > SELF_MAX_IMAGE
            || (h.image_size & 3) || h.reloc_len > SELF_MAX_RELOC || (h.app_off & 3) || h.app_off + sizeof(App) > h.image_size || !self_same(h.name, f3x_app.name)) goto next;
        run = (u32)me - h.app_off;
        if ((run & 7u) || run < MSV_HEAP_LO || run + h.image_size > MSV_HEAP_HI) goto next;
        for (left = F3X_ICON_SIZE; left;) { u32 n = left < sizeof chunk ? left : (u32)sizeof chunk; if (!self_read(fd, chunk, n)) goto next; crc = crc32_update(crc, chunk, n); left -= n; }
        img = (u8 *)app_malloc(h.image_size + h.reloc_len); if (!img || ((u32)img & 7u)) goto next;
        if (!self_read(fd, img, h.image_size + h.reloc_len)) goto next;
        crc = crc32_update(crc, img, h.image_size + h.reloc_len); if (crc != h.crc) goto next;
        if (f3x_relocate(img, h.image_size, img + h.image_size, h.reloc_len, (u32)img - F3X_LINK_BASE)) goto next;
        if (!f3x_same_build((const u8 *)run, img, h.image_size, img + h.image_size, h.reloc_len, (u32)img - run)) goto next;
        f_close(fd); *diff = (u32)img - run; return img;
    next:
        f_close(fd); if (img) app_free(img);
    }
#else
    (void)diff;
#endif
    return 0;
}
typedef void (*eng_init_t)(Engine *, u32);
static Engine *eng_start_resident(void) {
    Engine *e; void *blk; u32 diff = 0;
    e = (Engine *)app_malloc(sizeof(Engine)); if (!e || ((u32)e & 7u) || !msv_ptr_ok((u32)e)) { if (e) app_free(e); return 0; }
    blk = self_load(&diff); if (!blk) { app_free(e); return 0; }
    ((eng_init_t)((u32)eng_init + diff))(e, 1);                 /* in the copy: its g_slot and its callbacks */
    if (!e->fw_ok) { app_free(blk); app_free(e); return 0; }
    put(e->tname, "music_player");
    e->stack_bytes = ep_stack_for(plugin_file_present());       /* the big stack only if the Opus plugin is on the band now; a plugin pushed later needs a band restart (track_note) */
    e->attr.name = e->tname; e->attr.stack_size = e->stack_bytes; e->attr.priority = THREAD_PRIO; e->attr.tz_module = 1;   /* as the stock entries with RTOS-allocated memory */
    e->img = blk;
    e->thread = ((os_thread_new_t)(OS_THREAD_NEW | 1u))((u32)eng_thread + diff, e, &e->attr);
    if (!e->thread) {                                            /* nothing runs in the copy yet: undo */
        *(volatile u32 *)((u32)&g_slot + diff) = 0;
        app_free(blk); app_free(e); return 0;
    }
    if (rt_sem_supported()) {                                    /* parking (EP_PARK_*), after the thread so a failed start leaks no semaphore; both threads read the
                                                                    handles each loop and keep their timed sleeps while they are 0 (or without the veneers) */
        void *w = F(RT_SEM_NEW, void *, (u32, u32, const void *))(1u, 0u, 0), *pw = F(RT_SEM_NEW, void *, (u32, u32, const void *))(1u, 0u, 0);
        __sync_synchronize(); e->pwake = pw; e->wake = w;
    }
    *(volatile u32 *)MSV_SLOT_ADDR = (u32)e;                     /* published last */
    return e;
}

/* ---------- UI ---------- */
#define EQ_W 240
#define EQ_IH 260                 /* the curve images are 10 px taller than the graph at each end, so the end points are not cut */
#define EQ_IMG (16 + (EQ_W / 4) * EQ_IH)     /* a 240 x 192 two-bit indexed image: palette + pixels */
typedef struct {
    lv_obj_t *root, *now, *browser, *title, *artist, *time, *toast, *toast_text, *toast_scrim, *scroll, *connect_btn, *play_icon, *pause_icon, *mode_icon[3], *list, *row[MP_ROWS], *pg_prev, *pg_next, *pg_back, *pg_play;
    lv_obj_t *heading, *mini_panel, *mini_title, *mini_artist, *mini_play, *mini_pause, *playlist_controls, *pl_play, *pl_pause, *progress;
    Icon artwork[19];
    lv_obj_t *vol_pop, *vol_fill, *vol_clip, *vol_cap;
    lv_obj_t *bt_pop, *bt_list, *bt_status, *bt_rows[8];
    int bt_open, bt_selected, bt_select_wait, bt_conn_row; u32 bt_conn_key;   /* the listed row of the connected headphones (-1 none) and a key that changes with the connection */
    unsigned bt_seen, bt_phase, bt_generation; u32 bt_select_started; u8 bt_indices[8]; char bt_names[8][40];
    u32 bt_stale_gen; u8 bt_stale, bt_saved_row, bt_saved_found, bt_flash_on; u32 bt_flash_ms; char bt_saved_name[SAVED_NAME_MAX];   /* the saved headphones are row 0 (bt_indices BT_SAVED_ROW); found = this scan has seen them; flash = the pulse that says so */
    lv_obj_t *eq_pop, *eq_img[3]; Icon eq_icon[3]; u8 *eq_buf; lv_obj_t *eq_value[EQ_BANDS], *eq_lab[EQ_BANDS], *eq_touch, *eq_knob, *eq_track, *eq_thumb; int eq_open, eq_drag_band, eq_drag_gain, eq_shown_on, eq_off, eq_drawn_off, eq_mode, eq_px0, eq_py0, eq_pyl, eq_off0; int8_t eq_shown[EQ_BANDS];
    u32 vol_until, toast_until, seek_started, seek_last; int seek_dir; int vol_open, browse_open, toast_open; unsigned toast_conn; i32 drag_anchor, drag_sent, drag_pct;
    lv_timer_t *timer; char c[8][TXT_MAX], last_error[64];
    unsigned shown_track, shown_mode, shown_play, shown_conn, shown_gen, shown_vol, shown_progress, nrows, page, shown_page;
    unsigned view, item_count, artist_track, playlist_index, catalog_error; u8 item_ids[MP_SLOTS];
    char item_names[MP_SLOTS][SBF_ARTIST_MAX+1];
    unsigned scan_quiet; int looking;   /* mp_looking: the track list is empty but its full scan has not ended */
    Engine *e; MsvShared *sh; int own, held; const char *why; u32 opened_ms;   /* held: counted in e->ui_open (ui_hold) */
#if MUSIC_HASH_PROBE
    lv_obj_t *hash_panel, *hash_line[7]; char hash_text[7][TXT_MAX];
    u8 hash_open, hash_request;
#endif
} Ui;

static const char *status_text(const Ui *u) {
    const MsvShared *s = u->sh;
    if (!s) return u->why ? u->why : "player unavailable";
    if (!(s->flags & MF_FW_OK)) return "unsupported firmware";
    if (!s->ntracks) { if (u->looking) return ""; if (s->flags & MF_NO_TRACKS) return "no music files"; }   /* ntracks too: the flag follows a finished scan one status later */
    if (s->flags & MF_NO_ADDR) return "Tap Bluetooth to connect";   /* no saved headphones yet (addr.txt missing) */
    if (s->av_error >= NOTE_NO_PLUGIN && (s->av_state == AS_IDLE || s->av_state == AS_FAILED)) {
        switch (s->av_error) {
        case NOTE_NO_PLUGIN: return "Opus plugin not on band";
        case NOTE_BAD_PLUGIN: return "Opus plugin damaged";
        case NOTE_PLUGIN_VER: return "Opus plugin: wrong version";
        case NOTE_NO_MEM: return "Opus: out of memory";
        case NOTE_DECODE: return "Opus decode error";
        case NOTE_BAD_FILE: return "Opus file damaged";
        case NOTE_NO48: return "Headphones need 48 kHz";
        case NOTE_FG: return "Opus: background only";
        case NOTE_MAP: return "close the Map first";
        case NOTE_STACK: return "restart band for Opus";
        case NOTE_EMPTY: return "no track could play";
        case NOTE_PLAYLIST: return "playlist missing or changed";
        case NOTE_NO_LINK: return "No headphone connected";
        default: break;
        }
    }
    switch (s->av_state) {
    case AS_FAILED:
        switch (s->av_error) {
        case AE_SIG_FAILED: return "No link to headphones";
        case AE_NO_SINK: return "Headphones busy";
        case AE_CAPS: return "Headphones refuse SBC";
        case AE_REJECTED: return "Headphones rejected";
        case AE_TIMEOUT: return "timed out";
        case AE_LINK_LOST: return "link lost";
        case AE_MEDIA_FAILED: return "audio channel failed";
        case AE_RATE: return "Headphones need 48 kHz";
        default: return "stream error";
        }
    default: return "";
    }
}
#define MUSIC_CYAN 0x05dfu
#define ROW_H 72
#define BT_BTN 0x4a69u   /* Bluetooth popup buttons and rows: clearly lighter than the 0x2104 card */
#define ROW_GAP 6
/* LVGL clips overflowing labels and scrolls them back and forth; fitting text stays still. */
#define lv_label_set_long_mode(o, m) F(0x2c28eb48, void, (lv_obj_t *, u32))(o, m)
#define MUSIC_LABEL_SCROLL 2u
#define style_prop(o, part, prop) F(0x2c27a5ec, u32, (lv_obj_t *, u32, u32))(o, part, prop)
#define set_style_prop(o, prop, val) F(0x2c27ab0a, void, (lv_obj_t *, u32, u32, u32))(o, prop, val, 0)
#define obj_disp(o) F(0x2c27af54, void *, (lv_obj_t *))(o)
#define disp_dpi(d) F(0x2c289440, u32, (void *))(d)
/* The firmware's scroll animation already pauses 300 ms at each end. Keep its original
   callbacks so LVGL can find and remove animations when labels change or are deleted. */
static void music_scroll_label(lv_obj_t *label) {
    u32 speed = style_prop(label, 0, 101);
    if (!speed) speed = disp_dpi(obj_disp(label)) / 4u;
    speed /= 2u;
    set_style_prop(label, 101, speed ? speed : 1u);
    lv_label_set_long_mode(label, MUSIC_LABEL_SCROLL);
}
static void on_row(lv_event_t *e);
static lv_obj_t *music_image(lv_obj_t *parent, Icon *art, i32 x, i32 y);
/* the window of the track list: [previous-page row] rows of this page [next-page row]; row r is track page * MP_ROWS + r (title[1 + r], musicpage.h) */
static lv_obj_t *pager_row(Ui *u, i32 y, const char *label, unsigned from, unsigned to) {
    char t[40], *e; lv_obj_t *r = mk_box(u->list, 0, y, 256, 60, 18, C_CARD), *l;
    e = put(t, label); e = putn(e, from, 1); e = put(e, "-"); e = putn(e, to, 1); (void)e;
    lv_obj_add_event_cb(r, on_row, 0, u);
    l = mk_text(r, 8, 18, 240, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_CENTER, t); lv_obj_clear_flag(l, FL_CLICKABLE);
    return r;
}
enum { UV_MENU, UV_ALL, UV_ARTISTS, UV_ARTIST, UV_PLAYLISTS, UV_PLAYLIST };
static void ui_collect(Ui *u) {
    unsigned i, j; SbfInfo info, selected; u8 *data; MlList lists[ML_MAX_LISTS]; unsigned count=0;
    u->item_count=0; u->catalog_error=0;
    if (!u->sh || !u->e || u->e->library_updating) return;
    if (u->view==UV_MENU) {
        put(u->item_names[0], "All songs"); put(u->item_names[1], "Artists"); put(u->item_names[2], "Playlists"); u->item_count=3; return;
    }
    if (u->view==UV_PLAYLISTS || u->view==UV_PLAYLIST) {
        if (hg_map_is_live(u->sh)) return;
        data=read_catalog(lists,&count); if (!data) { u->catalog_error=1; return; }
        if (u->view==UV_PLAYLISTS) {
            for (i=0;i<count;i++) { memcpy(u->item_names[i],lists[i].name,ML_NAME_BYTES); u->item_names[i][ML_NAME_BYTES]=0; u->item_ids[i]=(u8)i; }
            u->item_count=count;
        } else if (u->playlist_index<count) {
            for (i=0;i<lists[u->playlist_index].count;i++) {
                const u8 *p=lists[u->playlist_index].entries+i*ML_ENTRY_BYTES;
                for (j=0;j<u->e->ntracks && u->e->slot_of[j]!=p[0];j++) {}
                if (j<u->e->ntracks && read_header(u->e,j,&info)) {
                    put(u->item_names[u->item_count],info.title); u->item_ids[u->item_count++]=(u8)j;
                }
            }
        }
        app_free(data); return;
    }
    if (u->view==UV_ARTIST && !read_header(u->e,u->artist_track,&selected)) return;
    for (i=0;i<u->e->ntracks;i++) {
        const char *name;
        if (!read_header(u->e,i,&info)) continue;
        if (u->view==UV_ARTIST && memcmp(info.artist,selected.artist,SBF_ARTIST_MAX+1u)) continue;
        name=u->view==UV_ARTISTS ? (info.artist[0] ? info.artist : "Unknown artist") : info.title;
        if (u->view==UV_ARTISTS) { for (j=0;j<u->item_count;j++) if (m_streq(u->item_names[j],name)) break; if (j<u->item_count) continue; }
        put(u->item_names[u->item_count],name); u->item_ids[u->item_count++]=(u8)i;
    }
}
static void ui_rows(Ui *u) {
    unsigned i, n, pages, generation = u->sh ? u->sh->gen : 0; i32 y=0; lv_obj_t *l; const char *heading;
    ui_collect(u); u->page=mp_page_clamp(u->item_count,u->page); n=mp_rows_in(u->item_count,u->page); pages=mp_pages(u->item_count);
    heading=u->view==UV_MENU?"Music":u->view==UV_ALL?"All songs":u->view==UV_ARTISTS?"Artists":u->view==UV_ARTIST?"Artist":u->view==UV_PLAYLISTS?"Playlists":"Playlist";
    lv_label_set_text(u->heading, heading);
    lv_obj_clean(u->list); fill8(u->row,0,sizeof u->row); u->pg_prev=u->pg_next=0;
    if (u->view==UV_PLAYLIST && u->item_count) { lv_obj_clear_flag(u->pg_play,FL_HIDDEN); lv_obj_add_flag(u->mini_panel,FL_HIDDEN); lv_obj_clear_flag(u->playlist_controls,FL_HIDDEN); }
    else { lv_obj_add_flag(u->pg_play,FL_HIDDEN); lv_obj_clear_flag(u->mini_panel,FL_HIDDEN); lv_obj_add_flag(u->playlist_controls,FL_HIDDEN); }
    lv_obj_set_size(u->scroll,256,u->view==UV_PLAYLIST && u->item_count?220:278);
    if (!u->item_count) { l=mk_text(u->list,8,14,224,ROBOTO_MEDIUM(10),C_MUTED,ALIGN_LEFT,u->sh && hg_map_is_live(u->sh)?"Close Map to browse":u->catalog_error?"Playlists unavailable":"Nothing here yet"); lv_obj_clear_flag(l,FL_CLICKABLE); y+=52; }
    if (u->page>0) { u->pg_prev=pager_row(u,y,"Earlier ",(u->page-1)*MP_ROWS+1,u->page*MP_ROWS); y+=66; }
    for (i=0;i<n;i++,y+=ROW_H+ROW_GAP) {
        unsigned at=u->page*MP_ROWS+i; SbfInfo info; int songs=u->view==UV_ALL || u->view==UV_ARTIST || u->view==UV_PLAYLIST;
        u->row[i]=mk_box(u->list,0,y,256,ROW_H,18,C_CARD); lv_obj_add_event_cb(u->row[i],on_row,0,u);
        if (u->view==UV_MENU) music_image(u->row[i],&u->artwork[12+at],12,20);
        l=mk_text(u->row[i],u->view==UV_MENU?52:12,songs?10:22,u->view==UV_MENU?158:196,FT_SMALL,C_WHITE,ALIGN_LEFT,u->item_names[at]); lv_obj_clear_flag(l,FL_CLICKABLE);
        if (u->view!=UV_MENU) music_scroll_label(l);
        if (songs && read_header(u->e,u->item_ids[at],&info)) { l=mk_text(u->row[i],12,38,218,ROBOTO_MEDIUM(10),C_MUTED,ALIGN_LEFT,info.artist); lv_obj_clear_flag(l,FL_CLICKABLE); music_scroll_label(l); }
        if (!songs) { l=mk_text(u->row[i],225,22,22,FT_SMALL,C_MUTED,ALIGN_CENTER,">"); lv_obj_clear_flag(l,FL_CLICKABLE); }
    }
    if (u->page+1<pages) { u->pg_next=pager_row(u,y,"More ",(u->page+1)*MP_ROWS+1,mp_rows_in(u->item_count,u->page+1)+(u->page+1)*MP_ROWS); y+=66; }
    lv_obj_set_size(u->list,256,y?y:1); lv_obj_scroll_to_y(u->scroll,0,0); u->nrows=n; u->shown_track=~0u; u->shown_gen=generation;
}
/* The popup shows the level as a vertical bar (like the band's own volume control) with a note icon, no text; passthrough (no absolute level) shows an empty bar. A tap on the upper half of the bar is one step up, on the lower half one step down. */
#define VOL_TRACK_H 280
static void ui_volume(Ui *u, const MsvShared *s) {
    unsigned can = s && (s->flags & MF_VOL_STEP) ? 1u : 0u, pct = s ? s->vol_pct : MSV_VOL_UNKNOWN, key = can << 8 | pct; i32 h, k;
    if (u->shown_vol == key) return;
    u->shown_vol = key;
    h = can && pct <= 100u ? (i32)(pct * VOL_TRACK_H / 100u) : 0;
    /* The fill is flat on top with the bar's round bottom: an antialiased 96x48 cap image (generate_music_icons.py, 'volcap') shown through a clip box
       (children are clipped to their parent's rectangle) for the lowest 48 px, a plain body above. */
    k = h < 48 ? h : 48;
    if (k < 1) lv_obj_add_flag(u->vol_clip, FL_HIDDEN);
    else { lv_obj_clear_flag(u->vol_clip, FL_HIDDEN); lv_obj_set_size(u->vol_clip, 96, k); lv_obj_set_pos(u->vol_clip, 0, VOL_TRACK_H - k);
           lv_obj_set_pos(u->vol_cap, 0, k - 48); }
    if (h <= 48) lv_obj_add_flag(u->vol_fill, FL_HIDDEN);
    else { lv_obj_clear_flag(u->vol_fill, FL_HIDDEN); lv_obj_set_size(u->vol_fill, 96, h - 48); lv_obj_set_pos(u->vol_fill, 0, VOL_TRACK_H - h); }
}
/* One brief message per change. Play/pause states are deliberately not messages. */
static void ui_feedback(Ui *u, const MsvShared *s) {
    const char *error = status_text(u), *message = 0;
    unsigned conn = !s ? 0u : s->av_state >= AS_SIG_OPENING && s->av_state <= AS_MEDIA_OPENING ? 1u :
                    s->av_state >= AS_READY && s->av_state < AS_CLOSING ? 2u : 0u;
    if (!m_streq(error, u->last_error)) {
        put(u->last_error, error);
        if (*error) message = error;
    }
    if (!*error && !message && conn != u->toast_conn) {
        if (conn == 1u) message = "Connecting headphones";
        else if (conn == 2u && u->toast_conn != ~0u) message = "Headphones connected";
        else if (conn == 0u && u->toast_conn == 2u) message = "Headphones disconnected";
    }
    u->toast_conn = conn;
    if (message) {
        lv_label_set_text(u->toast_text, message);
        lv_obj_clear_flag(u->toast_scrim, FL_HIDDEN); lv_obj_clear_flag(u->toast, FL_HIDDEN);
        u->toast_until = lv_tick_get() + 3000u; u->toast_open = 1;
    } else if (u->toast_open && (i32)(lv_tick_get() - u->toast_until) >= 0) {
        lv_obj_add_flag(u->toast, FL_HIDDEN); lv_obj_add_flag(u->toast_scrim, FL_HIDDEN); u->toast_open = 0;
    }
}
#if MUSIC_HASH_PROBE
static void ui_hash(Ui *u) {
    Engine *s = u->e; unsigned i, j; char line[TXT_MAX], *q; static const char hex[] = "0123456789abcdef";
    if (!u->hash_open || !s) return;
    if (s->hash_seq != u->hash_request) { set_txt(u->hash_line[0], u->hash_text[0], "Waiting for worker"); return; }
    set_txt(u->hash_line[0], u->hash_text[0], s->hash_status == MV_DONE ? "Diagnostic SHA-256" :
        s->hash_status == MV_READING ? "Hashing stored bytes" : s->hash_status == MV_CANCELLED ? "Cancelled" :
        s->hash_status == MV_FAILED ? "Failed / not idle" : "Starting");
    q = put(line, "Slot "); putn(q, s->hash_slot, 1); set_txt(u->hash_line[1], u->hash_text[1], line);
    q = put(line, "Bytes "); q = putn(q, s->hash_bytes, 1); q = put(q, "/"); putn(q, s->hash_size, 1);
    set_txt(u->hash_line[2], u->hash_text[2], line);
    for (i=0; i<4u; i++) {
        if (s->hash_status == MV_DONE) {
            for (j=0; j<8u; j++) { u8 b = s->hash_job.digest[i*8u+j]; line[j*2u] = hex[b>>4]; line[j*2u+1u] = hex[b&15u]; }
            line[16]=0;
        } else line[0]=0;
        set_txt(u->hash_line[3+i], u->hash_text[3+i], line);
    }
    /* The time is displayed in the first line when completed, in milliseconds. */
    if (s->hash_status == MV_DONE) { q = put(line, "SHA-256 in "); q = putn(q, s->hash_ms, 1); put(q, " ms"); set_txt(u->hash_line[0],u->hash_text[0],line); }
}
#endif
static void ui_eq(Ui *u);
static void ui_refresh(Ui *u) {
    const MsvShared *s = u->sh; unsigned i, track; char t[40];
    if (s) u->looking = mp_looking(&u->scan_quiet, s->ntracks, u->e->rescan_pending || s->ui.rd != s->ui.wr);
    ui_feedback(u, s);
    ui_volume(u, s);
    if (u->eq_open) ui_eq(u);
    if (!s) return;
#if MUSIC_HASH_PROBE
    ui_hash(u);
#endif
    if (s->gen != u->shown_gen) { if (u->view == UV_ARTIST) { u->view = UV_ARTISTS; u->page = 0; } ui_rows(u); }
    track = s->track;
    if (s->ntracks) {
        set_txt(u->title, u->c[0], s->title[0]); set_txt(u->artist, u->c[1], s->artist[0]);
        set_txt(u->mini_title, u->c[6], s->title[0]); set_txt(u->mini_artist, u->c[7], s->artist[0]);
    } else { const char *none = u->looking ? "Loading songs" : "No songs"; set_txt(u->title,u->c[0],none); set_txt(u->artist,u->c[1],""); set_txt(u->mini_title,u->c[6],none); set_txt(u->mini_artist,u->c[7],""); }
    { char *end=fmt_dur(t,s->pos_ms/1000u); end=put(end," / "); fmt_dur(end,s->dur_ms/1000u); }
    set_txt(u->time, u->c[2], t);
    { u32 d=s->dur_ms/1000u, p=s->pos_ms/1000u, w=d?(p>=d?160u:(p*160u)/d):0u;
      if (u->shown_progress!=w) { u->shown_progress=w; if (w) { lv_obj_set_size(u->progress,w,6); lv_obj_clear_flag(u->progress,FL_HIDDEN); } else lv_obj_add_flag(u->progress,FL_HIDDEN); } }
    if (u->shown_track != track) { u->shown_track = track; for (i = 0; i < u->nrows; i++) set_bg_color(u->row[i], (u->view == UV_ALL || u->view == UV_ARTIST || u->view == UV_PLAYLIST) && u->item_ids[u->page * MP_ROWS + i] == track ? C_LINE : C_CARD); }
    if (u->shown_mode != mp_mode_of(s->mode)) { u->shown_mode = mp_mode_of(s->mode); for (i = 0; i < 3; i++) { if (u->shown_mode == i) lv_obj_clear_flag(u->mode_icon[i], FL_HIDDEN); else lv_obj_add_flag(u->mode_icon[i], FL_HIDDEN); } }
    i = s->pl_state == PL_STREAMING || (s->pl_state == PL_CONNECTING && (s->flags & MF_WANT_PLAY));
    if (u->shown_play != i) { u->shown_play = i; if (i) {
        lv_obj_add_flag(u->play_icon, FL_HIDDEN); lv_obj_clear_flag(u->pause_icon, FL_HIDDEN); lv_obj_add_flag(u->mini_play,FL_HIDDEN); lv_obj_clear_flag(u->mini_pause,FL_HIDDEN); lv_obj_add_flag(u->pl_play,FL_HIDDEN); lv_obj_clear_flag(u->pl_pause,FL_HIDDEN);
    } else { lv_obj_clear_flag(u->play_icon, FL_HIDDEN); lv_obj_add_flag(u->pause_icon, FL_HIDDEN); lv_obj_clear_flag(u->mini_play,FL_HIDDEN); lv_obj_add_flag(u->mini_pause,FL_HIDDEN); lv_obj_clear_flag(u->pl_play,FL_HIDDEN); lv_obj_add_flag(u->pl_pause,FL_HIDDEN); } }
    i = s->av_state >= AS_READY && s->av_state < AS_CLOSING;
    if (u->shown_conn != i) { u->shown_conn = i; set_bg_color(u->connect_btn, i ? 0x08eau : C_CARD); }
}
/* A tap jumps ten seconds. After a half-second hold, seek in quarter-second
   batches, ramping from 10 to 60 seconds per second over three seconds. */
static void ui_seek_tick(Ui *u) {
    u32 now, held, dt, speed;
    if (!u->seek_dir || !u->sh) return;
    now = lv_tick_get(); held = now - u->seek_started;
    if (held < 750u || now - u->seek_last < 250u) return;
    if (u->seek_last == u->seek_started) u->seek_last = u->seek_started + 500u;
    dt = now - u->seek_last; if (dt > 400u) dt = 400u;
    speed = held >= 3500u ? 60u : 10u + (held - 500u) * 50u / 3000u;
    if (msvq_push(&u->sh->ui, u->seek_dir > 0 ? MO_SEEK_FORWARD : MO_SEEK_BACK, dt * speed / 100u)) u->seek_last = now;
}
static void ui_bt_refresh(Ui *u);
static void ui_bt_flash(Ui *u);
static void ui_tick(lv_timer_t *tm) {
    Ui *u = (Ui *)timer_user_data(tm);
    if (u->own && u->e) eng_step(u->e);
    ui_seek_tick(u);
    if(u->bt_open) { ui_bt_refresh(u); ui_bt_flash(u); }
    if (u->vol_open && !u->eq_open && (i32)(lv_tick_get() - u->vol_until) >= 0) { u->vol_open = 0; lv_obj_add_flag(u->vol_pop, FL_HIDDEN); }
    ui_refresh(u);
}
static void ui_send(lv_event_t *e, unsigned op) {
    Ui *u; unsigned arg = 0;
    if (lv_event_get_code(e) != EV_CLICKED) return;
    u = (Ui *)lv_event_get_user_data(e);
    if (!u->sh || lv_tick_get() - u->opened_ms < GUARD_MS) return;
    msvq_push(&u->sh->ui, op, arg);
}
static void on_play(lv_event_t *e) { ui_send(e, MO_PLAY_PAUSE); }
static void on_next(lv_event_t *e) { ui_send(e, MO_NEXT); }
static void on_prev(lv_event_t *e) { ui_send(e, MO_PREV); }
static void ui_bt_results(Ui *u, const char *status, const char *const *names, unsigned count);
static void on_bt_row(lv_event_t *e) {
    Ui *u=(Ui *)lv_event_get_user_data(e); unsigned i;
    if (lv_event_get_code(e)!=EV_CLICKED || u->bt_select_wait) return;
    for(i=0;i<8u;i++) if(lv_event_get_target(e)==u->bt_rows[i]) {
        BpResident *r=u->e?__atomic_load_n(&u->e->bt_discovery,__ATOMIC_ACQUIRE):0;
        if(!(i==0 && u->bt_saved_row) && (!r || (bp_load(&r->phase)!=BP_DONE && bp_load(&r->phase)!=BP_SCANNING))) { lv_label_set_text(u->bt_status,"Wait for scan to finish"); break; }
        __atomic_store_n(&u->e->bt_select_generation,u->bt_generation,__ATOMIC_RELEASE);
        __atomic_store_n(&u->e->bt_select_result,0u,__ATOMIC_RELEASE);
        if(msvq_push(&u->sh->ui,MO_BT_SELECT,(i==0 && u->bt_saved_row)?BT_SAVED_ROW:u->bt_indices[i])) { u->bt_select_wait=1; u->bt_select_started=lv_tick_get(); lv_label_set_text(u->bt_status,"Connecting..."); }
        else lv_label_set_text(u->bt_status,"Busy, try again");
        break;
    }
}
/* the resident scan log still holds the last scan's results until a new scan resets it: mark that generation stale, so its sightings neither flash the saved row nor count as in range */
static void ui_bt_mark_stale(Ui *u) {
    BpResident *r=u->e?__atomic_load_n(&u->e->bt_discovery,__ATOMIC_ACQUIRE):0;
    u->bt_stale=0; if(r && bp_load(&r->phase)!=BP_SCANNING) { u->bt_stale_gen=mdb_generation(r); u->bt_stale=1; }
}
static void ui_bt_refresh(Ui *u) {
    BpResident *r; const char *names[8]; unsigned i,j,k,n=0,count,phase,generation,off=(u->e && u->e->has_saved)?1u:0u,found=0; u8 indices[8]; char *p;
    if(u->bt_select_wait && u->e) {
        unsigned result=__atomic_load_n(&u->e->bt_select_result,__ATOMIC_ACQUIRE);
        if(result==1u) { u->bt_select_wait=0; u->bt_open=0; lv_obj_add_flag(u->bt_pop,FL_HIDDEN); return; }
        if(result==2u) { u->bt_select_wait=0; lv_label_set_text(u->bt_status,"Unavailable, try again"); return; }
        else if(result==3u) { u->bt_select_wait=0; lv_label_set_text(u->bt_status,"Add music before connecting"); return; }
        else if(lv_tick_get()-u->bt_select_started>BP_TIMEOUT_MS) { if(u->bt_phase!=0xfffffff0u) { lv_label_set_text(u->bt_status,"Player delayed; restart"); u->bt_phase=0xfffffff0u; } return; }
        else return;
    }
    if(!u->e || !(r=__atomic_load_n(&u->e->bt_discovery,__ATOMIC_ACQUIRE))) {
        unsigned attempted=u->e?__atomic_load_n(&u->e->bt_attempted,__ATOMIC_ACQUIRE):0;
        const char *msg=u->own?"Discovery unavailable":attempted==2u?"Busy, reopen to retry":attempted?"Restart needed":(u->sh->pl_state!=PL_IDLE && u->sh->pl_state!=PL_ERROR)?"Disconnect, then reopen":"Starting discovery...";
        unsigned state=u->own?1u:attempted==2u?5u:attempted?2u:(u->sh->pl_state!=PL_IDLE && u->sh->pl_state!=PL_ERROR)?3u:4u;
        if(u->bt_seen!=~0u || u->bt_phase!=state) { ui_bt_results(u,msg,0,0); u->bt_seen=~0u; u->bt_phase=state; }
        return;
    }
    generation=mdb_generation(r); count=mdb_count(r); if(count>BP_EVENTS) count=BP_EVENTS; phase=bp_load(&r->phase);
    if((phase==BP_SCANNING || phase==BP_CANCELLING) && lv_tick_get()-bp_load(&r->t0)>BP_TIMEOUT_MS) { if(u->bt_phase!=0xfffffff1u) { lv_label_set_text(u->bt_status,"Scan timed out; restart"); u->bt_phase=0xfffffff1u; } return; }
    if(bp_load(&r->pending) && lv_tick_get()-bp_load(&r->pending_since)>BP_TIMEOUT_MS) { if(u->bt_phase!=0xfffffff2u) { lv_label_set_text(u->bt_status,"Request timed out; restart"); u->bt_phase=0xfffffff2u; } return; }
    { const Engine *c=u->e; const MsvShared *m=u->sh; u32 key=0; unsigned b;
      if(c && m && m->av_state>=AS_READY && m->av_state<AS_CLOSING && c->has_addr) { key=1; for(b=0;b<6;b++) key=key*31u+c->bd[b]; }
      if(u->bt_seen==count && u->bt_phase==phase && u->bt_generation==generation && u->bt_conn_key==key) return;
      u->bt_conn_key=key; }

    { BpEvent events[8], event;
      for(i=0;i<count;i++) {
        if(!mdb_event(r,i,&event,generation)) return;
        if(event.kind!=BP_FOUND) continue;
        if(off && !memcmp(event.addr,u->e->saved_addr,6)) { if(!(u->bt_stale && generation==u->bt_stale_gen)) found=1; continue; }   /* the saved headphones are row 0, not a second row */
        for(j=0;j<n;j++) if(!memcmp(events[j].addr,event.addr,6)) break;
        if(j<n) { if(event.name_len && (!events[j].name_len || (event.name_type==9 && events[j].name_type!=9))) { events[j]=event; indices[j]=(u8)i; } continue; }
        if(n<8u-off) { events[n]=event; indices[n++]=(u8)i; }
      }
      for(i=0;i<n;i++) {
        const BpEvent *e=&events[i]; p=u->bt_names[i];
        if(e->name_len) music_bt_name(p,sizeof u->bt_names[i],e->name,e->name_len);
        else { static const char hex[]="0123456789ABCDEF"; p=put(p,"Device "); for(k=0;k<6;k++) { u8 b=e->addr[5-k]; if(k) *p++=':'; *p++=hex[b>>4]; *p++=hex[b&15]; } *p=0; }
        names[i]=u->bt_names[i];
      }
      u->bt_conn_row=-1;
      if(u->bt_conn_key) for(i=0;i<n;i++) if(!memcmp(events[i].addr,u->e->bd,6)) u->bt_conn_row=(int)i;
    }
    if(generation!=mdb_generation(r)) return;
    u->bt_generation=generation; u->bt_seen=count; u->bt_phase=phase;
    if(found && !u->bt_saved_found) { u->bt_flash_on=1; u->bt_flash_ms=lv_tick_get(); }   /* in range: pulse the saved row once */
    u->bt_saved_found=(u8)found;
    for(i=0;i<n;i++) u->bt_indices[i]=indices[i];
    ui_bt_results(u,phase==BP_DONE?(n?"Select a device":"No devices found"):phase==BP_FAILED?"Discovery failed":"Searching...",names,n);
}
#define BT_FLASH_MS 1400u    /* the found-in-range pulse of the saved row: two smooth fades, BT_FLASH_PERIOD each */
#define BT_FLASH_PERIOD 700u
#define BT_FLASH_PEAK 90u    /* of 255: a soft glow, not a block */
static void ui_bt_flash(Ui *u) {
    lv_obj_t *row; u32 t,ph,tri;
    if(!u->bt_flash_on) return;
    row=u->bt_saved_row?u->bt_rows[0]:0; t=lv_tick_get()-u->bt_flash_ms;
    if(!row || t>=BT_FLASH_MS) { u->bt_flash_on=0; if(row) set_bg_opa(row,0); return; }
    ph=t%BT_FLASH_PERIOD; tri=ph<BT_FLASH_PERIOD/2u?ph:BT_FLASH_PERIOD-ph;
    set_bg_color(row,MUSIC_CYAN); set_bg_opa(row,tri*2u*BT_FLASH_PEAK/BT_FLASH_PERIOD);
}
/* Called by the integration once it has a stable snapshot of device names. The saved headphones (the last connected, from ADDR_FILE) are always row 0: gray side bars until
   connected, blue when it is the connected device; the scan's devices follow. */
static void ui_bt_results(Ui *u, const char *status, const char *const *names, unsigned count) {
    const char *shown[8]; unsigned i,off=0; lv_obj_t *l; int conn=-1; const Engine *c=u->e;
    u->bt_saved_row=0;
    if(c && c->has_saved) {
        off=1; u->bt_saved_row=1;
        for(i=0;i<SAVED_NAME_MAX;i++) u->bt_saved_name[i]=c->saved_name[i];
        u->bt_saved_name[SAVED_NAME_MAX-1]=0; if(!u->bt_saved_name[0]) { static const char last[]="Last device"; for(i=0;i<sizeof last;i++) u->bt_saved_name[i]=last[i]; }
        shown[0]=u->bt_saved_name;
        if(u->sh && u->sh->av_state>=AS_READY && u->sh->av_state<AS_CLOSING && c->has_addr && !memcmp(c->bd,c->saved_addr,6)) conn=0;
    }
    if(count>8u-off) count=8u-off;
    for(i=count;i>0;i--) u->bt_indices[i-1u+off]=u->bt_indices[i-1u];
    if(off) u->bt_indices[0]=BT_SAVED_ROW;
    for(i=0;i<count;i++) shown[i+off]=names[i];
    if(conn<0 && count && u->bt_conn_row>=0) conn=u->bt_conn_row+(int)off;
    count+=off;
    lv_label_set_text(u->bt_status,status);
    lv_obj_clean(u->bt_list); fill8(u->bt_rows,0,sizeof u->bt_rows);
    for(i=0;i<count;i++) {
        u->bt_rows[i]=mk_box(u->bt_list,0,(i32)i*48,224,48,0,C_BLACK); set_bg_opa(u->bt_rows[i],0);   /* no visible box: the whole row is the touch target */
        lv_obj_add_event_cb(u->bt_rows[i],on_bt_row,0,u);
        l=mk_text(u->bt_rows[i],10,12,204,FT_SMALL,C_WHITE,ALIGN_LEFT,shown[i]); lv_obj_clear_flag(l,FL_CLICKABLE);
        { lv_obj_t *d=mk_box(u->bt_rows[i],0,47,224,1,0,C_LINE); lv_obj_clear_flag(d,FL_CLICKABLE); }   /* horizontal divider */
        if((int)i==conn || (off && i==0)) { lv_obj_t *b; u16 col=(int)i==conn?MUSIC_CYAN:C_MUTED; b=mk_box(u->bt_rows[i],0,4,3,40,0,col); lv_obj_clear_flag(b,FL_CLICKABLE); b=mk_box(u->bt_rows[i],221,4,3,40,0,col); lv_obj_clear_flag(b,FL_CLICKABLE); }   /* a 3 px bar on each side: blue = connected, gray = the saved device, not connected */
        music_scroll_label(l);   /* a name wider than the row scrolls slowly, like the song titles */
    }
}
static void on_bt_close(lv_event_t *e) {
    Ui *u=(Ui *)lv_event_get_user_data(e);
    if(lv_event_get_code(e)!=EV_CLICKED) return;
    if(u->sh) msvq_push(&u->sh->ui,MO_BT_CANCEL,0);
    u->bt_open=0; lv_obj_add_flag(u->bt_pop,FL_HIDDEN);
}
static void on_connect(lv_event_t *e) {
    Ui *u=(Ui *)lv_event_get_user_data(e);
    if(lv_event_get_code(e)!=EV_CLICKED || !u->sh || lv_tick_get()-u->opened_ms<GUARD_MS) return;
    u->bt_open=1; u->bt_selected=-1; ui_bt_mark_stale(u); u->bt_saved_found=0; u->bt_flash_on=0; u->bt_seen=~0u-1u; if(!msvq_push(&u->sh->ui,MO_BT_DISCOVER,0)) { ui_bt_results(u,"Busy, try again",0,0); } else ui_bt_refresh(u); lv_obj_clear_flag(u->bt_pop,FL_HIDDEN);
}
static void on_bt_scan(lv_event_t *e) { Ui *u=(Ui *)lv_event_get_user_data(e); if(lv_event_get_code(e)==EV_CLICKED && u->sh && !u->bt_select_wait) { msvq_push(&u->sh->ui,MO_BT_RESCAN,0); ui_bt_mark_stale(u); u->bt_seen=~0u; u->bt_saved_found=0; lv_label_set_text(u->bt_status,"Preparing scan..."); } }
static void on_bt_disconnect(lv_event_t *e) { Ui *u=(Ui *)lv_event_get_user_data(e); if(lv_event_get_code(e)!=EV_CLICKED || !u->sh) return; if(msvq_push(&u->sh->ui,MO_BT_DISCONNECT,0)) { u->bt_open=0; lv_obj_add_flag(u->bt_pop,FL_HIDDEN); } else lv_label_set_text(u->bt_status,"Busy, try again"); }
static void on_mode(lv_event_t *e) { ui_send(e, MO_MODE); }
static void on_row(lv_event_t *e) {
    Ui *u=(Ui *)lv_event_get_user_data(e); lv_obj_t *target; unsigned i,at,id;
    if (lv_event_get_code(e)!=EV_CLICKED || !u->sh || !u->e || u->e->library_updating || u->shown_gen != u->sh->gen || lv_tick_get()-u->opened_ms<GUARD_MS) return;
    target=lv_event_get_target(e);
    if (target && target==u->pg_play && u->item_count) { if (u->sh->ui.wr-u->sh->ui.rd > MSV_Q-2u) return; msvq_push(&u->sh->ui,MO_PLAYLIST,u->playlist_index); msvq_push(&u->sh->ui,MO_SELECT,u->item_ids[0]); return; }
    if (target==u->pg_prev && u->page) { u->page--; ui_rows(u); return; }
    if (target==u->pg_next) { u->page++; ui_rows(u); return; }
    if (target==u->pg_back) { if (u->view==UV_MENU) { u->browse_open=0; lv_obj_add_flag(u->browser,FL_HIDDEN); lv_obj_clear_flag(u->now,FL_HIDDEN); } else { u->view=u->view==UV_ARTIST?UV_ARTISTS:u->view==UV_PLAYLIST?UV_PLAYLISTS:UV_MENU; u->page=0; ui_rows(u); } return; }
    for (i=0;i<u->nrows && target!=u->row[i];i++) {} if (i==u->nrows) return;
    at=u->page*MP_ROWS+i; id=u->item_ids[at];
    if (u->view==UV_MENU) { u->view=at==0?UV_ALL:at==1?UV_ARTISTS:UV_PLAYLISTS; u->page=0; ui_rows(u); }
    else if (u->view==UV_ARTISTS) { u->artist_track=id; u->view=UV_ARTIST; u->page=0; ui_rows(u); }
    else if (u->view==UV_PLAYLISTS) { u->playlist_index=id; u->view=UV_PLAYLIST; u->page=0; ui_rows(u); }
    else { if (u->sh->ui.wr-u->sh->ui.rd > MSV_Q-2u) return; msvq_push(&u->sh->ui,u->view==UV_ALL?MO_ALL:u->view==UV_ARTIST?MO_ARTIST:MO_PLAYLIST,u->view==UV_ARTIST?u->artist_track:u->playlist_index); msvq_push(&u->sh->ui,MO_SELECT,id); }
}
/* Touch point (screen coordinates), as the Map app reads it: inside the object's own event callback, never on RELEASED. */
#define lv_indev_get_point(i, p) F(0x2c279310, void, (lv_indev_t *, void *))(i, p)
#ifndef FL_GESTURE_BUBBLE
#define FL_GESTURE_BUBBLE (1u << 15)
#endif
enum { EV_PRESSING = 2, EV_PRESS_LOST = 3, EV_RELEASED = 8 };
static void seek_press(lv_event_t *e, int dir) {
    Ui *u = (Ui *)lv_event_get_user_data(e); u32 code = lv_event_get_code(e), now;
    if (code == EV_RELEASED || code == EV_PRESS_LOST) { u->seek_dir = 0; return; }
    if (code != EV_PRESSED || !u->sh || !u->sh->ntracks) return;
    now = lv_tick_get(); if (now - u->opened_ms < GUARD_MS) return;
    if (msvq_push(&u->sh->ui, dir > 0 ? MO_SEEK_FORWARD : MO_SEEK_BACK, 100u)) {
        u->seek_dir = dir; u->seek_started = now; u->seek_last = now;
    }
}
static void on_seek_back(lv_event_t *e) { seek_press(e, -1); }
static void on_seek_forward(lv_event_t *e) { seek_press(e, 1); }
#define VOL_TRACK_Y 50
#define VOL_DRAG_STEP_PX 28          /* passthrough mode (no absolute level): one step per this much finger travel */
static void vol_push(Ui *u, unsigned op, unsigned arg) {
    if (!u->sh || lv_tick_get() - u->opened_ms < GUARD_MS) return;
    msvq_push(&u->sh->ui, op, arg);
}
/* The bar follows the finger: Absolute Volume sets the level from the finger's height (sent when it moved 2 % or more, and on release); passthrough sends one step per 28 px of travel. */
static void on_vol_drag(lv_event_t *e) {
    Ui *u = (Ui *)lv_event_get_user_data(e); u32 code = lv_event_get_code(e); i32 pt[2], pct; unsigned can;
    if (code != EV_PRESSED && code != EV_PRESSING && code != EV_RELEASED) return;
    u->vol_until = lv_tick_get() + 3000u;
    can = u->sh && (u->sh->flags & MF_VOL_STEP) ? 1u : 0u;
    if (code == EV_RELEASED) {
        if (can && u->sh->vol_pct <= 100u && u->drag_pct >= 0 && u->drag_pct != u->drag_sent) vol_push(u, MO_VOL_SET, (unsigned)u->drag_pct);
        u->drag_pct = -1; return;
    }
    lv_indev_get_point(lv_indev_get_act(), pt);
    pct = (i32)((VOL_TRACK_Y + VOL_TRACK_H - pt[1]) * 100 / VOL_TRACK_H); pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    if (code == EV_PRESSED) { u->drag_anchor = pt[1]; u->drag_sent = -1; }
    u->drag_pct = pct;
    if (!can) return;
    if (u->sh->vol_pct <= 100u) {
        if (u->drag_sent < 0 || pct - u->drag_sent >= 2 || u->drag_sent - pct >= 2) { u->drag_sent = pct; vol_push(u, MO_VOL_SET, (unsigned)pct); }
    } else {
        while (u->drag_anchor - pt[1] >= VOL_DRAG_STEP_PX) { u->drag_anchor -= VOL_DRAG_STEP_PX; vol_push(u, MO_VOL_UP, 0); }
        while (pt[1] - u->drag_anchor >= VOL_DRAG_STEP_PX) { u->drag_anchor += VOL_DRAG_STEP_PX; vol_push(u, MO_VOL_DOWN, 0); }
    }
}
static void on_browse(lv_event_t *e) {
    Ui *u=(Ui *)lv_event_get_user_data(e); if (lv_event_get_code(e)!=EV_CLICKED) return;
#if MUSIC_HASH_PROBE
    /* Special diagnostic image replaces Browse with a deliberate local benchmark. */
    if (!u->sh || u->own || lv_tick_get()-u->opened_ms<GUARD_MS) return;
    u->hash_request = (u8)(u->e->hash_seq + 1u);
    if (!msvq_push(&u->sh->ui, MO_HASH_PROBE, u->hash_request)) return;
    { unsigned i; for (i=0; i<7u; i++) set_txt(u->hash_line[i],u->hash_text[i], ""); }
    u->hash_open=1; lv_obj_clear_flag(u->hash_panel,FL_HIDDEN); return;
#endif
    if (u->sh && !u->own) msvq_push(&u->sh->ui, MO_RESCAN, 0); /* refresh without closing Music */
    u->browse_open=1; u->view=UV_MENU; u->page=0; ui_rows(u); lv_obj_add_flag(u->now,FL_HIDDEN); lv_obj_clear_flag(u->browser,FL_HIDDEN);
}
static void on_vol_open(lv_event_t *e) {
    Ui *u;
    if (lv_event_get_code(e) != EV_CLICKED) return;
    u = (Ui *)lv_event_get_user_data(e); u->vol_open = 1; u->vol_until = lv_tick_get() + 3000u; lv_obj_clear_flag(u->vol_pop, FL_HIDDEN);
}
static void on_vol_close(lv_event_t *e) {
    Ui *u;
    if (lv_event_get_code(e) != EV_CLICKED) return;
    u = (Ui *)lv_event_get_user_data(e); u->vol_open = 0; lv_obj_add_flag(u->vol_pop, FL_HIDDEN);
}

/* Graph equalizer: five points on a curve. Touch anywhere on the graph: the nearest band latches on press and follows the finger vertically.
   The curve is two antialiased two-bit images (a line and the fill under it) that eq_raster draws into one heap block; the dots, grid and switch are boxes. */
#define EQ_GX 8
#define EQ_GY 96
#define EQ_PPD 20                 /* pixels per dB */
#define EQ_GH (12 * EQ_PPD)       /* +6 dB at the top, -6 dB at the bottom */
#define EQ_STEP 48                /* band spacing */
#define EQ_DOT 18
#define EQ_ZONE_Y 56              /* touch zone: the graph plus generous margins */
#define EQ_ZONE_H 330
#define EQ_WORLD (EQ_BANDS * EQ_STEP)   /* the whole graph; the page shows a 240 px window of it that scrolls sideways */
#define EQ_CAP_OFF 0x7bef
static void eq_tint(lv_obj_t *o, int on, u16 lit, u16 dim) { set_bg_color(o, on ? lit : dim); }
static int eq_y16(const Ui *u, int x) {                    /* x in graph coordinates (window position + scroll) */
                        /* curve height at pixel edge x, 1/16 px from the top; linear between band centres, flat beyond the outer ones */
    int rel = x - EQ_STEP / 2, k, g;
    if (rel < 0) rel = 0;
    if (rel > (EQ_BANDS - 1) * EQ_STEP - 1) rel = (EQ_BANDS - 1) * EQ_STEP - 1;
    k = rel / EQ_STEP; rel -= k * EQ_STEP;
    g = u->eq_shown[k] * (EQ_STEP - rel) + u->eq_shown[k + 1] * rel;
    return EQ_IH * 8 - g * EQ_PPD / 3;
}
static void eq_put(u8 *img, int x, int r, int cov) {        /* coverage 0..16 of one pixel as one of the four alpha levels */
    u8 *b = img + 16 + r * (EQ_W / 4) + (x >> 2); int s = 6 - 2 * (x & 3), q = (cov * 3 + 8) >> 4;
    *b = (u8)((*b & ~(3 << s)) | (q << s));
}
static void eq_pal(u8 *img, unsigned bgr, unsigned n) {      /* one colour, n alpha levels (the icons' palette layout: B, G, R, A) */
    unsigned i;
    for (i = 0; i < n; ++i) { img[i * 4] = (u8)(bgr >> 16); img[i * 4 + 1] = (u8)(bgr >> 8); img[i * 4 + 2] = (u8)bgr; img[i * 4 + 3] = (u8)(i * 255u / (n - 1u)); }
}
static void eq_disc(u8 *img, int cx, int cy, int rad) {      /* an antialiased disc (the map's position dot: white rim, coloured centre) */
    int px, py, dx, dy, cov;
    for (py = cy - rad - 1; py <= cy + rad + 1; ++py) for (px = cx - rad - 1; px <= cx + rad + 1; ++px) {
        if (py < 0 || py >= EQ_IH || px < 0 || px >= EQ_W) continue;
        dx = 2 * (px - cx) + 1; dy = 2 * (py - cy) + 1; cov = (4 * rad * rad - dx * dx - dy * dy) * 2 / rad;
        if (cov > 16) cov = 16;
        if (cov > 0) eq_put(img, px, py, cov);
    }
}
static void eq_raster(Ui *u) {
    u8 *ln = u->eq_buf, *dt = u->eq_buf + EQ_IMG, *ct = u->eq_buf + 2 * EQ_IMG; int x, r, ya = eq_y16(u, u->eq_off), yb, lo, hi;
    memset(ln + 16, 0, EQ_IMG - 16); memset(dt + 16, 0, EQ_IMG - 16); memset(ct + 16, 0, EQ_IMG - 16);
    for (x = 0; x < EQ_W; ++x, ya = yb) {
        yb = eq_y16(u, u->eq_off + x + 1);
        lo = (ya < yb ? ya : yb) - 32; hi = (ya > yb ? ya : yb) + 32; if (lo < 0) lo = 0; if (hi > EQ_IH * 16) hi = EQ_IH * 16;
        for (r = lo >> 4; r * 16 < hi; ++r) eq_put(ln, x, r, (hi < r * 16 + 16 ? hi : r * 16 + 16) - (lo > r * 16 ? lo : r * 16));
    }
    for (x = 0; x < EQ_BANDS; ++x) {                     /* the band points */
        int cx = x * EQ_STEP + EQ_STEP / 2 - u->eq_off, cy = EQ_IH / 2 - u->eq_shown[x] * EQ_PPD;
        if (cx < -16 || cx > EQ_W + 16) continue;
        eq_disc(dt, cx, cy, 14); eq_disc(ct, cx, cy, 10);
    }
}
static void ui_eq(Ui *u) {
    unsigned i; char text[12], *p; int gain, on, recolor, moved, changed = 0;
    if (!u->e) return;
    on = u->e->eq_on; recolor = on != u->eq_shown_on; moved = u->eq_off != u->eq_drawn_off;
    for (i = 0; i < EQ_BANDS; ++i) if (u->eq_shown[i] != u->e->eq_gain[i]) changed = 1;
    if (!recolor && !changed && !moved) return;
    for (i = 0; i < EQ_BANDS; ++i) u->eq_shown[i] = u->e->eq_gain[i];
    if (u->eq_buf) {
        if (recolor) { eq_pal(u->eq_buf, on ? 0xffb800 : 0x7b7d7b, 4); eq_pal(u->eq_buf + EQ_IMG, on ? 0xf7f7f7 : 0xb0b0b0, 4); eq_pal(u->eq_buf + 2 * EQ_IMG, on ? 0xff7100 : 0x606060, 4); }
        eq_raster(u); for (i = 0; i < 3; ++i) lv_img_set_src(u->eq_img[i], &u->eq_icon[i]);
    }
    for (i = 0; i < EQ_BANDS; ++i) {
        int x = EQ_GX + (int)i * EQ_STEP - u->eq_off, in = x >= EQ_GX - 12 && x + EQ_STEP <= EQ_GX + EQ_W + 12;      /* only whole labels are shown */
        if (!in) { lv_obj_add_flag(u->eq_value[i], FL_HIDDEN); lv_obj_add_flag(u->eq_lab[i], FL_HIDDEN); continue; }
        lv_obj_set_pos(u->eq_value[i], x, 68); lv_obj_set_pos(u->eq_lab[i], x, EQ_GY + EQ_GH + 10);
        lv_obj_clear_flag(u->eq_value[i], FL_HIDDEN); lv_obj_clear_flag(u->eq_lab[i], FL_HIDDEN);
        if (!changed && !recolor && !moved) continue;
        gain = u->eq_shown[i];
        p = text; if (gain > 0) *p++ = '+'; else if (gain < 0) { *p++ = '-'; gain = -gain; }
        p = putn(p, (unsigned)gain, 1); *p = 0; lv_label_set_text(u->eq_value[i], text);
    }
    lv_obj_set_pos(u->eq_thumb, EQ_GX + u->eq_off * (EQ_W / 2) / (EQ_WORLD - EQ_W), 366);
    u->eq_drawn_off = u->eq_off;
    if (recolor) {
        eq_tint(u->eq_track, on, MUSIC_CYAN, C_CARD);
        lv_obj_set_pos(u->eq_knob, on ? 214 : 190, 18);
        u->eq_shown_on = on;
    }
}
static void eq_apply(Ui *u, int y) {                       /* the finger's height to the latched band's gain */
    int gain = ((EQ_GY + EQ_GH - y) * 12 + EQ_GH / 2) / EQ_GH - 6;
    if (y > EQ_GY + EQ_GH) gain = -6;
    if (gain < -6) gain = -6;
    if (gain > 6) gain = 6;
    if (gain != u->eq_drag_gain && msvq_push(&u->sh->ui, MO_EQ, (unsigned)u->eq_drag_band * 13u + (unsigned)(gain + 6))) u->eq_drag_gain = gain;
}
/* Touch: a press in the graph rows edits (a vertical drag, or a tap); a sideways drag, or any drag above or below the graph, scrolls it. */
/* Touch: a press in the graph rows edits (a vertical drag, or a tap); a sideways drag, or any drag above or below the graph, scrolls it. */
static void on_eq_drag(lv_event_t *e) {
    Ui *u = (Ui *)lv_event_get_user_data(e);
    u32 code = lv_event_get_code(e); i32 pt[2]; int dx, dy, band;
    if (code == EV_RELEASED) { if (u->eq_mode == 1 && u->sh) eq_apply(u, u->eq_pyl); u->eq_mode = 0; return; }
    if (code != EV_PRESSED && code != EV_PRESSING) return;
    if (!u->sh) return;
    lv_indev_get_point(lv_indev_get_act(), pt);
    if (code == EV_PRESSED || u->eq_mode == 0) {
        band = (pt[0] - EQ_GX + u->eq_off) / EQ_STEP; if (pt[0] < EQ_GX) band = 0;
        if (band > EQ_BANDS - 1) band = EQ_BANDS - 1;
        u->eq_drag_band = band; u->eq_drag_gain = 99; u->eq_px0 = pt[0]; u->eq_py0 = pt[1]; u->eq_off0 = u->eq_off;
        u->eq_mode = (pt[1] < EQ_GY - 8 || pt[1] > EQ_GY + EQ_GH + 8) ? 3 : 1;
    }
    u->eq_pyl = pt[1];
    dx = pt[0] - u->eq_px0; dy = pt[1] - u->eq_py0;
    if (u->eq_mode == 1) {
        if ((dx > 10 || dx < -10) && (dx > 0 ? dx : -dx) >= (dy > 0 ? dy : -dy)) u->eq_mode = 3;
        else if (dy > 6 || dy < -6) u->eq_mode = 2;
    }
    if (u->eq_mode == 2) eq_apply(u, pt[1]);
    else if (u->eq_mode == 3) {
        int off = u->eq_off0 - dx; if (off < 0) off = 0; if (off > EQ_WORLD - EQ_W) off = EQ_WORLD - EQ_W;
        u->eq_off = off;
    }
}
static void on_eq_toggle(lv_event_t *e) {
    Ui *u = (Ui *)lv_event_get_user_data(e); if (lv_event_get_code(e) != EV_PRESSED || !u->sh || !u->e) return;      /* on the touch itself, not the completed click */
    msvq_push(&u->sh->ui, MO_EQ_ON, u->e->eq_on ? 0u : 1u);
}
static void on_eq_open(lv_event_t *e) {
    Ui *u = (Ui *)lv_event_get_user_data(e); if (lv_event_get_code(e) != EV_CLICKED) return;
    u->eq_open = 1; u->eq_drag_band = -1; u->eq_mode = 0; u->eq_shown_on = -1; u->eq_drawn_off = -1; ui_eq(u); lv_obj_clear_flag(u->eq_pop, FL_HIDDEN);
}
static void on_eq_close(lv_event_t *e) {
    Ui *u = (Ui *)lv_event_get_user_data(e); if (lv_event_get_code(e) != EV_CLICKED) return;
    u->eq_open = 0; lv_obj_add_flag(u->eq_pop, FL_HIDDEN); u->vol_until = lv_tick_get() + 3000u;
}

/* Two-bit indexed icons retain four coverage levels at their edges. */
static void music_art_init(Ui *u) {
    static const u8 *const data[] = { 0, 0, 0,
        music_bluetooth, music_speaker, music_normal, music_shuffle, music_repeat,
        music_play, music_pause, music_previous, music_next, music_song, music_artists, music_playlist, music_volnote, music_volcap, music_rewind, music_fastforward };
    unsigned i;
    for (i = 0; i < 19; i++) {
        u32 w = i == 16 ? 96u : i == 15 ? 48u : 32u, h = i == 16 ? 48u : i == 15 ? 48u : 32u;
        u->artwork[i].hdr = 8u | (w << 10) | (h << 21); /* LV_IMG_CF_INDEXED_2BIT */
        u->artwork[i].data_size = 16u + w * h / 4u;
        u->artwork[i].data = data[i]; u->artwork[i].pad = 0;
    }
}
static lv_obj_t *music_image(lv_obj_t *parent, Icon *art, i32 x, i32 y) {
    lv_obj_t *o = lv_img_create(parent);
    lv_img_set_src(o, art); lv_obj_set_pos(o, x, y); lv_obj_clear_flag(o, FL_CLICKABLE);
    return o;
}
/* Separate the visible face from the edge-to-edge, non-overlapping touch zones. */
static lv_obj_t *icon_button(lv_obj_t *root, i32 x, i32 y, i32 w, i32 h, lv_obj_t **face, void (*cb)(lv_event_t *), Ui *u) {
    i32 left = x < 80 ? 0 : x < 160 ? 85 : 170;
    i32 right = x < 80 ? 85 : x < 160 ? 170 : SCREEN_W;
    i32 top = y >= 12 ? y - 12 : 0;
    lv_obj_t *o = mk_box(root, left, top, right-left, h + (y-top) + 12, 0, C_BLACK);
    set_bg_opa(o, 0); lv_obj_add_event_cb(o, cb, 0, u);
    *face = mk_box(o, x-left, y-top, w, h, 22, C_CARD); lv_obj_clear_flag(*face, FL_CLICKABLE);
    return o;
}
static lv_obj_t *music_icon(lv_obj_t *face, Ui *u, unsigned id, int w, int h) {
    return music_image(face, &u->artwork[id], (w - 32) / 2, (h - 32) / 2);
}
/* A Music screen holds the resident engine awake while it exists (the engine never parks with ui_open > 0); published first, then the give wakes a parked engine. */
static void ui_wake(Engine *e) { void *w = e->wake; __sync_synchronize(); if (w) F(RT_SEM_GIVE, i32, (void *))(w); }
static void ui_hold(Ui *u) { u->held = 1; u->e->ui_open++; ui_wake(u->e); }
static void ui_release(Ui *u) { if (!u->held) return; u->held = 0; if (u->e->ui_open) u->e->ui_open--; }   /* no give: the engine never parks while a screen is attached */
/* the player: the resident one if it is running and compatible; else start one; else this UI's own foreground engine */
static void ui_attach(Ui *u) {
    u32 p;
    if (!fw_check()) { u->why = "unsupported firmware"; return; }
    if (resident_possible()) {
        p = *(volatile u32 *)MSV_SLOT_ADDR;
        if (p) {
            if (msv_ptr_ok(p) && msv_shared_ok((const MsvShared *)p) && (((const MsvShared *)p)->flags & MF_PAGED) && (((const MsvShared *)p)->native_ok & 0x7eu) ==
#if MUSIC_HASH_PROBE
                (0x7au | HASH_PROBE_LAYOUT)
#else
                0x7au
#endif
                ) { u->e = (Engine *)p; u->sh = &u->e->sh; msvq_push(&u->sh->ui, MO_RESCAN, 0); ui_hold(u); }
            else u->why = "older player running: restart band";   /* never start a second engine next to one we cannot talk to */
            return;
        }
        if ((u->e = eng_start_resident())) { u->sh = &u->e->sh; ui_hold(u); return; }
    }
    u->e = (Engine *)app_malloc(sizeof(Engine)); if (!u->e) { u->why = "out of memory"; return; }
    eng_init(u->e, 0); u->sh = &u->e->sh; u->own = 1;
}
static void *music_create(lv_obj_t *root) {
    Ui *u = (Ui *)app_malloc(sizeof(Ui)); lv_obj_t *button, *face, *l, *bar; unsigned i;
    if (!u) return 0;
    fill8(u, 0, sizeof(Ui)); u->root = root; u->opened_ms = lv_tick_get();
    u->shown_track = u->shown_mode = u->shown_play = u->shown_conn = u->shown_vol = u->shown_progress = u->toast_conn = ~0u;
    ui_attach(u); music_art_init(u);
    u->now=mk_box(root,0,0,SCREEN_W,SCREEN_H,0,C_BLACK);
    button = icon_button(u->now, 4, 12, 72, 56, &face, on_connect, u); u->connect_btn = face; music_icon(face, u, 3, 72, 56);
    button = icon_button(u->now, 92, 12, 72, 56, &face, on_vol_open, u); music_icon(face, u, 4, 72, 56);
    button = icon_button(u->now, 180, 12, 72, 56, &face, on_mode, u);
    for (i = 0; i < 3; i++) u->mode_icon[i] = music_icon(face, u, 5 + i, 72, 56);
    u->title=mk_text(u->now,8,93,240,FT_BTN,C_WHITE,ALIGN_CENTER,""); lv_obj_clear_flag(u->title,FL_CLICKABLE);
    u->artist=mk_text(u->now,8,133,240,FT_SMALL,C_MUTED,ALIGN_CENTER,""); lv_obj_clear_flag(u->artist,FL_CLICKABLE);
    music_scroll_label(u->title); music_scroll_label(u->artist);
    u->time=mk_text(u->now,8,169,240,ROBOTO_MEDIUM(10),C_MUTED,ALIGN_CENTER,""); lv_obj_clear_flag(u->time,FL_CLICKABLE);
    bar=mk_box(u->now,48,197,160,6,3,C_LINE); lv_obj_clear_flag(bar,FL_CLICKABLE);
    u->progress=mk_box(bar,0,0,1,6,3,MUSIC_CYAN); lv_obj_clear_flag(u->progress,FL_CLICKABLE);
    button=mk_box(u->now,0,140,88,72,0,C_BLACK); set_bg_opa(button,0); lv_obj_clear_flag(button,FL_GESTURE_BUBBLE); lv_obj_add_event_cb(button,on_seek_back,0,u);
    face=mk_box(button,0,24,44,48,14,C_CARD); lv_obj_clear_flag(face,FL_CLICKABLE); music_image(face,&u->artwork[17],6,8);
    button=mk_box(u->now,168,140,88,72,0,C_BLACK); set_bg_opa(button,0); lv_obj_clear_flag(button,FL_GESTURE_BUBBLE); lv_obj_add_event_cb(button,on_seek_forward,0,u);
    face=mk_box(button,44,24,44,48,14,C_CARD); lv_obj_clear_flag(face,FL_CLICKABLE); music_image(face,&u->artwork[18],6,8);
    button=mk_box(u->now,0,220,256,70,18,C_CARD); lv_obj_add_event_cb(button,on_browse,0,u);
    music_image(button,&u->artwork[12],20,19);
#if MUSIC_HASH_PROBE
    l=mk_text(button,53,23,194,FT_SMALL,C_WHITE,ALIGN_LEFT,"Hash current");
#else
    l=mk_text(button,63,23,140,FT_SMALL,C_WHITE,ALIGN_LEFT,"Browse");
#endif
    lv_obj_clear_flag(l,FL_CLICKABLE);
    l=mk_text(button,225,23,22,FT_SMALL,C_MUTED,ALIGN_CENTER,">"); lv_obj_clear_flag(l,FL_CLICKABLE);
    button = icon_button(u->now, 6, 314, 76, 76, &face, on_prev, u); music_icon(face, u, 10, 76, 76);
    button = icon_button(u->now, 90, 314, 76, 76, &face, on_play, u); set_bg_color(face,MUSIC_CYAN);
    u->play_icon = music_icon(face, u, 8, 76, 76); u->pause_icon = music_icon(face, u, 9, 76, 76);
    button = icon_button(u->now, 174, 314, 76, 76, &face, on_next, u); music_icon(face, u, 11, 76, 76);
    u->browser=mk_box(root,0,0,SCREEN_W,SCREEN_H,0,C_BLACK);
    u->pg_back=mk_box(u->browser,0,0,SCREEN_W,48,0,C_BLACK); lv_obj_add_event_cb(u->pg_back,on_row,0,u);
    l=mk_text(u->pg_back,4,8,40,FT_BTN,C_WHITE,ALIGN_CENTER,"<"); lv_obj_clear_flag(l,FL_CLICKABLE);
    u->heading=mk_text(u->pg_back,54,10,194,FT_SMALL,C_WHITE,ALIGN_LEFT,"Music"); lv_obj_clear_flag(u->heading,FL_CLICKABLE);
    u->scroll=mk_box(u->browser,0,48,256,278,0,C_BLACK); lv_obj_add_flag(u->scroll,FL_SCROLLABLE); lv_obj_set_scrollbar_mode(u->scroll,0);
    u->list=mk_box(u->scroll,0,0,256,1,0,C_BLACK); lv_obj_clear_flag(u->list,FL_CLICKABLE);
    u->pg_play=mk_box(u->browser,0,273,256,54,18,MUSIC_CYAN); lv_obj_add_event_cb(u->pg_play,on_row,0,u);
    l=mk_text(u->pg_play,0,14,256,FT_SMALL,C_WHITE,ALIGN_CENTER,"Play playlist"); lv_obj_clear_flag(l,FL_CLICKABLE);
    face=u->mini_panel=mk_box(u->browser,0,334,256,68,16,C_CARD); lv_obj_clear_flag(face,FL_CLICKABLE);
    u->mini_title=mk_text(face,8,3,125,ROBOTO_MEDIUM(10),C_WHITE,ALIGN_LEFT,""); lv_obj_clear_flag(u->mini_title,FL_CLICKABLE);
    u->mini_artist=mk_text(face,8,30,125,ROBOTO_MEDIUM(10),C_MUTED,ALIGN_LEFT,""); lv_obj_clear_flag(u->mini_artist,FL_CLICKABLE);
    music_scroll_label(u->mini_title); music_scroll_label(u->mini_artist);
    button=mk_box(face,136,0,56,68,0,C_CARD); set_bg_opa(button,0); lv_obj_add_event_cb(button,on_play,0,u);
    u->mini_play=music_image(button,&u->artwork[8],12,18); u->mini_pause=music_image(button,&u->artwork[9],12,18);
    button=mk_box(face,192,0,64,68,0,C_CARD); set_bg_opa(button,0); lv_obj_add_event_cb(button,on_next,0,u); music_image(button,&u->artwork[11],16,18);
    u->playlist_controls=mk_box(u->browser,0,326,256,76,0,C_BLACK); lv_obj_clear_flag(u->playlist_controls,FL_CLICKABLE);
    button=icon_button(u->playlist_controls,6,0,76,76,&face,on_prev,u); music_icon(face,u,10,76,76);
    button=icon_button(u->playlist_controls,90,0,76,76,&face,on_play,u);
    u->pl_play=music_icon(face,u,8,76,76); u->pl_pause=music_icon(face,u,9,76,76);
    button=icon_button(u->playlist_controls,174,0,76,76,&face,on_next,u); music_icon(face,u,11,76,76);
    lv_obj_add_flag(u->browser,FL_HIDDEN); ui_rows(u);
    /* Transient feedback overlays either view without reserving a status row. */
    /* Like the Map popups: the screen dims behind a dark rounded panel with button-size text. */
    u->toast_scrim = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK); set_bg_opa(u->toast_scrim, 170); lv_obj_clear_flag(u->toast_scrim, FL_CLICKABLE); lv_obj_add_flag(u->toast_scrim, FL_HIDDEN);
    u->toast = mk_box(root, 20, 157, 216, 88, 24, 0x1082u); lv_obj_clear_flag(u->toast, FL_CLICKABLE);
    u->toast_text = mk_text(u->toast, 8, 20, 200, FT_BTN, C_WHITE, ALIGN_CENTER, ""); lv_obj_clear_flag(u->toast_text, FL_CLICKABLE);
    lv_obj_add_flag(u->toast, FL_HIDDEN);
    /* Discovery modal: a dim scrim and a scrollable list in a gray card. */
    u->bt_pop=mk_box(root,0,0,SCREEN_W,SCREEN_H,0,C_BLACK); set_bg_opa(u->bt_pop,170);
    lv_obj_add_event_cb(u->bt_pop,on_bt_close,0,u);
    { lv_obj_t *card=mk_box(u->bt_pop,4,52,248,298,22,0x2104u);
      l=mk_text(card,12,12,190,FT_SMALL,C_WHITE,ALIGN_LEFT,"Bluetooth"); lv_obj_clear_flag(l,FL_CLICKABLE);
      button=mk_box(card,200,4,40,40,12,BT_BTN); lv_obj_add_event_cb(button,on_bt_close,0,u);
      l=mk_text(button,0,8,40,FT_SMALL,C_WHITE,ALIGN_CENTER,"X"); lv_obj_clear_flag(l,FL_CLICKABLE);
      u->bt_status=mk_text(card,10,46,228,ROBOTO_MEDIUM(10),C_MUTED,ALIGN_LEFT,"Searching..."); lv_obj_clear_flag(u->bt_status,FL_CLICKABLE);
      u->bt_list=mk_box(card,8,72,232,160,0,0x2104u); lv_obj_add_flag(u->bt_list,FL_SCROLLABLE); lv_obj_set_scrollbar_mode(u->bt_list,0);
      /* Large, light buttons: the card is nearly black and C_CARD barely separated from it. */
      button=mk_box(card,4,238,142,52,14,BT_BTN); lv_obj_add_event_cb(button,on_bt_disconnect,0,u);
      l=mk_text(button,0,14,142,ROBOTO_MEDIUM(9),C_WHITE,ALIGN_CENTER,"Disconnect"); lv_obj_clear_flag(l,FL_CLICKABLE);
      button=mk_box(card,150,238,94,52,14,BT_BTN); lv_obj_add_event_cb(button,on_bt_scan,0,u);
      l=mk_text(button,0,14,94,ROBOTO_MEDIUM(9),C_WHITE,ALIGN_CENTER,"Rescan"); lv_obj_clear_flag(l,FL_CLICKABLE);
    }
    u->bt_selected=-1; u->bt_conn_row=-1; lv_obj_add_flag(u->bt_pop,FL_HIDDEN);
    /* Volume overlay retains the same drag and headphone volume semantics. */
    u->vol_pop = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK); lv_obj_add_event_cb(u->vol_pop, on_vol_close, 0, u);
    button = mk_box(u->vol_pop, 80, VOL_TRACK_Y, 96, VOL_TRACK_H, 48, C_CARD); lv_obj_clear_flag(button, FL_CLICKABLE);
    u->vol_fill = mk_box(button, 0, 0, 96, 8, 0, MUSIC_CYAN); lv_obj_clear_flag(u->vol_fill, FL_CLICKABLE);
    u->vol_clip = mk_box(button, 0, 0, 96, 1, 0, C_CARD); set_bg_opa(u->vol_clip, 0); lv_obj_clear_flag(u->vol_clip, FL_CLICKABLE); u->vol_cap = music_image(u->vol_clip, &u->artwork[16], 0, 0);
    music_image(button, &u->artwork[15], 24, VOL_TRACK_H - 58);
    button = mk_box(u->vol_pop, 56, VOL_TRACK_Y - 10, 144, VOL_TRACK_H + 20, 0, C_BLACK); set_bg_opa(button, 0);
    lv_obj_clear_flag(button, FL_GESTURE_BUBBLE); lv_obj_add_event_cb(button, on_vol_drag, 0, u);
    button = mk_box(u->vol_pop, 181, 340, 67, 52, 16, C_CARD); lv_obj_clear_flag(button, FL_CLICKABLE);
    l = mk_text(button, 0, 14, 67, FT_SMALL, C_WHITE, ALIGN_CENTER, "EQ"); lv_obj_clear_flag(l, FL_CLICKABLE);
    button = mk_box(u->vol_pop, 112, 340, 144, 62, 0, C_BLACK); set_bg_opa(button, 0); lv_obj_add_event_cb(button, on_eq_open, 0, u);      /* the button's touch area: the whole lower right corner */
    lv_obj_add_flag(u->vol_pop, FL_HIDDEN);
    u->eq_pop = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);
    button = mk_box(u->eq_pop, 4, 8, 48, 42, 12, C_CARD); lv_obj_clear_flag(button, FL_CLICKABLE);
    l = mk_text(button, 0, 8, 48, FT_SMALL, C_WHITE, ALIGN_CENTER, "<"); lv_obj_clear_flag(l, FL_CLICKABLE);
    button = mk_box(u->eq_pop, 0, 0, 76, 60, 0, C_BLACK); set_bg_opa(button, 0); lv_obj_add_event_cb(button, on_eq_close, 0, u);
    l = mk_text(u->eq_pop, 58, 16, 112, FT_SMALL, C_WHITE, ALIGN_CENTER, "Equalizer"); lv_obj_clear_flag(l, FL_CLICKABLE);
    u->eq_track = mk_box(u->eq_pop, 186, 14, 58, 36, 18, C_CARD); lv_obj_clear_flag(u->eq_track, FL_CLICKABLE);
    u->eq_knob = mk_box(u->eq_pop, 190, 18, 28, 28, 14, C_WHITE); lv_obj_clear_flag(u->eq_knob, FL_CLICKABLE);
    button = mk_box(u->eq_pop, 136, 0, 120, 76, 0, C_BLACK); set_bg_opa(button, 0); lv_obj_add_event_cb(button, on_eq_toggle, 0, u);
    { lv_obj_t *g = u->eq_pop;      /* the graph's boxes sit directly on the page (flat, like the rest of the Music UI) */
      for (i = 0; i < 5; ++i) {        /* +6, +3, 0, -3, -6 dB */
        l = mk_box(g, EQ_GX, EQ_GY + (int)i * (EQ_GH - 1) / 4, 240, 1, 0, i == 2 ? C_MUTED : C_LINE); lv_obj_clear_flag(l, FL_CLICKABLE);
      }
      u->eq_buf = (u8 *)app_malloc(3 * EQ_IMG);
      if (u->eq_buf) {
        fill8(u->eq_buf, 0, 3 * EQ_IMG);
        for (i = 0; i < 3; ++i) {          /* bottom to top: line, rim, centre */
          u->eq_icon[i].hdr = 8u | ((u32)EQ_W << 10) | ((u32)EQ_IH << 21); u->eq_icon[i].data_size = EQ_IMG; u->eq_icon[i].data = u->eq_buf + i * EQ_IMG;
          u->eq_img[i] = music_image(g, &u->eq_icon[i], EQ_GX, EQ_GY - 10);
        }
      }
    }
    { static const char *const labels[EQ_BANDS] = { "31", "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k" };
      for (i = 0; i < EQ_BANDS; ++i) {
        int x = EQ_GX + (int)i * EQ_STEP;
        u->eq_value[i] = mk_text(u->eq_pop, x, 68, EQ_STEP, ROBOTO_MEDIUM(10), C_WHITE, ALIGN_CENTER, "0"); lv_obj_clear_flag(u->eq_value[i], FL_CLICKABLE);
        u->eq_lab[i] = mk_text(u->eq_pop, x, EQ_GY + EQ_GH + 10, EQ_STEP, ROBOTO_MEDIUM(10), C_WHITE, ALIGN_CENTER, labels[i]); lv_obj_clear_flag(u->eq_lab[i], FL_CLICKABLE);
      }
    }
    l = mk_box(u->eq_pop, EQ_GX, 366, EQ_W, 3, 0, C_LINE); lv_obj_clear_flag(l, FL_CLICKABLE);      /* the scroll position */
    u->eq_thumb = mk_box(u->eq_pop, EQ_GX, 366, EQ_W / 2, 3, 0, C_MUTED); lv_obj_clear_flag(u->eq_thumb, FL_CLICKABLE);
    u->eq_touch = mk_box(u->eq_pop, 0, EQ_ZONE_Y + 20, SCREEN_W, EQ_ZONE_H - 20, 0, C_BLACK); set_bg_opa(u->eq_touch, 0);
    lv_obj_clear_flag(u->eq_touch, FL_GESTURE_BUBBLE); lv_obj_add_event_cb(u->eq_touch, on_eq_drag, 0, u);
    l = mk_text(u->eq_pop, 8, 378, 240, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_CENTER, "Opus playback only"); lv_obj_clear_flag(l, FL_CLICKABLE);
    lv_obj_add_flag(u->eq_pop, FL_HIDDEN);
    lv_obj_add_flag(u->pause_icon, FL_HIDDEN); lv_obj_add_flag(u->mini_pause,FL_HIDDEN); lv_obj_add_flag(u->pl_pause,FL_HIDDEN); lv_obj_add_flag(u->mode_icon[1], FL_HIDDEN); lv_obj_add_flag(u->mode_icon[2], FL_HIDDEN);
    u->shown_mode = 0; u->shown_play = 0;
#if MUSIC_HASH_PROBE
    u->hash_panel = mk_box(root,0,0,SCREEN_W,SCREEN_H,0,C_BLACK);
    l = mk_text(u->hash_panel,4,12,248,FT_SMALL,C_WHITE,ALIGN_CENTER,"Local hash probe"); lv_obj_clear_flag(l,FL_CLICKABLE);
    for (i=0; i<7u; i++) {
        u->hash_line[i] = mk_text(u->hash_panel,4,54+(i32)i*36,248,ROBOTO_MEDIUM(10),C_WHITE,ALIGN_CENTER,"");
        lv_obj_clear_flag(u->hash_line[i],FL_CLICKABLE);
    }
    l = mk_text(u->hash_panel,4,328,248,ROBOTO_MEDIUM(10),C_MUTED,ALIGN_CENTER,"Compare size and all hex"); lv_obj_clear_flag(l,FL_CLICKABLE);
    l = mk_text(u->hash_panel,4,362,248,ROBOTO_MEDIUM(10),C_MUTED,ALIGN_CENTER,"Swipe back to cancel"); lv_obj_clear_flag(l,FL_CLICKABLE);
    lv_obj_add_flag(u->hash_panel,FL_HIDDEN);
#endif
    ui_refresh(u);
    u->timer = lv_timer_create(ui_tick, u->own ? FG_TICK_MS : UI_TICK_MS, u);
    return u;
}
static int music_back(void *state) {
    Ui *u=(Ui *)state;
    if (u->bt_open) { if(u->sh) msvq_push(&u->sh->ui,MO_BT_CANCEL,0); u->bt_open=0; lv_obj_add_flag(u->bt_pop,FL_HIDDEN); return 1; }
#if MUSIC_HASH_PROBE
    if (u->hash_open) { if (u->sh) msvq_push(&u->sh->ui,MO_HASH_CANCEL,u->hash_request); u->hash_open=0; lv_obj_add_flag(u->hash_panel,FL_HIDDEN); return 1; }
#endif
    if (u->eq_open) { u->eq_open=0; lv_obj_add_flag(u->eq_pop,FL_HIDDEN); u->vol_until=lv_tick_get()+3000u; return 1; }
    if (u->vol_open) { u->vol_open=0; lv_obj_add_flag(u->vol_pop,FL_HIDDEN); return 1; }
    if (u->view!=UV_MENU) { u->view=u->view==UV_ARTIST?UV_ARTISTS:u->view==UV_PLAYLIST?UV_PLAYLISTS:UV_MENU; u->page=0; ui_rows(u); return 1; }
    if (u->browse_open) { u->browse_open=0; lv_obj_add_flag(u->browser,FL_HIDDEN); lv_obj_clear_flag(u->now,FL_HIDDEN); return 1; }
    return 0;
}
static void music_destroy(void *state) {
    Ui *u = (Ui *)state;
    if (!u) return;
    if(u->bt_open && u->sh) msvq_push(&u->sh->ui,MO_BT_CANCEL,0);
    lv_timer_del(u->timer);
#if MUSIC_HASH_PROBE
    if (u->hash_open && u->sh) msvq_push(&u->sh->ui,MO_HASH_CANCEL,u->hash_request);
#endif
    if (u->own && u->e) { eng_shutdown(u->e); app_free(u->e); }   /* the resident engine keeps running: */
    else if (u->e) ui_release(u);                                   /* it may park once its lease ends */
    if (u->eq_buf) app_free(u->eq_buf);
    app_free(u);
}
APP_EXPORT(music, "Music", 0, music_create, music_back, music_destroy)
