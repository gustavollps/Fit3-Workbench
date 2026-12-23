#!/usr/bin/env python3
"""Emulator test of the caller name on the ringing page (watch/call_name.c, docs/band-data-paths.md), on the real patched package bytes.

    CAPTURE_SCRIPT=watch/capture_call_name.py ./scripts/capture-watch                       (builds a tile package with the v1.2 flags and --call-name)
    ... --package build/experimental-wa-v1.3.bin                                           (tests that file)

What runs: the stock 061 file-export handler 0x2c0c3748 with the patched tile_cap_open (the writer), the stock ringing page window 0x2c152eb0/0x2c152bd8 with the patched
label call, the firmware's LVGL, its timer handler 0x2c28a46c (timers, delete events) and its renderer. Python stand-ins: the call record lookup 0x2c0ed22c, the string getters
0x2c2138cc / 0x2c2134fc (English texts for the two ids of the page), 0x2c0cb698 (registered by the window create; effect not analysed), 0x2c0ea3c8 (kv_config_read of the page's widgets, answers zeros), the fonts (language-pack subsets), the
filesystem, the SPP send, log/timer/mutex/sleep calls of the export handler, fs_unlink (recorded), the heap and the tick. Not modelled: the RTOS threads (the writer and the
reader never run at the same time here, except the injected write of the torn-read case), the real window manager, the phone. Never flashes a band."""
import base64, struct, sys
from pathlib import Path
from emu_harness import Harness, make_parser, prepare

parser = make_parser(__doc__, hub_options=False)
parser.add_argument("--package", type=Path, help="test this prebuilt tile package (built with --call-name) instead of building one")
args = parser.parse_args()
FLAGS = ("--gps-pin", "--original-tiles", "--music-native", "--whatsapp-notification", "--reply-keyboard-hook", "--call-name")
env = prepare(args, kind="tile", tile_flags=FLAGS, announce=False)
from rig import bl_target
from probe_lvgl import A
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1

SITE, STOCK_LABEL, BOX, UUID = 0x2c152d12, 0x2c152b54, 0x200f6b94, 0x1234
CREATE, BUILD, DESTROY, SCREEN_PTR = 0x2c152eb0, 0x2c152bd8, 0x2c152ef8, 0x20113fb0
EXPORT, FD_STATE = 0x2c0c3748, 0x20107c60
MAGIC, MAGIC_PHONE, CTX_SIZE = 0x314d4e43, 0x31504e43, 0x4c
LOADER = range(0x2c3a0524, 0x2c3af8b0)

res = []
def ok(name, cond, obs=""):
    res.append(bool(cond)); print("%s %s %s" % ("PASS" if cond else "FAIL", name, "" if cond else obs), flush=True)

s = Harness(env, {}); e = s.e
e.uc.mem_map(0x3ce00000, 0x100000); e._pages.add(0x3ce00000)
s.boot_fonts(announce=False)
raw = env.main.read_bytes()
glue = bl_target(raw, SITE)
ok("the patched call goes into the loader; the guard before it is `add r3, sp, #0x118`", glue in LOADER and e.read(SITE - 2, 2) == bytes.fromhex("46ab"), hex(glue))
ok("the mailbox is zero after the reset copy", e.read(BOX, 68) == bytes(68), e.read(BOX, 68).hex())

# ---- the file-export handler's surroundings (watch/capture_tile_capability.py)
for a in (0x2c2974f8, 0x2c14ae34, 0x2c14aee4, 0x2c14e4bc, 0x2c14e4b0, 0x2c2be068): e.hook(a, lambda em: 0)
sent, fs, unlinked, files = [], [], [], {"/user/example": b"hello"}
e.hook(0x2c0c2838, lambda em: sent.append(em.read(em.arg(0), em.arg(1))) or 0)
e.hook(0x2c1430a4, lambda em: unlinked.append(em.cstr(em.arg(0))) or 0)
e.hook(0x2c142cdc, lambda em: fs.append((em.cstr(em.arg(0)), em.arg(1))) or 0xfffffff7)
e.w32(FD_STATE + 0x18, 0x1180); e.w32(FD_STATE + 0x1c, 0x1184)

def read061(path):
    """the phone's file read, through the stock handler"""
    sent.clear(); fs.clear(); e.w32(FD_STATE, 0xffffffff)
    pkt = b"061" + path.encode("latin1"); p = e.alloc(0x100, 0); e.write(p, pkt)
    e.call(EXPORT, p, len(pkt), max_insns=20_000_000)
    return [x.rstrip(b"\0") for x in sent]
def path_of(name, phone=False): return ("/user/cp/" if phone else "/user/cn/") + base64.urlsafe_b64encode(name if isinstance(name, bytes) else name.encode()).decode().rstrip("=")
def send(name, phone=False): return read061(path_of(name, phone))
def clear(): return read061("/user/cn/")
def box(): return e.read(BOX, 68)
def box_name(): return box()[8:].split(b"\0")[0]

# ---- the page's surroundings
caller = dict(name=b"", number=b"")
def fetch(em):
    rec = em.arg(0); em.write(rec, bytes(0x568)); em.write(rec, b"\1"); em.w32(rec + 0x118, UUID)
    em.write(rec + 0x1b0, caller["name"] + b"\0"); em.write(rec + 0x230, caller["number"] + b"\0"); return 1
e.hook(0x2c0ed22c, fetch)
strings = {0x13c: e.put_cstr("Incoming call"), 0x13d: e.put_cstr("Unknown")}; empty = e.put_cstr("")
e.hook(0x2c2138cc, lambda em: strings.get(em.arg(0), empty))
font = e.u32(0x2010b0e0 + 4 * 8)
e.hook(0x2c2134fc, lambda em: font)
e.hook(0x2c0cb698, lambda em: 0)
e.hook(0x2c0ea3c8, lambda em: em.write(em.arg(1), bytes(em.arg(2))) or 0)   # kv_config_read, used by the page's status widgets

# ---- observation only (the firmware functions run)
live, made, removed, texts = [], [], [], []                       # our timers now, ever created and deleted (the allocator reuses addresses)
def watch_entry(addr, fn):
    for x in (addr, addr - 0x20000000): e.uc.hook_add(UC_HOOK_CODE, lambda uc, a, n, u: fn(), begin=x, end=x)
last_created = []
def on_create():
    cb = (e.reg(UC_ARM_REG_R0) & ~1); cb += 0x20000000 if cb < 0x20000000 else 0
    last_created.append(cb in LOADER)
def on_created_return(t): live.append(t); made.append(t)
def on_del():
    t = e.reg(UC_ARM_REG_R0)
    if t in live: live.remove(t); removed.append(t)
watch_entry(0x2c28a3f0, on_create)
watch_entry(0x2c28a42a, lambda: on_created_return(e.reg(UC_ARM_REG_R0)) if last_created.pop() else None)   # `pop` at the end of lv_timer_create
watch_entry(0x2c28a448, on_del)
watch_entry(0x2c28e98c, lambda: texts.append((e.reg(UC_ARM_REG_R0), e.cstr(e.reg(UC_ARM_REG_R1), 200))))

def label(scr):
    """the name label: the object the patched call returned"""
    for o in kids(scr):
        if o in name_labels: return o
    return None
def kids(o):
    spec = e.u32(o + 8)
    if not spec: return []
    out = [e.u32(e.u32(spec) + 4 * i) for i in range(e.u32(spec + 4))]
    for c in list(out): out += kids(c)
    return out
name_labels = set()
def label_returned():
    name_labels.add(e.reg(UC_ARM_REG_R0))
watch_entry(SITE + 4, label_returned)                                       # the instruction after the patched call: r0 = the label

def text(o): return e.read(e.u32(o + 0x2c), 200).split(b"\0")[0].decode("utf-8", "replace")
def ctx_blocks(): return [p for p, n in s.app_heap.live.items() if n >= CTX_SIZE and n < CTX_SIZE + 16]

def open_page(name=b"", number=b""):
    caller["name"], caller["number"] = name, number
    e.call(CREATE, UUID, max_insns=200_000_000)
    scr = e.u32(SCREEN_PTR); s.show(scr)
    return scr, label(scr)
def run(ms=600): s.settle(max(1, ms // 60))
def close(scr):
    e.call(A["obj_del"], scr, max_insns=200_000_000); e.call(DESTROY, max_insns=20_000_000); name_labels.clear(); run(300)
def ours(): return list(live)

def shot(scr, name):
    e.call(0x2c27d53c, scr, 0, 0); e.call(0x2c27d55c, scr, 255, 0)           # black, opaque: the stand-in screen has no theme
    e.call(0x2c2782a8, scr); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000)
    path = env.output / name; s.png(path); print("screenshot %s" % path, flush=True)

def later(ms=200_000):
    s.tick += ms

# ---- the writer, through the stock handler
later()
ans = send("Ana Souza")
ok("a name read is answered like a missing file, and nothing is opened", ans == [b"AT^FILE_EXPORT_FAIL", b"AT^FILE_EXPORT_OVER"] and not fs, (ans, fs))
ok("... the mailbox holds magic, the tick and the name", struct.unpack_from("<II", box()) == (MAGIC, s.tick) and box_name() == b"Ana Souza", box().hex())
ok("... the only other file call is the stock failure path's unlink of the virtual path (no such file)", set(unlinked) <= {path_of("Ana Souza")}, unlinked)
before = box()
bad = {"60 bytes": path_of("x" * 60), "80 bytes": path_of("x" * 80), "split UTF-8": path_of(b"Ana\xc3"), "control byte": path_of("A\nB"), "NUL byte": path_of(b"A\0B"),
       "C1 control": path_of(b"A\xc2\x85"), "overlong": path_of(b"\xc0\xaf"), "bad character": "/user/cn/QW+h", "padding": "/user/cn/QW5hIFM=", "length 1 mod 4": "/user/cn/QUFBQ",
       "longest path the handler takes, not base64 of 59 bytes": "/user/cn/" + "A" * 85}
for what, p in bad.items():
    ans = read061(p)
    ok("%s: ignored, mailbox unchanged, nothing opened" % what, box() == before and not fs and b"AT^FILE_EXPORT_FAIL" in ans, (box().hex(), fs, ans))
long = "N" * 56 + "\u4e2d"
ok("59 bytes (the longest, ending in a 3-byte character; a path of 88 characters) is stored", len(path_of(long)) == 88 and send(long) and box_name() == long.encode() and box()[67] == 0, box().hex())
for p in ("/user/example", "/user/cn", "/user/cnx/QW5h"):
    read061(p)
    ok("another path reaches the filesystem unchanged: %s" % p, fs[:1] == [(p, 0)], fs)
clear()
ok("'/user/cn/' alone clears (magic 0), nothing opened", struct.unpack_from("<I", box())[0] == 0 and not fs, box()[:8].hex())

# ---- the page
later()
scr, lab = open_page()
ok("no name sent: the page shows 'Unknown', with one label timer", lab and text(lab) == "Unknown" and len(ours()) == 1 and len(ctx_blocks()) >= 1, (lab and text(lab), ours()))
run(1000)
ok("... and stays so while the timer runs", text(lab) == "Unknown")
shot(scr, "call-name-unknown.png")
n = len(texts); send("Ana Souza")
ok("a name that arrives after the page opened is not drawn by the file thread", text(lab) == "Unknown" and len(texts) == n)
run(400)
ok("... the next timer tick shows it", text(lab) == "Ana Souza", text(lab))
shot(scr, "call-name-shown.png")
n = len(texts); send("Ana Souza"); run(1000)
ok("the same name again: the label text is not set again (scrolling not restarted)", len(texts) == n and text(lab) == "Ana Souza", texts[n:])
send("Bruno Lima"); run(400)
ok("another name replaces it", text(lab) == "Bruno Lima", text(lab))
clear(); run(1000)
ok("a clear leaves the open page as it is", text(lab) == "Bruno Lima", text(lab))
old_ctx, n_made, n_removed = ctx_blocks(), len(made), len(removed)
name_labels.clear(); e.call(BUILD, max_insns=200_000_000); run(400)
lab2 = [o for o in kids(scr) if o in name_labels]
ok("the stock rebuild of the page (it cleans the screen) deletes the old label's timer and block and makes new ones; after the clear it shows 'Unknown'",
   len(lab2) == 1 and text(lab2[0]) == "Unknown" and (len(made) - n_made, len(removed) - n_removed) == (1, 1) and len(ours()) == 1 and len(ctx_blocks()) == len(old_ctx), (lab2, len(made) - n_made, len(removed) - n_removed))
n_removed = len(removed); close(scr)
ok("deleting the screen deletes the timer and frees the block (the app heap refuses a double free)", len(removed) == n_removed + 1 and not ours() and not ctx_blocks(), (ours(), ctx_blocks()))
send("Ana Souza"); run(600)
ok("... a name sent with no page open does nothing", not ours() and not ctx_blocks())

later()
send("Carla"); later(14_000); scr, lab = open_page()
ok("a name sent 14 s before the page: shown from the start", text(lab) == "Carla", text(lab)); close(scr)
later(); send("Carla"); later(16_000); scr, lab = open_page(); run(600)
ok("a name sent 16 s before the page: 'Unknown'", text(lab) == "Unknown", text(lab)); close(scr)
later(); scr, lab = open_page(); send("Dora"); s.tick += 61_000; run(600)
ok("a name that is 60 s old before a tick read it: not used", text(lab) == "Unknown", text(lab)); close(scr)
later(); send("Eva"); clear(); scr, lab = open_page(); run(600)
ok("cleared before the page: 'Unknown'", text(lab) == "Unknown", text(lab)); close(scr)
later(); send("Fabio"); later(10_000); scr, lab = open_page()
ok("lost clear, next unknown call 10 s later: the old name is shown (known limit)", text(lab) == "Fabio", text(lab)); close(scr)
later(30_000); scr, lab = open_page(); run(600)
ok("lost clear, next unknown call later: 'Unknown'", text(lab) == "Unknown", text(lab)); close(scr)

NUM = b"+5511999990000"
for what, rec, stock in (("a number", dict(number=NUM), NUM), ("a number as its name", dict(name=NUM), NUM), ("'Unknown' and a number", dict(name=b"Unknown", number=NUM), b"Unknown")):
    later(); send("Ana Souza"); scr, lab = open_page(**rec); run(600)
    ok("a record with %s ignores an app call's name" % what, text(lab) == stock.decode(), text(lab))
    ans = send("Bia Reis", phone=True); at = text(lab); run(400)
    ok("... and shows a phone call's name on the next tick; the read is answered like a missing file", at == stock.decode() and text(lab) == "Bia Reis" and b"AT^FILE_EXPORT_FAIL" in ans and not fs, (at, text(lab), ans, fs))
    if what == "a number": shot(scr, "call-name-phone.png")
    close(scr); ok("... page closed: timer and block gone", not ours() and not ctx_blocks(), (ours(), ctx_blocks()))
later(); send("Bia Reis", phone=True)
ok("a phone call's name has its own magic", struct.unpack_from("<I", box())[0] == MAGIC_PHONE and box_name() == b"Bia Reis", box().hex())
scr, lab = open_page(number=NUM); ok("a phone call's name sent before the page: shown from the start", text(lab) == "Bia Reis", text(lab)); close(scr)
later(); send("Bia Reis", phone=True); scr, lab = open_page(); run(600)
ok("a page without a number ignores a phone call's name", text(lab) == "Unknown", text(lab)); close(scr)
later(); send("Bia Reis", phone=True); clear(); scr, lab = open_page(number=NUM); run(600)
ok("cleared before the page: the number stays", text(lab) == NUM.decode(), text(lab)); close(scr)
later(); send("Bia Reis", phone=True); later(16_000); scr, lab = open_page(number=NUM); run(600)
ok("a phone call's name 16 s before the page: the number stays", text(lab) == NUM.decode(), text(lab)); close(scr)

for what, rec, want in (("a name", dict(name=b"Stock Name"), "Stock Name"),
                        ("a name and a number", dict(name=b"Stock Name", number=b"123"), "Stock Name")):
    later(); send("Ana Souza", phone=bool(rec.get("number"))); n = len(made); scr, lab = open_page(**rec); run(600)
    ok("a record with %s keeps the stock label; no timer, no block" % what, text(lab) == want and len(made) == n and not ctx_blocks(), (text(lab), len(made) - n)); close(scr)
for what, rec in (("literal 'Unknown' as name", dict(name=b"Unknown")), ("literal 'Unknown' as number", dict(number=b"Unknown")), ("literal 'Unknown' as both", dict(name=b"Unknown", number=b"Unknown"))):
    later(); send("Ana Souza"); scr, lab = open_page(**rec)
    ok("%s is replaced" % what, text(lab) == "Ana Souza", text(lab)); close(scr)
later(); send(long); scr, lab = open_page(); run(600)
ok("the 59-byte name is on the label", text(lab) == long, text(lab)); close(scr)

# ---- torn read: the writer runs while the reader copies
later(); send("Ana Souza"); scr, lab = open_page(); send("Bruno Costa"); torn = []
def interfere(uc, access, addr, size, value, ud):
    if addr == BOX + 8 + 4 and not torn:                 # the reader is at the fifth byte of the name: a whole newer write lands now
        torn.append(1); e.write(BOX + 8, b"Zed".ljust(60, b"\0")); e.w32(BOX + 4, s.tick + 1)
h = e.uc.hook_add(UC_HOOK_MEM_READ, interfere, begin=BOX + 8, end=BOX + 67); e.uc.ctl_flush_tb()      # translated blocks predate the hook
n = len(texts)
e.call(e.u32(ours()[0] + 8), ours()[0], max_insns=20_000_000)
ok("a write during the copy: the copy is discarded, the label is not touched", torn and len(texts) == n and text(lab) == "Ana Souza", (torn, texts[n:]))
e.uc.hook_del(h); s.tick += 10; e.call(e.u32(ours()[0] + 8), ours()[0], max_insns=20_000_000)
ok("... the next tick shows the newer name, whole", text(lab) == "Zed", text(lab))
send("Hugo"); torn.clear()
def half(uc, access, addr, size, value, ud):
    if addr == BOX + 8 + 1 and not torn: torn.append(1); e.w32(BOX, 0)     # a write that has only cleared the magic
h = e.uc.hook_add(UC_HOOK_MEM_READ, half, begin=BOX + 8, end=BOX + 67); e.uc.ctl_flush_tb(); n = len(texts)
e.call(e.u32(ours()[0] + 8), ours()[0], max_insns=20_000_000); e.uc.hook_del(h)
ok("a write that starts during the copy (magic cleared): discarded", torn and len(texts) == n, texts[n:])

# ---- the screen deleted from inside the firmware's timer handler, by another timer
code = e.alloc(16, 0)
e.write(code, bytes.fromhex("0148024b1847c046") + struct.pack("<II", scr, A["obj_del"] | 1))   # ldr r0, =scr; ldr r3, =obj_del; bx r3
e.call(DESTROY, max_insns=20_000_000)                                       # stop the page's own 50 ms timer, which uses the screen
killer = e.call(0x2c28a3f0, code | 1, 1, 0); e.w32(killer + 0x10, 1); n_removed = len(removed); run(1200)
name_labels.clear(); run(600)
ok("screen deleted by another timer's callback: our timer and block are gone, the handler goes on", len(removed) == n_removed + 1 and not ours() and not ctx_blocks(), (ours(), ctx_blocks()))

# ---- negative control: the stock call at the site
stock_bl = bytes.fromhex("fff71fff")
saved = e.read(SITE, 4)
for base in (SITE, SITE - 0x20000000):
    e.write(base, stock_bl); e.uc.ctl_remove_cache(base, base + 4)
later(); send("Ana Souza"); n = len(made); scr, lab = open_page(); run(600)
ok("negative control (stock bytes at the site): the label stays 'Unknown', no timer", text(lab) == "Unknown" and len(made) == n, (text(lab), len(made) - n)); close(scr)

s.assert_clean("call name")
print("%d/%d passed" % (sum(res), len(res)))
sys.exit(0 if all(res) else 1)
