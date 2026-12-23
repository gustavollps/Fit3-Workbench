#ifndef FIT3_GESTURELOG_H
#define FIT3_GESTURELOG_H
/* gesturelog.h: the recording file of the Gesture probe (docs/gestures.md "Recording file"). Shared by the app and its host test;
   watch/gesture_report.py reads the same layout. Little endian, one fixed path, rewritten whole, capped by the arrays below. */
#define GL_PATH "/user/gesture.bin"
#define GL_MAGIC 0x324c5347u             /* "GSL2": both sensors in one sample pool */
#define GL_GYRO 0x8000u                  /* GlSample.ms: this is a gyroscope sample */
#define GL_TURN_MUL 16u                  /* gyroscope samples: 1/16 rad/s (docs/sensors.md) */
#define GL_TAKES 32u
#define GL_SAMPLES 20480u                /* 160 KiB: about 100 s of both sensors at 100 Hz */
typedef struct { unsigned magic, takes, samples, mask, pad[4]; } GlHead;
typedef struct {
    unsigned char label, flags;          /* flags: GL_PARTIAL, GL_FULL */
    unsigned short rate;                 /* requested Hz */
    unsigned first, n;                   /* samples of this take, both sensors in the order they came */
    unsigned dur_ms;                     /* time actually recorded */
    unsigned ui_ticks;                   /* 50 ms screen-task ticks seen meanwhile: far below dur/50 means the screen was off */
    unsigned bursts, peak, turn;          /* live detector (watch/gesture.h) at the requested rate; peak in 0.01 m/s^2; turn: strongest rotation in the gyroscope's unit */
} GlTake;
typedef struct { short x, y, z; unsigned short ms; } GlSample;      /* accelerometer: 0.01 m/s^2; ms since the take started when the sample ARRIVED (the hub sends batches), below 32768, plus GL_GYRO */
typedef struct { GlHead h; GlTake t[GL_TAKES]; GlSample s[GL_SAMPLES]; } GlFile;
typedef char gl_size_check[(sizeof(GlHead) == 32 && sizeof(GlTake) == 32 && sizeof(GlSample) == 8) ? 1 : -1];
enum { GL_PARTIAL = 1, GL_FULL = 2 };
enum { GL_PUNCH2, GL_SHAKE3, GL_TWIST2, GL_FLICK, GL_EXERCISE, GL_WALK, GL_DARK, GL_RATES, GL_LABELS };
static unsigned gl_bytes(const GlFile *f) { return (unsigned)(sizeof(GlHead) + sizeof(f->t)) + f->h.samples * (unsigned)sizeof(GlSample); }
/* Is a loaded header usable? `got` = bytes read from the file. */
static int gl_valid(const GlFile *f, unsigned got) {
    unsigned i, next = 0;
    if (got < sizeof(GlHead) + sizeof(f->t) || f->h.magic != GL_MAGIC || f->h.takes > GL_TAKES || f->h.samples > GL_SAMPLES || got < gl_bytes(f)) return 0;
    for (i = 0; i < f->h.takes; i++) {
        if (f->t[i].label >= GL_LABELS || f->t[i].first != next || f->t[i].n > f->h.samples - next) return 0;
        next += f->t[i].n;
    }
    return next == f->h.samples;
}
#endif
