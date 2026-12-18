/* Tap and double-tap logic shared by the Photo app and the WhatsApp viewer (docs/photo-app.md). Freestanding, host-tested
   (watch/tests/tapzoom_test.c): no libc, no globals.
   A tap toggles the controls at once; the second tap of a double tap (within TZ_DTAP_MS of the first, no drag between) toggles them back
   and zooms: fully in (max) from any zoom below max, otherwise back to 1x. */
#ifndef FIT3_TAPZOOM_H
#define FIT3_TAPZOOM_H
#define TZ_DTAP_MS 400u
#define TZ_TAP_SLOP 12                          /* a press that moved more than this (|dx| + |dy|) was a drag, not a tap */
typedef struct { unsigned t, n; } TapState;
/* A release without drag at time now. Returns 1 when it completes a double tap (state cleared), else 0 (state remembers this tap). */
static __attribute__((unused)) int tz_tap(TapState *s, unsigned now) {
    if (s->n && now - s->t <= TZ_DTAP_MS) { s->n = 0; return 1; }
    s->n = 1; s->t = now; return 0;
}
/* A drag, or a release the app ignores, ends any pending first tap. */
static __attribute__((unused)) void tz_break(TapState *s) { s->n = 0; }
/* The zoom a double tap goes to: max when below it, else 1. */
static __attribute__((unused)) unsigned tz_target(unsigned z, unsigned max) { return z < max ? max : 1u; }
/* True when a move of (mx, my) since the press makes it a drag. */
static __attribute__((unused)) int tz_drag(int mx, int my) { return (mx < 0 ? -mx : mx) + (my < 0 ? -my : my) > TZ_TAP_SLOP; }
#endif
