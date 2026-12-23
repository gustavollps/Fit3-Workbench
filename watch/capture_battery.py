#!/usr/bin/env python3
"""Run the Battery app (docs/battery-app.md) on the firmware/LVGL emulator: a faked battery percent (power_ctrl hooked), the resident
worker run for two simulated days (osDelay advances the LVGL tick), the log file it rewrites, the last-charge text and the graph.

Private stock firmware and extracted/patched firmware never leave ignored build/.
"""
import struct

from emu_harness import Harness, make_parser, prepare, hub_virtual, children
parser = make_parser(__doc__)
args = parser.parse_args()
env = prepare(args)
output = env.output
from probe_lvgl import A
from rig import Rig
from emu_heap import Heap
import fw_emu
from unicorn.arm_const import UC_ARM_REG_LR

LOG = "/user/appdata/battery/log.bin"
POWER_CTRL, THREAD_NEW, DELAY = 0x2c0a9e24, 0x2c2bde08, 0x2c2be068
SLOT = 0x200f6bd8                                    # battresident.h BR_SLOT_ADDR


class Capture(Harness):
    def __init__(self):
        self.workers = []; self.script = []; self.pct = 77; self.reads = 0; self.delays = []
        super().__init__(env, hub_virtual(args, "battery"), writable=lambda path: path.startswith("/user/appdata/battery/"))
        self.hook_screen_power()
        self.e.hook(THREAD_NEW, self.thread_new)
        self.e.hook(DELAY, self.delay)
        self.e.hook(POWER_CTRL, self.power_ctrl)

    def install_app_heap(self):
        # The resident attach validates real band PSRAM addresses (musicsvc.h msv_ptr_ok).
        e = self.e
        e.uc.mem_map(0x3c000000, 0x200000)
        h = self.app_heap = Heap("app", 0x3c000000, 0x3c200000, write=e.write, read=e.read, fill=0, align=16, on_error=self.lvgl_options["errors"])
        e.hook(0x2c0eb00c, lambda em: h.alloc(em.arg(0)))
        e.hook(0x2c0eb018, lambda em: h.free(em.arg(0)) or 0)

    def thread_new(self, em):
        self.workers.append((em.arg(0), em.arg(1), em.arg(2)))
        return 1

    def power_ctrl(self, em):
        assert em.arg(0) == 1 and em.arg(2) == 1, (em.arg(0), em.arg(2))   # only the cached percent is read
        if self.script: self.pct = self.script.pop(0)
        self.reads += 1
        self.e.w32(em.arg(1), self.pct)
        return 0

    def delay(self, em):
        # osDelay: the emulated unit is 1 ms; the tick advances by the request. The worker returns to Python once the script is used up.
        units = em.arg(0)
        assert 0 < units <= 300_000, units
        self.delays.append(units); self.tick += units
        if not self.script:
            em.uc.reg_write(UC_ARM_REG_LR, fw_emu.RET_ADDR | 1)
        return 0


s = Capture(); e = s.e; loaded = s.boot_fonts()

hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
print("Actual AppHub rows:", names, flush=True)
assert ["Battery"] in names, names


def shot(screen, name):
    s.show(screen)
    e.call(0x2c2782a8, screen)
    s.tick += 30
    e.call(0x2c28a46c, max_insns=4_000_000_000)
    s.png(str(output / name), scale=1)
    print("Captured", name, flush=True)


def vtext(root):
    out = []
    def walk(o):
        for c in children(e, o):
            if Rig.hidden(s, c): continue
            if e.u32(c) == 0x2c388a94: out.append(Rig.text(s, c))
            walk(c)
    walk(root); return out


def has(root, *texts):
    v = vtext(root)
    for t in texts: assert t in v, (t, v)


def parse_log(b):
    magic, n, flags, frm, to, peak = struct.unpack_from("<IHBBBB", b)
    assert magic == 0x31544142 and len(b) == 16 + 2 * n, (hex(magic), n, len(b))
    assert len(b) <= 1296                                   # battlog.h BL_FILE_MAX
    return dict(n=n, flags=flags, frm=frm, to=to, peak=peak, pct=list(b[16:16 + n]), dt=list(b[16 + n:]))


def open_app():
    row = rows[names.index(["Battery"])]
    e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
    assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
    argument = s.opens[-1][2]
    record = 0x200fb4e4 + 0x10 * 0x30
    e.max_insns = 60_000_000
    app = e.call(e.u32(record + 0x1c) & ~1, argument)
    e.w32(record + 0x10, app)
    e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
    return app


# 1. First open: the worker starts once, the slot is set, no sample yet.
assert e.u32(SLOT) == 0
screen = open_app()
assert len(s.workers) == 1, s.workers
func, arg, attr = s.workers[0]
assert e.u32(SLOT) == arg and 0x3c000000 <= func < 0x3c200000, (hex(e.u32(SLOT)), hex(arg), hex(func))   # the worker runs from its heap copy
assert e.u32(attr + 0x14) == 4096 and e.u32(attr + 0x18) == 10, (e.u32(attr + 0x14), e.u32(attr + 0x18))  # stack, priority (battresident.h)
has(screen, "Battery", "No samples yet", "77%")
shot(screen, "battery-empty.png")

# 2. Two days of drain from 90 % (about 0.6 point per hour), a charge to 100 %, then 15 h of drain.
drain = [round(90 - 0.3 * i) for i in range(96)]                   # 96 samples = 48 h
charge = [70, 85, 97, 100]
after = [round(100 - 0.35 * i) for i in range(1, 31)]               # 30 samples = 15 h
s.script = drain + charge + after; s.reads = 0                     # the app's own read at open is not the worker's
e.call(func, arg, max_insns=2_000_000_000)
assert not s.script and s.reads == len(drain + charge + after), (len(s.script), s.reads)
assert all(d <= 300_000 for d in s.delays) and sum(s.delays) >= 30 * 60_000 * (s.reads - 1), sum(s.delays)
log = parse_log(bytes(s.written[LOG]))
print("log:", {k: v for k, v in log.items() if k not in ("pct", "dt")}, "pct", log["pct"][:6], "...", log["pct"][-3:], "dt", sorted(set(log["dt"])), flush=True)
assert s.write_opens[LOG] == s.reads, (s.write_opens[LOG], s.reads)     # one rewrite per sample
assert log["flags"] & 2 and not log["flags"] & 1, log["flags"]         # a charge end seen, not charging now
assert log["to"] == 100 and log["pct"][0] == 100 and log["n"] == 1 + len(after), log   # the log restarts at the charge's highest sample
assert log["pct"][-1] == after[-1] and set(log["dt"][1:]) == {30}, log
s.tick += 10_000
shot(screen, "battery-after-charge.png")
v = vtext(screen)
print("visible:", v, flush=True)
assert any(t.startswith("Charged ") and t.endswith(" ago") for t in v), v
has(screen, "Charged to 100%", "now")
assert any(t.endswith("%/day") or "%/day ~" in t for t in v), v

# 3. A second open finds the running worker through the slot and starts no other.
screen2 = open_app()
assert len(s.workers) == 1, s.workers
has(screen2, "Charged to 100%")
print("battery capture ok", flush=True)
