#!/usr/bin/env python3
"""Emulator test of the GPS pin patch (watch/gps_pin/, docs/gps-pin-patch.md): the PATCHED package's real face builder (0x2c1dab24) and face update (0x2c1da72c) run in the pinned Unicorn/LVGL
emulator against a fake notice store. Checks: the pin is hidden with no GPS notice, visible when the companion's GPS record exists (as group head or as member), still hidden for the Home controls
record, for another app's "GPS" text, for a wrong type byte and in the AOD mode; with the arming flag (watch/armflag.h) not set to ARM_MAGIC no pin appears even past the gate; the notice mutex is balanced; the pixels drawn are green and sit where expected. The UNPATCHED image
(--reference) must have no extra child. Screenshots go to --out. Not covered: the real band (RTOS, real notice store layout beyond what watch/noticedump.h already confirmed there).

    python3 watch/gps_pin/gps_pin.py <stock-or-tile-package> build/gps-pin/out-pin.bin   (or watch/build_tile_package.py --gps-pin)
    CAPTURE_SCRIPT=watch/capture_gps_pin.py ./scripts/capture-watch --package build/gps-pin/out-tile-pin.bin --reference build/gps-pin/out-tile-nopin.bin --out build/screenshots/gps-pin
"""
import argparse, struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument("--package", type=Path, default=ROOT / "build/gps-pin/out-tile-pin.bin")
ap.add_argument("--reference", type=Path, default=ROOT / "build/gps-pin/out-tile-nopin.bin", help="the same package without the patch")
ap.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
ap.add_argument("--out", type=Path, default=ROOT / "build/screenshots/gps-pin")
args = ap.parse_args()
for part in ("src/emu", "src/firmware"): sys.path.insert(0, str(args.toolkit / part))
sys.path.insert(0, str(ROOT / "watch/gps_pin")); import gps_pin
import fwx, fw_emu
from PIL import Image
from screenshot import Screen
from probe_lvgl import A

args.out.mkdir(parents=True, exist_ok=True)
priv = ROOT / "build/watch-emulator-private"; priv.mkdir(parents=True, exist_ok=True)
FACE_PTR, STRUCT, HEAD, DOT_OFF = 0x20116298, 0x20116534, 0x20109d80, 0x24
GATE_MS = gps_pin.GATE_MINUTES * 60 * 1000            # uptime gate of pin_update; the clock it reads is the stock lv_tick_get (0x2c288ef4), faked here
ARM_FLAG_ADDR, ARM_MAGIC = gps_pin.ARM_FLAG_ADDR, gps_pin.ARM_MAGIC   # reset-cleared arming flag (watch/armflag.h): the emulator runs no reset copy, so the RAM word starts 0 (= the flash value, disarmed); tests arm it
LV_HEAP = (0x3c400000, 0x3cc00000)                   # LVGL objects made after boot (screen, face, dot, pin) come from here: inside the real PSRAM span [0x3c000000,0x3cf23820) that pin_update's CHKPTR accepts
PK = "dev.fit3.home"
HOME = (PK, "Fit 3 Link", "")
GPS = (PK, "GPS transmitting", "GPS transmitting")
checks = []
def check(ok, what):
    checks.append(ok); print("%s  %s" % ("ok  " if ok else "FAIL", what))


def boot(package, tag, clock=GATE_MS + 60000, flag=ARM_MAGIC):
    main = priv / ("main-%s.bin" % tag); main.write_bytes(fwx.components(package)[fwx.MAIN])
    s = Screen(str(main), "/nonexistent"); e = s.e; s.seed_txt()
    e.uc.mem_map(LV_HEAP[0], LV_HEAP[1] - LV_HEAP[0]); e.heap = LV_HEAP[0]; fw_emu.HEAP_END = LV_HEAP[1]   # the emulator's own bump heap (0x20400000..) is outside the band's RAM and would be rejected
    e.w32(ARM_FLAG_ADDR, flag)                                                                # the arming flag (armed unless a case says otherwise), set before the face is built
    locks = []
    e.hook(0x2c0eb2c8, lambda em: locks.append("L") or 0); e.hook(0x2c0eb2b4, lambda em: locks.append("U") or 0)
    unread = [0]; s.tick = clock                                                              # the uptime gate reads lv_tick_get, which Screen answers with s.tick (ms); shoot() advances it
    e.hook(0x2c0eb808, lambda em: unread[0]); e.hook(0x2c0e5fec, lambda em: 1); e.hook(0x2c15eac4, lambda em: 0); e.hook(0x2c2974f8, lambda em: 0)
    e.hook(0x2c0ea3c8, lambda em: (e.write(em.arg(1), bytes(em.arg(2))), 0)[1])              # settings read: zeros
    for a in (0x2c0eaca4, 0x2c0e7538, 0x2c0e3088, 0x2c0e65ac, 0x2c0e7ca8, 0x2c0e5f50, 0x2c0e6f0c, 0x2c1b29e6, 0x2c0e43ec, 0x2c0eaeec, 0x2c0eaf24, 0x2c0eae90): e.stub(a, 0)   # settings getters of the face: all off
    e.stub(0x2c1da520, 0)                                                                      # clock/status part of the face (time, battery): not needed here
    mem = {"top": 0x3cd30000}                                                                # nodes and records live in PSRAM on the band (0x3cd30bf8..), the list head in SRAM
    e.uc.mem_map(0x3cd30000, 0x1f4000)                                                            # PSRAM arena [0x3cd30000, 0x3cf24000): the emulator maps RAM only at 0x20000000
    def alloc(n):
        a = mem["top"]; mem["top"] += (n + 15) & ~15; e.write(a, bytes(n)); return a
    def mkrec(pkg, title, text, typ=0x23):
        r = alloc(0x5a8); e.write(r, bytes([typ, 1])); e.write(r + 0x524, pkg.encode() + b"\0"); e.write(r + 0x1b8, title.encode() + b"\0"); e.write(r + 0x25a, text.encode() + b"\0"); return r
    def groups(spec):                    # list of (head fields, [member fields]); fields = (package, title, text[, type])
        heads = []
        for hf, members in spec:
            h = mkrec(*hf); ms = [mkrec(*m) for m in members]
            e.w32(h + 0x588, len(ms)); e.w32(h + 0x598, ms[0] + 0x568 if ms else 0)
            for i, m in enumerate(ms): e.w32(m + 0x568 + 8, ms[(i + 1) % len(ms)] + 0x568); e.w32(m + 0x568 + 0x10, m)
            heads.append(h)
        e.w32(HEAD + 4, len(heads)); e.w32(HEAD + 0x14, heads and heads[0] + 0x568 or 0)
        for i, h in enumerate(heads): e.w32(h + 0x568 + 8, heads[(i + 1) % len(heads)] + 0x568); e.w32(h + 0x568 + 0x10, h)
    scr = e.call(A["obj_create"], 0); e.w32(0x20116530, scr); e.w32(STRUCT + 0x2c, 2)
    e.call(0x2c1dab24, scr, STRUCT, 0)                                                         # the face builder (pin_update runs inside it on the patched image)
    face = e.u32(FACE_PTR); dot = e.u32(face + DOT_OFF)
    kids = [e.u32(e.u32(e.u32(scr + 8)) + 4 * i) for i in range(e.u32(e.u32(scr + 8) + 4))]
    s.show(scr)
    return dict(s=s, e=e, scr=scr, face=face, dot=dot, kids=kids, locks=locks, unread=unread, groups=groups)


def shoot(r, name, spec, mode=None, tag=""):
    s, e = r["s"], r["e"]; r["groups"](spec); r["locks"].clear()
    if mode is not None: e.write(r["face"] + 0x2c, struct.pack("<h", mode))
    e.call(0x2c1da72c, 0)                                                                      # the 1 s tick path: face update(force=0)
    s.tick += 100; e.call(0x2c2782a8, r["scr"]); s.settle(6)
    path = args.out / (name + ".png"); s.png(str(path), scale=1)
    return path


def green_pixels(path):
    im = Image.open(path).convert("RGB"); n = 0
    for y in range(150, 190):
        for x in range(0, 40):
            R, G, B = im.getpixel((x, y))
            if G > 150 and R < 160 and B < 80: n += 1
    return n


# --- reference: the unpatched image has no pin object
ref = boot(args.reference, "reference")
# --- uptime gate: a patched face built and ticked while the clock is below the gate is the unpatched face; the pin appears only once the clock reaches it
gated = boot(args.package, "gated", clock=0)
check(len(gated["kids"]) == len(ref["kids"]), "gate closed at boot (0 ms): the patched face has the same %d children as the unpatched one" % len(ref["kids"]))
for t, nm in ((0, "0 s"), (1000, "1 s"), (5 * 60000, "5 min"), (GATE_MS - 1000, "19:59")):
    gated["s"].tick = t; p = shoot(gated, "0_gate_closed_%d" % t, [(GPS, [GPS])]); gk = [gated["e"].u32(gated["e"].u32(gated["e"].u32(gated["scr"] + 8)) + 4 * i) for i in range(gated["e"].u32(gated["e"].u32(gated["scr"] + 8) + 4))]
    check(len(gk) == len(ref["kids"]) and green_pixels(p) < 20 and gated["locks"].count("L") == 0, "uptime %-5s, GPS notice present: no pin object, no green pixels (%d), notice mutex untouched (%d locks)" % (nm, green_pixels(p), gated["locks"].count("L")))
gated["s"].tick = GATE_MS; p = shoot(gated, "0_gate_opens", [(GPS, [GPS])]); gk = [gated["e"].u32(gated["e"].u32(gated["e"].u32(gated["scr"] + 8)) + 4 * i) for i in range(gated["e"].u32(gated["e"].u32(gated["scr"] + 8) + 4))]
check(len(gk) == len(ref["kids"]) + 1 and green_pixels(p) > 100 and gated["locks"].count("L") == gated["locks"].count("U") > 0, "uptime 20:00 (gate open), GPS present: one pin created, visible (green px %d)" % green_pixels(p))
shoot(gated, "0_gate_opens_2", [(GPS, [GPS])]); gk2 = [gated["e"].u32(gated["e"].u32(gated["e"].u32(gated["scr"] + 8)) + 4 * i) for i in range(gated["e"].u32(gated["e"].u32(gated["scr"] + 8) + 4))]
check(len(gk2) == len(gk), "second tick after the gate opened: still one pin")
# --- arming flag: a DISARMED band (flag 0 = boot value, or any value but ARM_MAGIC) shows no pin even long past the gate; arming later lets the next update create it; disarming freezes it
nkids = lambda r: [r["e"].u32(r["e"].u32(r["e"].u32(r["scr"] + 8)) + 4 * i) for i in range(r["e"].u32(r["e"].u32(r["scr"] + 8) + 4))]
dis = boot(args.package, "disarmed", flag=0)
check(len(dis["kids"]) == len(ref["kids"]), "flag 0 (disarmed), gate open at boot: the patched face has the same %d children as the unpatched one" % len(ref["kids"]))
for v, nm in ((0, "0"), (0xffffffff, "ffffffff"), (ARM_MAGIC ^ 1, "magic^1"), (ARM_MAGIC ^ 0x80000000, "magic^bit31")):
    dis["e"].w32(ARM_FLAG_ADDR, v); dis["s"].tick = GATE_MS + 120000; p = shoot(dis, "0_disarmed_%s" % nm, [(GPS, [GPS])])
    check(len(nkids(dis)) == len(ref["kids"]) and green_pixels(p) < 20 and dis["locks"].count("L") == 0, "flag %-11s, gate open, GPS present: no pin object, no green pixels (%d), notice mutex untouched (%d locks)" % (nm, green_pixels(p), dis["locks"].count("L")))
dis["e"].w32(ARM_FLAG_ADDR, ARM_MAGIC); p = shoot(dis, "0_armed_later", [(GPS, [GPS])])
check(len(nkids(dis)) == len(ref["kids"]) + 1 and green_pixels(p) > 100, "armed afterwards (gate open, GPS present): next update creates one pin, visible (green px %d)" % green_pixels(p))
dis["e"].w32(ARM_FLAG_ADDR, 0); p = shoot(dis, "0_disarmed_again", [])
check(len(nkids(dis)) == len(ref["kids"]) + 1 and green_pixels(p) > 100 and dis["locks"].count("L") == 0, "disarmed again, GPS gone: pin frozen as it was (still visible, green px %d), no mutex (%d locks)" % (green_pixels(p), dis["locks"].count("L")))
dis["e"].w32(ARM_FLAG_ADDR, ARM_MAGIC); p = shoot(dis, "0_rearmed", [])
check(len(nkids(dis)) == len(ref["kids"]) + 1 and green_pixels(p) < 20, "armed again, GPS gone: pin hidden (green px %d), still one pin" % green_pixels(p))
i = ref["kids"].index(ref["dot"])
patched = boot(args.package, "patched")
check(len(patched["kids"]) == len(ref["kids"]) + 1, "patched face has exactly one more child than the unpatched face (%d vs %d)" % (len(patched["kids"]), len(ref["kids"])))
dot, kids = patched["dot"], patched["kids"]; e = patched["e"]
pin = kids[kids.index(dot) + 1]
check(e.u32(pin) == 0x2c388b94, "the extra child is an lv_img right after the notification dot")
lv = (patched["scr"], dot, pin, e.u32(patched["scr"] + 8), e.u32(e.u32(patched["scr"] + 8)))       # parent, dot, pin, spec_attr, children array: every LVGL pointer pin_update tests with CHKPTR
check(all(LV_HEAP[0] <= x < LV_HEAP[1] for x in lv), "parent/dot/pin/spec_attr/children array all in the band's PSRAM span (%s)" % " ".join("%#x" % x for x in lv))
check(((e.u32(pin + 0x1c) - e.u32(pin + 0x14) + 1) & 0xffffffff, e.u32(pin + 0x20) - e.u32(pin + 0x18) + 1) == (31, 31) and (e.u32(pin + 0x14), e.u32(pin + 0x18)) == (0xfffffffa, 151), "pin is 31x31 at (-6,151), 8 px left of the earlier x=2, 3px above the dot")
check(not e.u32(pin + 0x24) & 0x10, "pin is not clickable")
check(e.u32(pin + 0x24) & 1 == 1, "pin starts hidden")
hid = lambda: e.u32(pin + 0x24) & 1
paths = {}
def scenario(name, spec, want_visible, mode=None, label=None):
    p = shoot(patched, name, spec, mode); paths[name] = p
    g = green_pixels(p); L, U = patched["locks"].count("L"), patched["locks"].count("U")
    check((hid() == 0) == want_visible and (g > 100) == want_visible and L == U, "%-34s pin %s, green px %d, lock/unlock %d/%d" % (label or name, "visible" if not hid() else "hidden", g, L, U))
scenario("1_no_notice", [], False, label="no notice at all")
scenario("2_home_controls_only", [(HOME, [HOME])], False, label="Home controls record only")
scenario("3_gps_notice_present", [(HOME, [HOME]), (GPS, [GPS])], True, label="GPS record present (own group)")
scenario("4_gps_removed", [(HOME, [HOME])], False, label="GPS record removed again")
scenario("5_gps_member_of_home_group", [(HOME, [HOME, GPS])], True, label="GPS as member of the Home group")
scenario("6_other_app_gps_text", [(("com.other.chat", "GPS tracker", "GPS lost"), [("com.other.chat", "GPS tracker", "GPS lost")])], False, label="other app with GPS text")
scenario("7_gps_in_title_only", [((PK, "GPS transmitting", "Fit 3 Companion"), [(PK, "GPS transmitting", "Fit 3 Companion")])], True, label="companion, GPS in title only")
scenario("7b_gps_wrong_type", [((PK, "GPS transmitting", "x", 0x11), [(PK, "GPS transmitting", "x", 0x11)])], False, label="record type byte != 0x23")
scenario("7c_lowercase_gps", [((PK, "gps transmitting", "gps"), [(PK, "gps transmitting", "gps")])], False, label="lowercase gps")
patched["e"].write(patched["face"] + 0x2e, b"\x01")                                              # AOD-capable face flag
scenario("8_gps_but_aod_mode6", [(GPS, [GPS])], False, mode=6, label="GPS but AOD mode 6")
scenario("9_back_to_mode2", [(GPS, [GPS])], True, mode=2, label="GPS, mode 2 again")
patched["unread"][0] = 1
scenario("10_unread_dot_and_gps", [(GPS, [GPS])], True, label="unread dot and GPS together")
# the stock dot must be unaffected: same child order and the pin never takes its index
check(patched["kids"].index(dot) == ref["kids"].index(ref["dot"]), "notification dot keeps its child index")
print("%d/%d checks passed" % (sum(checks), len(checks)))
sys.exit(0 if all(checks) else 1)
