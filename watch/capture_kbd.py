#!/usr/bin/env python3
"""Emulator test of the Keyboard app (watch/kbd_app.c, docs/kbd-app.md) hosted by the "Write reply" glue (watch/reply_host.c) of the tile package, as capture_reply.py does with the stub.

    CAPTURE_SCRIPT=watch/capture_kbd.py ./scripts/capture-watch --out /workspace/build/capture-kbd

Opens the app from the stock Reply page with /user/kbd.cfg selecting slot 5, once with /user/appdata/kbd/ptbr.dic (build/kbd_ptbr.dic, watch/make_kbd_dict.py) in the emulated file system and once
without, and once with no ReplyCtx (the app's create on a plain screen). Taps and swipes go to the key surface as LVGL events with the touch point answered by a hook on lv_indev_get_point.
Checks: the dictionary loads; "nao" typed lower case offers "não", the chip replaces the word, "não sei" reaches the reply sender as UTF-8 with the notice's seq_id; a swipe over
o-b-r-i-g-a-d-o types "obrigado"; T9 starts as multi-tap (6,6 -> "n", n-a-o offers "não"), the "Predict" chip loads the T9 table and 6-2-6 shows "não"; Aa cycles to the
symbols page; the language chip switches to /user/appdata/kbd/en.dic, writes /user/appdata/kbd/lang.cfg and the next window opens in English; with only one language installed the chip
shows it and does not switch, and a saved language that is not installed falls back to an installed one; without any dictionary there are no word chips and Send still submits; without a ReplyCtx Send sends nothing;
the first open creates the missing app data folder with one mkdir_p and later opens do not call it again.
Search cost: lv_tick_get only moves when this script moves it, so the app's own "Search N ms" reads 0 here. The script counts the instructions executed inside the app image (the app heap)
while a search runs instead; that is not band time (the band's clock is not documented). Not modelled: the real window manager, the phone, the RTOS, the band's file speed. Never flashes a band."""
import struct, subprocess, zlib
from emu_harness import ROOT, APP_HEAP, APP_HEAP_END, Harness, make_parser, prepare, children
parser = make_parser(__doc__, hub_options=False)
args = parser.parse_args()
env = prepare(args, kind="tile", tile_flags=("--reply-keyboard-hook",))
output = env.output
from rig import Rig, A, HIDDEN, bl_target
from unicorn import UC_HOOK_CODE

KBD = ROOT / "build/watch/kbd_app.f3x"
DIC = ROOT / "build/kbd_ptbr.dic"
if not DIC.is_file(): subprocess.run(["python3", "-I", str(ROOT / "watch/make_kbd_dict.py")], check=True)
DIC_EN = ROOT / "build/kbd_en.dic"
if not DIC_EN.is_file(): subprocess.run(["python3", "-I", str(ROOT / "watch/make_kbd_dict.py"), "--quiet", "--lang", "en", "--out", str(DIC_EN)], check=True)
SITE_MAIN, RH_ID = 0x2c1d0f92, 0x9c
REC = 0x200fb4e4 + RH_ID * 0x30
SCREEN_PTR = 0x201160a0
CFG_PATH, SLOT, SLOT_PATH, DIC_PATH = "/user/kbd.cfg", 5, "/user/hub/a05.f3x", "/user/appdata/kbd/ptbr.dic"
DIC_EN_PATH, LANG_PATH = "/user/appdata/kbd/en.dic", "/user/appdata/kbd/lang.cfg"
H_APP, H_ST = 20, 24                                                          # ReplyHost: app, st
K_SURF, K_TXT, K_DIAG, K_TIMER = 8, 16, 20, 28                                # Kb (kbd_app.c): ctx, root, surf, view, txt, diag, count, timer
TOP = 176                                                                     # the key surface's top on the screen (kbd_app.c KB_SURF_H)

kbd = KBD.read_bytes(); hcrc = struct.unpack_from("<I", kbd, 24)[0]
image_size = len(kbd)
def cfg(slot, h):
    b = b"KBD1" + bytes([slot]) + b"\0\0\0" + struct.pack("<I", h); return b + struct.pack("<I", zlib.crc32(b))

class Capture(Harness):
    opens = []; dic_read = 0
    def file_open(self, em):
        r = super().file_open(em); self.opens.append((self.e.cstr(em.arg(0)), r)); return r
    def file_read(self, em):
        r = super().file_read(em)
        if self.fd.get(em.arg(0)) and self.fd[em.arg(0)].path == DIC_PATH: self.dic_read += r
        return r
    def __init__(self):
        super().__init__(env, {SLOT_PATH: kbd, CFG_PATH: cfg(SLOT, hcrc), DIC_PATH: DIC.read_bytes(), DIC_EN_PATH: DIC_EN.read_bytes()}, writable=lambda p: p == LANG_PATH)

s = Capture(); e = s.e; s.boot_fonts()
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
alltext = lambda o: Rig.alltext(s, o)
L = lambda t: t.encode().decode("latin1")                                    # e.cstr decodes latin1
s.sent = []; s.seq = 0x1234abcd; s.current = 0x1a; s.point = (0, 0)
e.hook(0x2c112f58, lambda em: s.sent.append((em.arg(0), bytes(em.read(em.arg(1), em.arg(2))))) or 1)
e.hook(0x2c0e6ef4, lambda em: 1)
e.hook(0x2c0ed1f8, lambda em: em.w32(em.arg(0) + 0x124, s.seq) and 0)
replies = ["Yes", "No thanks"]
def _reply_text(em):
    b = replies[em.arg(2)].encode(); em.write(em.arg(0) + 1, b + b"\0"); return 1
e.hook(0x2c0ec1bc, lambda em: len(replies)); e.hook(0x2c0ec194, _reply_text)
font = e.u32(0x2010b0e0 + 4 * 8)
e.hook(0x2c213a90, lambda em: font); e.hook(0x2c2138cc, lambda em: e.put_cstr("No quick replies")); e.hook(0x2c27b610, lambda em: 0); e.hook(0x2c1cfc08, lambda em: 0)
e.hook(0x2c224d90, lambda em: s.current)
s.live = {}; s.peak = 0
def _alloc(em):
    a = s.app_heap.alloc(em.arg(0))
    if a: s.live[a] = em.arg(0); s.peak = max(s.peak, sum(s.live.values()))
    return a
e.hook(0x2c0eb00c, _alloc); e.hook(0x2c0eb018, lambda em: (s.live.pop(em.arg(0), None), s.app_heap.free(em.arg(0))) and 0)   # app_malloc/app_free, sizes kept
e.hook(0x2c279310, lambda em: em.write(em.arg(1), struct.pack("<ii", *s.point)) or 0)   # lv_indev_get_point

res = []
def ok(name, cond, obs=""):
    res.append(bool(cond)); print("%s %s %s" % ("PASS" if cond else "FAIL", name, "" if cond else obs), flush=True)

# ---- the Reply page and its row (capture_reply.py checks the glue itself)
hm = bl_target(env.main.read_bytes(), SITE_MAIN)
page = e.call(A["obj_create"], 0); e.w32(SCREEN_PTR, page); e.call(hm, page, 4, 0x55); e.call(A["update_layout"], page)
row = [k for k in children(e, children(e, page)[0]) if alltext(k) == ["Write reply"]][0]

KBD_DIR = "/user/appdata/kbd"; s.absent_dirs.add(KBD_DIR); mk_before = len(s.mkdirs)   # a band whose Keyboard never ran: the folder is missing at the first open

class Count:
    """instructions executed in the app heap (the loaded app image) while active"""
    def __enter__(self):
        self.n = 0
        def cb(uc, addr, size, ud): self.n += 1
        self.h = e.uc.hook_add(UC_HOOK_CODE, cb, None, APP_HEAP, APP_HEAP_END); return self
    def __exit__(self, *a): e.uc.hook_del(self.h)
cost = {}
BUDGET = 400_000_000                                                          # instructions per call: opening and the layer rebuild exceed the harness default of 3 M

class Win:
    """one keyboard window opened from the row"""
    def __init__(self):
        n = len(s.opens); e.call(A["event_send"], row, 7, 0)
        o = s.opens[n:]; assert len(o) == 1 and o[0][:2] == (2, RH_ID), o
        self.blk = o[0][2]   # the record is filled on the first tap (reply_host.c rh_register)
        with Count() as c: self.win = e.call(e.u32(REC + 4 * 7) & ~1, self.blk, max_insns=BUDGET)
        cost.setdefault("open", c.n); e.w32(REC + 0x10, self.win)
        self.kb = e.u32(self.blk + H_ST); self.app = e.u32(self.blk + H_APP)
        if self.kb: self.surf, self.txt, self.diag, self.timer = (e.u32(self.kb + f) for f in (K_SURF, K_TXT, K_DIAG, K_TIMER))
    def text(self): t = s.text(self.txt); return t[:-1] if t.endswith("_") else t
    def status(self): return s.text(self.diag)
    def chips(self):
        kids = children(e, self.win); i = kids.index(self.surf)
        return [(c, alltext(c)[0]) for c in kids[i - 3:i] if not e.u32(c + 0x24) & HIDDEN]
    def tick(self, ms=30):
        s.tick += ms; e.call(e.u32(self.timer + 8), self.timer, max_insns=BUDGET)
    def ev(self, code, x, y): s.point = (x, y); e.call(A["event_send"], self.surf, code, 0, max_insns=BUDGET)
    def tap(self, x, y): self.ev(1, x, y); self.ev(8, x, y); s.tick += 120
    def render(self, name):
        s.show(self.win); e.call(0x2c2782a8, self.win); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000)
        s.png(str(output / name), scale=1); print("Captured", output / name, flush=True)
    def close(self): e.call(A["obj_del"], self.win, max_insns=BUDGET)

def q_key(c):
    """screen middle of a QWERTY letter (kbd_text.h kt_letter_centers)"""
    for r, (keys, lo, hi) in enumerate((("qwertyuiop", 0, 256), ("asdfghjkl", 13, 243), ("zxcvbnm", 38, 218))):
        if c in keys: k, n = keys.index(c), len(keys); return lo + (hi - lo) * (2 * k + 1) // (2 * n), TOP + r * 56 + 26
    raise KeyError(c)
Q_SHIFT, Q_SPACE, Q_LAYER, Q_SEND = (19, TOP + 112 + 26), (115, TOP + 168 + 26), (21, TOP + 168 + 26), (222, TOP + 168 + 26)
SYM = lambda c: (12 + 256 * "!?@#$%&*()".index(c) // 10, TOP + 56 + 26)       # the symbols page's second row (kbd_app.c kb_build)
T9_SHIFT = (42, TOP + 3 * 45 + 20)
def chip(w, text): return [o for o, t in w.chips() if t == text][0]
t9_key = lambda d: (256 * ((d - 1) % 3) // 3 + 42, TOP + ((d - 1) // 3) * 45 + 20)
def typed(w, word): [w.tap(*q_key(c)) for c in word]


def load(w):
    for i in range(400):
        w.tick()
        if not w.status().startswith("Loading"): return i + 1
    return None

# ---- 1. with the dictionary: compose "não sei" through a chip, send
w = Win()
ok("the keyboard loads from slot 5 with the ReplyCtx (state and app set)", w.kb and w.app, (hex(w.kb), hex(w.app), alltext(w.win)))
if not (w.kb and w.app): print("keyboard did not load; opens:", s.opens); raise SystemExit(1)
ticks = load(w)
ok("the dictionary loads (status 'Dict N ms' after the 30 ms ticks)", ticks and w.status().startswith("Dict"), (ticks, w.status()))
print("dictionary load: %s timer ticks of 30 ms (emulated; 6 x 4 KiB per tick)" % ticks, flush=True)
w.render("kbd-qwerty.png")
print("app heap live after the load (keyboard image, state, dictionary copies): %d bytes in %d blocks: %s" % (sum(s.live.values()), len(s.live), sorted(s.live.values(), reverse=True)), flush=True)
w.tap(*Q_SHIFT); w.tick(); w.tap(*Q_SHIFT); w.tick(); typed(w, "nao")             # automatic capitals count as upper case: Aa -> symbols -> lower
ok("Aa twice (symbols, back to lower) then n, a, o types 'nao'", w.text() == "nao", w.text())
with Count() as c: w.tick(100)
cost["prediction after 'nao' (kb_think)"] = c.n
chips = w.chips()
ok("after 70 ms the chips offer 'não'", L("não") in [t for _, t in chips], [t for _, t in chips])
w.render("kbd-chips.png")
e.call(A["event_send"], [o for o, t in chips if t == L("não")][0], 7, 0)
ok("the chip replaces the word and adds a space: 'não '", w.text() == L("não "), w.text())
typed(w, "sei"); w.tick(100)
ok("then s, e, i: 'não sei'", w.text() == L("não sei"), w.text())
n = len(s.sent); w.tap(*Q_SEND)
ok("Send submits 'não sei' as UTF-8 bytes with the notice's seq_id", s.sent[n:] == [(s.seq, "não sei".encode())], s.sent[n:])
ok("... and shows 'Sending...'", w.status() == "Sending...", w.status())
w.close()

# ---- 2. with the dictionary: swipe, T9
w = Win(); load(w)
path = "obrigado"; pts = [q_key(ch) for ch in path]
with Count() as c:
    w.ev(1, *pts[0])
    for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
        for k in range(1, 9): w.ev(2, x0 + (x1 - x0) * k // 8, y0 + (y1 - y0) * k // 8)
    w.ev(8, *pts[-1])
cost["swipe o-b-r-i-g-a-d-o (press to release)"] = c.n
ok("a swipe over o-b-r-i-g-a-d-o types 'obrigado'", w.text().lower().startswith("obrigado"), w.text())
alts = [t for _, t in w.chips()]
print("swipe alternatives:", alts, flush=True)
w.tap(*Q_LAYER); w.tick()
before = w.text()
for d in (6, 6): w.tap(*t9_key(d))
ok("T9 starts as multi-tap: 6, 6 -> one letter 'n'", w.text()[len(before):].lower() == "n", (before, w.text()))
w.tap(*t9_key(2)); [w.tap(*t9_key(6)) for i in range(3)]; w.tick(100)
ok("... n, a, o by multi-tap types 'nao'", w.text()[len(before):].lower() == "nao", w.text())
t9c = [t for _, t in w.chips()]
ok("... and the chips offer 'não' with the 'Predict' mode chip", any(t in (L("não"), L("Não")) for t in t9c) and "Predict" in t9c, t9c)
w.render("kbd-t9-multitap.png")
w.close()
w = Win(); load(w); w.tap(*Q_LAYER); w.tick(); w.tick(100)
T9_TICKS = 60                                                                 # the table ends at 1,162,128 bytes: 48 ticks of 6 x 4 KiB, from kbd_app.c kb_step
s.dic_read = 0; s.opens.clear()
e.call(A["event_send"], chip(w, "Predict"), 7, 0)
with Count() as c:
    for i in range(T9_TICKS): w.tick()                                       # the T9 table sits behind the common tier: no seek, so the file is read again from 0 at 24 KiB per tick
cost["T9 table load (%d ticks)" % T9_TICKS] = c.n
ok("'Predict' loads the T9 table by one forward pass (%d dictionary bytes read, %d open)" % (s.dic_read, len(s.opens)), len(s.opens) == 1 and s.dic_read <= len(DIC.read_bytes()), s.opens)
w.render("kbd-t9-empty.png")
before = w.text()
with Count() as c:
    for d in (6, 2, 6): w.tap(*t9_key(d))
    w.tick(100)                                                               # the lookup runs on the timer, KB_THINK_MS after the last press
cost["T9 6-2-6 (three presses and the lookup)"] = c.n
ok("predictive T9 6-2-6 shows 'não'", w.text()[len(before):] in (L("não"), L("Não")), (before, w.text()))
print("T9 chips:", [t for _, t in w.chips()], flush=True)
w.render("kbd-t9.png")
w.close()

# ---- 2b. symbols page (Aa: lower -> Upper -> symbols -> lower) and the language chip
w = Win(); load(w); w.tick(100)
ok("before any word the chips show the language 'PT'", [t for _, t in w.chips()] == ["PT"], [t for _, t in w.chips()])
w.tap(*Q_SHIFT); w.tick()                                                     # the text starts upper case: one tap reaches the symbols page
w.render("kbd-symbols.png")
w.tap(*SYM("@")); w.tap(*SYM("#")); w.tap(*SYM("?"))
ok("Aa from upper case opens the symbols page: @ # ? types '@#?'", w.text() == "@#?", w.text())
w.tap(*Q_SHIFT); w.tick(); typed(w, "a")
ok("... Aa again returns to lower-case letters", w.text() == "@#?a", w.text())
w.close()
w = Win(); load(w); w.tap(*Q_LAYER); w.tick(); w.tap(*T9_SHIFT); w.tick(); w.tap(*SYM("!"))
ok("... on the T9 pad too (Aa from auto upper case -> symbols, '!')", w.text() == "!", w.text())
w.close()
w = Win(); load(w); w.tick(100)
s.opens.clear(); e.call(A["event_send"], chip(w, "PT"), 7, 0)
ok("the language chip writes %s = 'KLEN'" % LANG_PATH, bytes(s.written.get(LANG_PATH, b"")) == b"KLEN", s.written.get(LANG_PATH))
ok("... and opens the English dictionary", DIC_EN_PATH in [o[0] for o in s.opens], s.opens)
ok("... which loads", load(w) and w.status().startswith("Dict"), w.status())
w.tick(100)
ok("... the chip now reads 'EN'", "EN" in [t for _, t in w.chips()], [t for _, t in w.chips()])
w.tap(*Q_SHIFT); w.tick(); w.tap(*Q_SHIFT); w.tick(); typed(w, "becuase"); w.tick(100)
enc = [t for _, t in w.chips()]
ok("... English words are offered ('becuase' -> 'because')", "because" in enc, enc)
w.render("kbd-english.png")
w.close()
s.virtual[LANG_PATH] = bytes(s.written[LANG_PATH])
s.opens.clear(); w = Win(); load(w); w.tick(100)
ok("the next window reads the saved language: English, chip 'EN'", DIC_EN_PATH in [o[0] for o in s.opens] and [t for _, t in w.chips()] == ["EN"], (s.opens, [t for _, t in w.chips()]))
w.close(); del s.virtual[LANG_PATH]

# ---- 2c. one language installed: the chip shows it and never switches to a missing one
del s.virtual[DIC_PATH]; s.written.pop(LANG_PATH, None)
s.opens.clear(); w = Win(); load(w); w.tick(100)
ok("only English installed, no saved language: English opens, chip 'EN'", DIC_EN_PATH in [o[0] for o in s.opens] and [t for _, t in w.chips()] == ["EN"], (s.opens, [t for _, t in w.chips()]))
e.call(A["event_send"], chip(w, "EN"), 7, 0); w.tick(100)
ok("... tapping the chip keeps English and writes nothing", LANG_PATH not in s.written and [t for _, t in w.chips()] == ["EN"] and w.status().startswith("Dict"), (s.written.get(LANG_PATH), [t for _, t in w.chips()], w.status()))
w.close()
s.virtual[DIC_PATH] = DIC.read_bytes(); del s.virtual[DIC_EN_PATH]; s.virtual[LANG_PATH] = b"KLEN"
s.opens.clear(); w = Win(); load(w); w.tick(100)
ok("saved 'EN' but only pt-BR installed: pt-BR opens, chip 'PT'", [o for o in s.opens if o[0] == DIC_PATH and o[1] >= 0] and [t for _, t in w.chips()] == ["PT"] and w.status().startswith("Dict"), (s.opens, [t for _, t in w.chips()], w.status()))
w.close(); del s.virtual[LANG_PATH]

# ---- 3. without any dictionary
del s.virtual[DIC_PATH]
w = Win(); w.tick()
ok("no dictionary file: status 'No dictionary'", w.status() == "No dictionary", w.status())
w.tap(*Q_SHIFT); w.tick(); w.tap(*Q_SHIFT); w.tick(); typed(w, "nao"); w.tick(100)
ok("... typing works and no word chip appears (only the language chip)", w.text() == "nao" and [t for _, t in w.chips()] == ["PT"], (w.text(), [t for _, t in w.chips()]))
w.render("kbd-qwerty-nodict.png")
n = len(s.sent); w.tap(*Q_SEND)
ok("... Send still submits the text", s.sent[n:] == [(s.seq, b"nao")], s.sent[n:])
w.close()
w = Win(); w.tap(*Q_LAYER); w.tick()
for d in (6, 6): w.tap(*t9_key(d))
ok("... T9 without the dictionary is multi-tap (6, 6 -> 'N' or 'n')", w.text().lower() == "n", w.text())
w.render("kbd-t9-nodict.png"); w.close()

# ---- 4. no ReplyCtx: the app's create on a plain screen
w = Win(); create, destroy = e.u32(w.app + 8) | 1, e.u32(w.app + 16) | 1          # w stays open: closing it frees the image these entries live in
s.virtual[DIC_PATH] = DIC.read_bytes()                                         # back, so the status shows the scratch pad, not "No dictionary"
scr = e.call(A["obj_create"], 0); st = e.call(create, scr, max_insns=BUDGET)
p = Win.__new__(Win); p.win, p.kb, p.surf, p.txt, p.diag, p.timer = scr, st, *(e.u32(st + f) for f in (K_SURF, K_TXT, K_DIAG, K_TIMER))
for i in range(80):
    if p.status() != "Loading...": break
    p.tick()
ok("without a ReplyCtx the app opens as a scratch pad", st and p.status() == "Scratch pad", st and p.status())
typed(p, "ok"); n = len(s.sent); p.tap(*Q_SEND)
ok("... and Send sends nothing ('Open from a notification')", s.sent[n:] == [] and p.status() == "Open from a notification", (s.sent[n:], p.status()))
e.call(destroy, st, max_insns=BUDGET); e.call(A["obj_del"], scr, max_insns=BUDGET); w.close()

ok("the first open creates the app data folder; no later open calls mkdir_p again", s.mkdirs[mk_before:] == [KBD_DIR], s.mkdirs[mk_before:])

print("app heap peak (requested bytes, all runs): %d" % s.peak, flush=True)
for k, v in cost.items(): print("instructions in the app image, %s: %d" % (k, v), flush=True)
e.call(A["obj_del"], page)
s.assert_clean()
print("%d/%d passed" % (sum(res), len(res)))
raise SystemExit(0 if all(res) else 1)
