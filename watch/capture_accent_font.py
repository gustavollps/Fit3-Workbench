#!/usr/bin/env python3
"""Emulator test of the reply keyboard's accent fonts (watch/accent_font.h, docs/kbd-font.md) through the emulator-only Accent demo app (watch/accent_demo.c). Same harness as capture_seq_probe.py.

    CAPTURE_SCRIPT=watch/capture_accent_font.py ./scripts/capture-watch --out /workspace/build/accent-font

Checks: the app's two heap fonts carry the slot fonts (FT_SMALL, FT_BTN) as lv_font_t.fallback; the firmware's own lv_font_get_glyph_dsc_fmt_txt finds every accent in them and no ASCII
character (so LVGL takes ASCII from the fallback); ASCII drawn through the accent font is pixel-identical to the slot font alone (cropped to the ink); the accented rows differ from the
slot-only row. Writes accent-font.png. The slot fonts are the emulator's language-pack substitutes, whose own fallback is build/band-fonts/FONT_ROBOTO_22_GBK_en.bin when present
(docs/watch-emulator.md, "Fonts"): the ASCII glyphs are therefore NOT the band's MEDIUM slot fonts. Never flashes a band."""
import struct, subprocess
from emu_harness import ROOT, APP_HEAP, BAND_FONT, Harness, make_parser, prepare, hub_virtual, children
parser = make_parser(__doc__)
args = parser.parse_args()
env = prepare(args)
output = env.output
from probe_lvgl import A
from rig import Rig

DEMO_F3X = ROOT / "build/accent/accent_demo.f3x"
DEMO_F3X.parent.mkdir(parents=True, exist_ok=True)
subprocess.run(["python3", "-I", str(ROOT / "watch/f3x_builder.py"), str(ROOT / "watch/accent_demo.c"), str(DEMO_F3X), "--name", "Accent demo", "--icon-kind", "hub"], check=True)
subprocess.run(["python3", "-I", str(ROOT / "watch/f3x_builder.py"), "--check", str(DEMO_F3X)], check=True)
DEMO, ASCII = "não você coração É", "nao voce coracao E"
ACCENTS = "áàâãçéêíóôõúÁÀÂÃÇÉÊÍÓÔÕÚ"
GET_GLYPH_DSC = 0x2c288d71                                                    # lv_font_get_glyph_dsc_fmt_txt (mkfont.py docstring)

class Capture(Harness):
    def __init__(self):
        v = hub_virtual(args); v["/user/hub/a%02d.f3x" % (len(v))] = DEMO_F3X.read_bytes()
        super().__init__(env, v)

s = Capture(); e = s.e; loaded = s.boot_fonts()
print("band font fallback:", "present (%s)" % BAND_FONT.name if BAND_FONT.is_file() else "ABSENT: missing glyphs are placeholder boxes", flush=True)
hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [Rig.alltext(s, row) for row in rows]
assert ["Accent demo"] in names, names
for item in rows: e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index(["Accent demo"])]
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
argument = s.opens[-1][2]
record = 0x200fb4e4 + 0x10 * 0x30
app = e.call(e.u32(record + 0x1c) & ~1, argument)
e.w32(record + 0x10, app)
e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
s.show(app); e.call(0x2c2782a8, app); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000)
im = s.png(str(output / "accent-font.png"), scale=1)
print("Captured", output / "accent-font.png", flush=True)
res = []
def ok(name, cond, obs=""):
    res.append(bool(cond)); print("%s %s %s" % ("PASS" if cond else "FAIL", name, "" if cond else obs), flush=True)

# 1. the heap copies: the two words get_glyph_dsc/get_glyph_bitmap of the generated font, followed at +0x18 by a slot font pointer. The const fonts themselves need not exist in the
#    image (the compiler folds their fields into ad_create's literal pool), so a match whose +0x18 is not a slot font is not a font and is left out.
slot24, slot28 = e.u32(0x2010b0e0 + 4 * 8), e.u32(0x2010b0e0 + 4 * 7)
print("slot fonts: FT_SMALL %#x, FT_BTN %#x%s" % (slot24, slot28, " (the same emulator substitute: no 28 px language-pack font)" if slot24 == slot28 else ""), flush=True)
mem = e.read(APP_HEAP, 0x200000); sig = struct.pack("<II", GET_GLYPH_DSC, 0x2c288b9d); found = {}; i = mem.find(sig)
while i >= 0:
    if i % 4 == 0: found[APP_HEAP + i] = struct.unpack_from("<I", mem, i + 0x18)[0]
    i = mem.find(sig, i + 4)
copies = {a: fb for a, fb in found.items() if fb in (slot24, slot28)}
ok("two heap fonts with fallback FT_SMALL and FT_BTN", sorted(copies.values()) == sorted([slot24, slot28]), {hex(a): hex(f) for a, f in found.items()})

# 2. the firmware's glyph lookup on the heap copies: accents found, ASCII not (LVGL then asks the fallback, which has it)
dsc = e.alloc(64)
def has(font, ch): e.write(dsc, bytes(64)); return bool(e.call(GET_GLYPH_DSC, font, dsc, ord(ch), 0) & 0xff)
for a, fb in copies.items():
    ok("[font %#x] every accent is found by lv_font_get_glyph_dsc_fmt_txt" % a, all(has(a, c) for c in ACCENTS), [c for c in ACCENTS if not has(a, c)])
    ok("[font %#x] no ASCII letter of the demo is found (they go to the fallback)" % a, not any(has(a, c) for c in set(ASCII)), [c for c in set(ASCII) if has(a, c)])
    slot_has = lambda c: bool(e.call(e.u32(fb) | 1, fb, dsc, ord(c), 0) & 0xff)
    ok("[font %#x] its fallback answers the demo's ASCII letters" % a, all(slot_has(c) for c in set(ASCII) - {" "}), [c for c in set(ASCII) if not slot_has(c)])

# 3. pixels: ASCII through the accent font == slot font alone (ink cropped: the merged line box shifts it vertically); accent rows differ from the slot-only row
labels = {}
for o in Rig.labels(s, app): labels.setdefault(Rig.text(s, o), []).append(o)
def ink(o):
    x1, y1, x2, y2 = (e.i32(o + 0x14 + 4 * k) for k in range(4))
    c = im.crop((x1, y1, x2 + 1, y2 + 1)); bb = c.convert("L").point(lambda v: 255 if v > 8 else 0).getbbox()
    return c.crop(bb) if bb else None
a_slot, a_acc = [ink(o) for o in labels[ASCII]]
ok("ASCII drawn through the accent font is pixel-identical to the slot font", a_slot is not None and a_acc is not None and a_slot.tobytes() == a_acc.tobytes() and a_slot.size == a_acc.size,
   (a_slot and a_slot.size, a_acc and a_acc.size))
d_slot, d24, d28 = [ink(o) for o in labels[DEMO.encode().decode("latin1")]]          # e.cstr decodes latin1
ok("the accented rows differ from the slot-only row", d24 is not None and d28 is not None and d24.tobytes() != d_slot.tobytes() and d24.size != d28.size, (d_slot.size, d24.size, d28.size))
ok("accented row 24 is taller than the ASCII row (accents above the cap height)", d24.size[1] > a_acc.size[1], (d24.size, a_acc.size))
s.assert_clean()
print("%d/%d passed" % (sum(res), len(res)))
raise SystemExit(0 if all(res) else 1)
