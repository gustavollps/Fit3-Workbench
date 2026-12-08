/* Sensor probe: reads the band's accelerometer and gyroscope through the firmware's own sensor
   subscription (docs/sensors.md) and shows the raw values. Experiment, not a product.

   Unattended timeline (so the band can lie face down on a table):
     0 s   shows the hub's sensor capability mask only (reads one RAM word, subscribes to nothing)
     8 s   accelerometer on (set_rate, subscribe) for 20 s
     30 s  gyroscope on for 20 s
     52 s  done
   A snapshot is written once per second to /user/probe.txt (read it back over Bluetooth).

   The sensor callback runs on the sensor-hub task: it may only store numbers. An app has no
   writable globals, so its mailbox is a `const volatile` array in the image, which lives in the
   heap block the hub loaded the app into (RAM); it is written through a cast. Floats are never
   computed on: their IEEE bits are converted to thousandths with integer code (no libgcc calls). */
#include "ui.h"
#include "tile_app.h"

#define keep_screen_on()          F(0x2c224f2c, void, (void))()
#define sensor_subscribe(id, cb)  F(0x2c0f036c, u32, (u32, void (*)(const u8 *), u32))(id, cb, 0)
#define sensor_unsubscribe(id, cb) F(0x2c0f03f0, u32, (u32, void (*)(const u8 *), u32))(id, cb, 0)
#define sensor_set_rate(id, v)    F(0x2c0f04a0, u32, (u32, u32, u32))(id, v, 0)
#define SENSOR_MASK               (*(volatile u32 *)0x20109f08)
#define PROBE_PATH "/user/probe.txt"

enum { SID_ACC = 0, SID_GYR = 1 };
enum { T_ACC_ON = 8000, T_ACC_OFF = 28000, T_GYR_ON = 30000, T_GYR_OFF = 50000, T_END = 52000 };

/* mailbox slots: per sensor 12 words (n, last x/y/z milli, last x/y/z float bits, sum x/y/z, max |v|) */
enum { MB_N = 0, MB_LAST = 1, MB_BITS = 4, MB_SUM = 7, MB_MAX = 10, MB_WORDS = 12 };
static const volatile u32 mailbox[2 * MB_WORDS + 1] __attribute__((section(".rodata.mailbox"))) = { 0x4d424f58u };
#define MBW(i) (*(volatile u32 *)&mailbox[i])

/* the screen font has no "=" or "|" glyph: labels use ":" and words */
/* IEEE-754 single bits -> thousandths, integer only; saturates at about +-2 million units */
static i32 milli(u32 bits) {
    u32 e = (bits >> 23) & 0xffu, m = (bits & 0x7fffffu) | 0x800000u, v;
    i32 ex = (i32)e - 127;
    if (e == 0 || ex < -10) v = 0;
    else if (ex > 20) v = 2000000000u;
    else if (ex >= 15) v = ((m >> 8) * 1000u) << (ex - 15);
    else { u32 sh = (u32)(15 - ex); v = (((m >> 8) * 1000u) + (1u << (sh - 1))) >> sh; }   /* (m / 2^23) * 2^ex * 1000 */
    return (bits >> 31) ? -(i32)v : (i32)v;
}

/* runs on the sensor-hub task: stores numbers only */
static void probe_cb(const u8 *s) {
    u32 id = s[0], base, k;
    if (id > SID_GYR) return;
    base = id * MB_WORDS;
    for (k = 0; k < 3; k++) {
        u32 bits = *(const u32 *)(s + 8 + 4 * k);
        i32 mv = milli(bits);
        u32 av = (u32)(mv < 0 ? -mv : mv);
        MBW(1 + base + MB_BITS + k) = bits;
        MBW(1 + base + MB_LAST + k) = (u32)mv;
        MBW(1 + base + MB_SUM + k) = MBW(1 + base + MB_SUM + k) + (u32)mv;
        if (av > MBW(1 + base + MB_MAX)) MBW(1 + base + MB_MAX) = av;
    }
    MBW(1 + base + MB_N) = MBW(1 + base + MB_N) + 1;
}

typedef struct {
    u32 t0, last_log, rc[2], acc_on, gyr_on, tried[2];
    lv_obj_t *l[9];
    char c[9][TXT_MAX];
    lv_timer_t *timer;
    char log[400];
} Probe;

static char *put_milli(char *b, i32 v) {
    u32 a = (u32)(v < 0 ? -v : v);
    *b++ = v < 0 ? '-' : '+'; b = putn(b, a / 1000u, 1); *b++ = '.'; return putn(b, a % 1000u, 3);
}
static char *put_hex(char *b, u32 v) { for (int i = 28; i >= 0; i -= 4) *b++ = "0123456789abcdef"[(v >> i) & 15u]; *b = 0; return b; }
static u32 isqrt(u32 v) { u32 r = 0, bit = 1u << 30; while (bit > v) bit >>= 2; while (bit) { if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; } return r; }
static u32 sensor_word(u32 id, u32 slot) { return MBW(1 + id * MB_WORDS + slot); }

static void probe_stop(Probe *p, u32 id) {
    u32 *on = id == SID_ACC ? &p->acc_on : &p->gyr_on;
    if (!*on) return;
    *on = 0; sensor_unsubscribe(id, probe_cb);
}
static void probe_start(Probe *p, u32 id) {
    u32 bit = 1u << id, mask = SENSOR_MASK;
    if (!(mask & 0x80000000u) || !(mask & bit)) { p->rc[id] = 0xfffffffeu; return; }   /* hub does not (yet) report it: try again on the next tick */
    p->tried[id] = 1;
    sensor_set_rate(id, 100);
    p->rc[id] = sensor_subscribe(id, probe_cb);
    if (p->rc[id] == 0) { if (id == SID_ACC) p->acc_on = 1; else p->gyr_on = 1; }
}

static void probe_log(Probe *p, u32 t) {
    char *b = p->log;
    b = put(b, "t="); b = putn(b, t / 1000u, 1); b = put(b, " mask="); b = put_hex(b, SENSOR_MASK);
    for (u32 id = 0; id < 2; id++) {
        b = put(b, id ? "\ngyr rc=" : "\nacc rc="); b = putn(b, p->rc[id], 1);
        b = put(b, " n="); b = putn(b, sensor_word(id, MB_N), 1);
        b = put(b, " bits="); for (u32 k = 0; k < 3; k++) { b = put_hex(b, sensor_word(id, MB_BITS + k)); *b++ = ' '; }
        b = put(b, "last="); for (u32 k = 0; k < 3; k++) { b = put_milli(b, (i32)sensor_word(id, MB_LAST + k)); *b++ = ' '; }
        b = put(b, "sum="); for (u32 k = 0; k < 3; k++) { b = put_milli(b, (i32)sensor_word(id, MB_SUM + k)); *b++ = ' '; }
        b = put(b, "max="); b = putn(b, sensor_word(id, MB_MAX), 1);
    }
    *b++ = '\n';
    blob_save(PROBE_PATH, p->log, (u32)(b - p->log));
}

static void probe_tick(lv_timer_t *tm) {
    Probe *p = (Probe *)timer_user_data(tm);
    u32 now = lv_tick_get(), t = now - p->t0, i; char b[TXT_MAX], *q;
    keep_screen_on();
    if (t >= T_ACC_ON && t < T_ACC_OFF && !p->acc_on && !p->tried[0]) probe_start(p, SID_ACC);
    if (t >= T_ACC_OFF) probe_stop(p, SID_ACC);
    if (t >= T_GYR_ON && t < T_GYR_OFF && !p->gyr_on && !p->tried[1]) probe_start(p, SID_GYR);
    if (t >= T_GYR_OFF) probe_stop(p, SID_GYR);
    q = put(b, "mask "); put_hex(q, SENSOR_MASK); set_txt(p->l[1], p->c[1], b);
    if (t < T_ACC_ON) { q = put(b, "start in "); putn(q, (T_ACC_ON - t) / 1000u + 1, 1); }
    else if (t < T_GYR_ON) put(b, p->acc_on ? "accelerometer on" : "accel not started");
    else if (t < T_END) put(b, p->gyr_on ? "gyroscope on" : "gyro not started");
    else put(b, "done");
    set_txt(p->l[2], p->c[2], b);
    for (i = 0; i < 2; i++) {
        u32 n = sensor_word(i, MB_N), k = 3 + i * 3; i32 x = (i32)sensor_word(i, MB_LAST), y = (i32)sensor_word(i, MB_LAST + 1), z = (i32)sensor_word(i, MB_LAST + 2);
        q = put(b, i ? "Gyro n:" : "Accel n:"); putn(q, n, 1); set_txt(p->l[k], p->c[k], b);
        q = put(b, "x"); q = put_milli(q, x); q = put(q, " y"); put_milli(q, y); set_txt(p->l[k + 1], p->c[k + 1], b);
        q = put(b, "z"); q = put_milli(q, z);
        if (!i) { i32 cx = x > 30000 ? 30000 : x < -30000 ? -30000 : x, cy = y > 30000 ? 30000 : y < -30000 ? -30000 : y, cz = z > 30000 ? 30000 : z < -30000 ? -30000 : z; u32 m = isqrt((u32)(cx * cx) + (u32)(cy * cy) + (u32)(cz * cz)); q = put(q, " g"); q = putn(q, m / 1000u, 1); *q++ = '.'; putn(q, m % 1000u, 3); }
        set_txt(p->l[k + 2], p->c[k + 2], b);
    }
    if (now - p->last_log >= 1000u) { p->last_log = now; probe_log(p, t); }
}

static void *probe_create(lv_obj_t *root) {
    Probe *p = (Probe *)app_malloc(sizeof(Probe));
    if (!p) return 0;
    fill8(p, 0, sizeof(Probe));
    root = tile_root(root);
    for (u32 i = 0; i <= 2 * MB_WORDS; i++) MBW(i) = 0;
    MBW(0) = 0x4d424f58u;
    mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Sensor probe");
    for (u32 i = 1; i < 9; i++) p->l[i] = mk_text(root, 4, 6 + (i32)i * 40, 248, FT_SMALL, i == 2 ? C_A : C_WHITE, ALIGN_LEFT, "-");
    p->t0 = lv_tick_get(); p->last_log = p->t0;
    p->timer = lv_timer_create(probe_tick, 100, p);
    probe_tick(p->timer);
    return p;
}
static int probe_back(void *state) { (void)state; return 0; }
static void probe_destroy(void *state) {
    Probe *p = (Probe *)state; u32 t;
    if (!p) return;
    if (p->timer) lv_timer_del(p->timer);
    probe_stop(p, SID_ACC); probe_stop(p, SID_GYR);
    t = lv_tick_get(); while (lv_tick_get() - t < 30u) { }      /* let a callback that was running finish before the code is freed */
    app_free(p);
}
APP_EXPORT(sensor_probe, "Sensor probe", 0, probe_create, probe_back, probe_destroy)
