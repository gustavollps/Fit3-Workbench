/* Camera Remote: the stock firmware's phone-camera protocol (PROTO_CAM), reused by the Photo app (docs/camera-remote.md).
   Firmware R390XXU0AZA3. Every address below is from disassembly of the stock image (docs/camera-remote.md has the evidence);
   none of these calls was made on a band yet (docs/status.md).

   Band to phone (each builds a PROTO_CAM payload in a fresh heap buffer and queues it on protocol 0x17 through 0x2c10cbcc,
   which drops it when the phone link is down; no window state is read):
     0x2c119b1c()   [0x01]          "launch": open the camera on the phone (stock: when window 0x47 opens, and "Reopen")
     0x2c119b68()   [0x02]          "take": the shutter (stock: the shutter button, at once or when its timer ran out)
     0x2c119cb4()   [0x06]          "close" (stock: destroy of window 0x47)
     0x2c119e58(1)  [0x4b,0x0d,1]   acknowledgements the stock window's handler sends for phone messages 0x0b, 0x0c, 0x0d
     0x2c119eb0(1)  [0x4c,0x0e,1]   (see cr_decode)
     0x2c119f08(1)  [0x4d,0x0f,1]
   Phone to band: the protocol layer (0x2c119f64) decodes PROTO_CAM payloads and publishes two bytes on data topic 6
   (CAMERA_CTRL_SID) with 0x2c0cb860. Subscribers (0x2c0cb698 subscribe, 0x2c0cb72c unsubscribe, topic id and callback) are called
   with a pointer to the two bytes from the window manager's loop on the UI task (0x2c2274c0 -> 0x2c0cb63c), with the topic's lock held:
   a callback must not subscribe or unsubscribe. The callback gets no user pointer.
   The shutter has no answer: nothing on the band side reports that a picture was taken or saved, and no thumbnail comes back. */
#ifndef FIT3_CAMREMOTE_H
#define FIT3_CAMREMOTE_H

typedef unsigned char cr_u8; typedef unsigned int cr_u32;
#define CR_FN static __attribute__((unused))

/* the stock timer choices (window 0x47's table at RAM 0x200fad74, byte +9 of each 20-byte entry; texts 0x14f, 0x14c, 0x14d, 0x14e) */
#define CR_TIMERS 4u
CR_FN cr_u32 cr_timer_s(cr_u32 i) { return i == 1u ? 3u : i == 2u ? 5u : i == 3u ? 10u : 0u; }
#define CR_TIMER_DEFAULT 1u                    /* 3 s: the stock default after boot and after each close (0x2c2047f0) */

/* What a topic-6 message means, exactly as the stock handler 0x2c2043c4 reads it. *phone is its "phone state" (0 at open;
   1 and 2 come from messages with low bits 1 and 2). *ack: 0, or which acknowledgement the stock handler sends (CR_ACK_*). */
enum { CR_EV_NONE = 0, CR_EV_READY, CR_EV_LOCKED, CR_EV_CLOSED, CR_EV_FAILED };
enum { CR_ACK_NONE = 0, CR_ACK_0E, CR_ACK_0D, CR_ACK_0F };
CR_FN cr_u32 cr_decode(const cr_u8 *m, cr_u32 *phone, cr_u32 *ack, cr_u32 launching) {
    cr_u32 m0 = m[0], m1 = m[1], low = m0 & 7u, s;
    *ack = CR_ACK_NONE;
    if (low == 1u) { *phone = 1; return CR_EV_NONE; }
    if (low == 2u) { *phone = 2; return CR_EV_LOCKED; }          /* stock state 3: "Open your phone to control its camera." */
    if (*phone > 1u) return *phone == 2u ? CR_EV_LOCKED : CR_EV_NONE;
    s = m1 & 3u;
    if (s == 1u) { *ack = CR_ACK_0E; return CR_EV_READY; }
    if (s == 2u) { *ack = CR_ACK_0D; return CR_EV_READY; }
    if (s == 3u) { *ack = CR_ACK_0F; return CR_EV_NONE; }
    if (m1 & 0x0cu) return CR_EV_NONE;
    if (m0 & 0x40u) return (m0 & 0x20u) || launching ? CR_EV_NONE : CR_EV_CLOSED;   /* stock state 4, ignored while launching (state 7) */
    s = m0 & 0x18u;
    if (s == 0x08u) return CR_EV_READY;                          /* stock state 1: the shutter screen */
    return s == 0x18u ? CR_EV_NONE : CR_EV_FAILED;               /* 0 and 0x10: stock state 5, "Can't open Camera. Check your phone." */
}

#ifdef F3_UI_H
#define CR_TOPIC 6u
#define cr_fw_launch()        F(0x2c119b1c, void, (void))()
#define cr_fw_take()          F(0x2c119b68, void, (void))()
#define cr_fw_close()         F(0x2c119cb4, void, (void))()
#define cr_fw_ack_0d()        F(0x2c119e58, void, (u32))(1)
#define cr_fw_ack_0e()        F(0x2c119eb0, void, (u32))(1)
#define cr_fw_ack_0f()        F(0x2c119f08, void, (u32))(1)
#define cr_fw_subscribe(cb)   F(0x2c0cb698, u32, (u32, void (*)(const u8 *)))(CR_TOPIC, cb)
#define cr_fw_unsubscribe(cb) F(0x2c0cb72c, u32, (u32, void (*)(const u8 *)))(CR_TOPIC, cb)
#define cr_fw_buzz()          F(0x2c142584, void, (u32, u32))(1, 0)   /* the stock shutter's vibration (motor_once_ctrl when vibration is on) */
CR_FN void cr_send_ack(cr_u32 ack) {
    if (ack == CR_ACK_0E) cr_fw_ack_0e(); else if (ack == CR_ACK_0D) cr_fw_ack_0d(); else if (ack == CR_ACK_0F) cr_fw_ack_0f();
}
#endif
#endif
