/* enginepolicy.h: small pure decisions of the Music engine (music_app.c) that need a host test because the engine itself only runs on the band
   (docs/music-opus.md "Opus playback", "Failure behaviour"). No firmware calls, no libc, no allocation; times are in engine milliseconds
   (lv_tick_get differences, which is what eng_step measures; osDelay's own unit is not milliseconds, see music_app.c eng_thread). */
#ifndef ENGINEPOLICY_H
#define ENGINEPOLICY_H
#include <stdint.h>

/* ---- engine thread stack (S5): the Opus decode needs the big one, SBC pass-through does not ---- */
#define THREAD_STACK_SBC 0x1800u      /* 6 KiB, the stack of the SBC-only engine */
#define THREAD_STACK_OPUS 0x6000u     /* 24 KiB: benchmark peak 15.3 KiB (docs/music-opus.md) plus the engine's frames and margin; only when the plugin file exists at resident start */
/* the stack to create the thread with: the big one only if the plugin file opened */
static inline uint32_t ep_stack_for(int plugin_present) { return plugin_present ? THREAD_STACK_OPUS : THREAD_STACK_SBC; }
/* the engine decodes only on the big stack (a plugin pushed after the thread started needs a band restart) */
static inline int ep_may_decode(uint32_t stack_bytes) { return stack_bytes >= THREAD_STACK_OPUS; }

/* ---- the pump pacer thread (resident mode; docs/music-app.md "Background player"): the one poster of bt_pump once it runs ---- */
#define THREAD_PRIO_PACER 45          /* above the stock GUI thread (41) so a screen on/off redraw cannot starve it, below the BT thread (46) that runs bt_pump; it does microseconds of work and no I/O, unlike the engine (music_app.c THREAD_PRIO, 42) */
#define THREAD_STACK_PACER 0x1000u    /* 4 KiB (as the stock bt thread; a 2 KiB estimate from the decompiled bt_call leaves no margin for the assert/log path of a full queue): the thread only reads Engine fields and calls bt_call (mail alloc + put in ROM RTOS, small frames) and osDelay; inference from the decompiled stock bt_call, not measured */
#define EP_PACE_RUN_MS 10u            /* connecting, streaming, a close in progress or deferred closes to run */
#define EP_PACE_PAUSED_MS 100u
#define EP_PACE_IDLE_MS 100u
/* bt_pump is wanted while the stream is connecting, streaming or paused (`active`), a close is pending, or deferred channel closes wait for the BT thread */
static inline int ep_pump_wanted(int active, int close_pending, int reap_any) { return active || close_pending || reap_any; }
/* post only when wanted and no bt_pump is queued (bt_call asserts when the BT thread's queue is full) */
static inline int ep_pump_post(int wanted, int pump_posted) { return wanted && !pump_posted; }
/* the engine's pump_kick posts only while no pacer thread runs (the pacer is then the single poster) */
static inline int ep_kick_posts(int pacer_on, int wanted, int pump_posted) { return !pacer_on && ep_pump_post(wanted, pump_posted); }
/* the pacer's sleep in ms (the caller multiplies by dly_per_ms: osDelay's unit is not ms): `fast` = connecting or streaming */
static inline uint32_t ep_pacer_period_ms(int fast, int paused, int close_pending, int reap_any) {
    return fast || close_pending || reap_any ? EP_PACE_RUN_MS : paused ? EP_PACE_PAUSED_MS : EP_PACE_IDLE_MS;
}

/* The pacer must never spin: a priority-45 thread whose sleep returns early starves the GUI (the engine's one-time dly_calibrate, taken while the GUI builds a screen, can come out far too small; the engine thread itself keeps that calibration).
   So the pacer times each sleep (`got_ms` of lv_tick_get against `want_ms`) and corrects its units-per-ms: doubled when the sleep was under half the wanted time, halved when over twice. */
#define EP_PACER_UNITS_MAX (1u << 17)
static inline uint32_t ep_pacer_adapt(uint32_t units, uint32_t got_ms, uint32_t want_ms) {
    if (got_ms * 2u < want_ms) return units >= EP_PACER_UNITS_MAX ? EP_PACER_UNITS_MAX : units * 2u;
    if (got_ms > want_ms * 2u) return units > 1u ? units / 2u : 1u;
    return units;
}

/* Library work must not run while audio or teardown owns the engine. */
static inline int ep_library_idle(int player_idle, int link_idle, int busy) { return player_idle && link_idle && !busy; }

/* ---- reconnect after a change of stream group (S2, S3) ---- */
#define EP_RECONN_DELAY_MS 400u       /* settle time after the old session is IDLE and its deferred channel closes have run (reap_now): the stack frees the fixed local CIDs asynchronously */
/* The wait: `down` = the old session is IDLE or FAILED and its close is finished; `closes_done` = no deferred channel close is queued (reap_any clear).
   Returns 1 once both have held for EP_RECONN_DELAY_MS in a row; any interruption restarts the wait. */
static inline int ep_reconn_ready(uint32_t *waited_ms, int down, int closes_done, uint32_t elapsed_ms) {
    if (!down || !closes_done) { *waited_ms = 0; return 0; }
    if (*waited_ms < EP_RECONN_DELAY_MS) *waited_ms += elapsed_ms;
    return *waited_ms >= EP_RECONN_DELAY_MS;
}
/* The BT thread counts the sessions it has started (bt_connect); the engine notes the count it waits for when it posts a connect. Until the BT thread has run it, the AVDTP state
   still shows the OLD session (a stale AS_FAILED must not fail the new connect). 1 = still waiting for the BT thread. */
static inline int ep_session_pending(uint32_t started, uint32_t await) { return (int32_t)(started - await) < 0; }
static inline int ep_discovery_idle(int player_idle,int link_idle,int close_pending,int reconnect,int reaping,int seeking,uint32_t started,uint32_t await) {
    return ep_library_idle(player_idle,link_idle,close_pending || reconnect || reaping || seeking) && !ep_session_pending(started,await);
}

/* Switching waits for discovery and the old audio session to settle. */
static inline unsigned ep_bt_switch_state(int discovery_safe,int failed,int audio_idle,uint32_t elapsed,uint32_t timeout) {
    if(failed || elapsed>timeout) return 2u;
    return discovery_safe && audio_idle ? 1u : 0u;
}

/* ---- a list that never plays (S4): bound the loop of track ends that sent nothing ---- */
#define EP_EMPTY_RUN_MAX 4u           /* consecutive track ends with zero SBC frames sent before the player stops with a notice */
/* A track ended after `frames_sent` frames. Returns 1 when the player must stop (EP_EMPTY_RUN_MAX empty ends in a row), else 0. */
static inline int ep_track_end(uint32_t *empty_run, uint32_t frames_sent) {
    if (frames_sent) { *empty_run = 0; return 0; }
    if (*empty_run < 0xFFFFu) (*empty_run)++;
    return *empty_run >= EP_EMPTY_RUN_MAX;
}
#endif
