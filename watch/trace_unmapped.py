"""diagnostic only: run a harness script with a logging wrapper around the toolkit's lazy page mapper (FwEmu._unmapped) and print every unmapped access: kind, address, size, pc and the stock function, and the harness
section (the last PASS line) it happened in.   CAPTURE_SCRIPT=watch/trace_unmapped.py ./scripts/capture-watch <script.py> [its arguments]"""
import sys, runpy, builtins, csv, bisect, atexit, collections
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
for part in ("src/emu", "src/firmware", "src/assets", "src/f3x"): sys.path.insert(0, str(Path("/opt/fit3-toolkit") / part))
import fw_emu
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_SP
FUNCTIONS_CSV = next((c for c in (ROOT / ".research/fit3-toolkit/local/re/stock/functions.csv", Path("/opt/fit3-toolkit/local/re/stock/functions.csv")) if c.is_file()), None)   # a linked worktree's .research may be a dangling symlink inside Docker
fns = sorted((int(r["address"], 16), int(r["size"]), r["name"]) for r in csv.DictReader(open(FUNCTIONS_CSV)) if r["address"].startswith("0x2c")) if FUNCTIONS_CSV else []
addrs = [f[0] for f in fns]
def fname(pc):
    if not fns: return "(no functions.csv)"
    a = pc & ~1
    if 0x0c000000 <= a < 0x0d000000: a += 0x20000000
    if 0x20000000 <= a < 0x20800000: return "heap-code(app/glue)"
    i = bisect.bisect_right(addrs, a) - 1
    return "%s+%#x" % (fns[i][2], a - fns[i][0]) if i >= 0 and a < fns[i][0] + max(fns[i][1], 4) + 0x400 else "?"
KIND = {19: "READ", 20: "WRITE", 21: "FETCH"}
state = {"n": 0, "last": "(before first check)"}
events = []
orig_print = builtins.print
def tprint(*a, **k):
    if a and isinstance(a[0], str) and a[0].strip():
        if a[0].startswith("PASS"): state["n"] += 1
        state["last"] = a[0][:70].replace("\n", " ")
    return orig_print(*a, **k)
builtins.print = tprint
orig = fw_emu.FwEmu._unmapped
def wrap(self, uc, access, addr, size, value, ud):
    R = uc.reg_read
    ev = (KIND.get(access, access), addr, size, R(UC_ARM_REG_PC), R(UC_ARM_REG_LR), state["n"], state["last"], R(UC_ARM_REG_SP), [R(UC_ARM_REG_R0 + i) for i in range(8)])
    events.append(ev)
    if addr >= 0xfffff000: orig_print("TRACE TOP-PAGE ACCESS: regions at/above 0xf0000000 before the hook:", [(hex(b), hex(e)) for b, e, _ in uc.mem_regions() if e >= 0xf0000000], "size", size, flush=True)
    if addr == 0xa5a5a5a5:
        def blk(a):
            hit = self.lvgl_heap.owner(a) if hasattr(self, "lvgl_heap") else None
            return "LVGL-heap block ptr=%#x size=%d (offset %#x)" % (hit[0], hit[1], a - hit[0]) if hit else "not a live LVGL-heap block"
        orig_print("TRACE POISON READ at pc=%s: poison pattern 0xa5 is what the harness writes into every NEW LVGL-heap block (watch/emu_heap.py; capture_tile.py's app_malloc into new/freed app blocks)" % fname(ev[3]), flush=True)
        for i, r in enumerate(ev[8]):
            if 0x20000000 <= r < 0x20800000:
                orig_print("TRACE   r%d=%#x -> %s ; word at +0x14 = %#x ; word at +0 = %#x" % (i, r, blk(r), self.u32(r + 0x14), self.u32(r)), flush=True)
        orig_print("TRACE   LVGL-heap allocations so far: %d, live %d (app_malloc is a separate heap from 0x20600000)" % (getattr(getattr(self, "lvgl_heap", None), "allocs", 0), len(getattr(getattr(self, "lvgl_heap", None), "live", {}))), flush=True)
    try: return orig(self, uc, access, addr, size, value, ud)
    except Exception as ex:
        orig_print("TRACE LOOKUP FAILED in the lazy mapper: %s access=%s addr=%#x size=%d pc=%#x (%s) lr=%#x after check %d '%s'" % (ex, ev[0], addr, size, ev[3], fname(ev[3]), ev[4], ev[5], ev[6]), flush=True)
        orig_print("TRACE regs r0-r7", [hex(x) for x in ev[8]], flush=True); raise
fw_emu.FwEmu._unmapped = wrap
def summary():
    orig_print("TRACE ---- %d unmapped accesses (each is the first touch of a page)" % len(events))
    groups = collections.OrderedDict()
    for k, addr, size, pc, lr, n, last, sp, regs in events:
        key = (n if True else 0, last, k, fname(pc), fname(lr))
        g = groups.setdefault(key, [addr, addr, 0, size]); g[0] = min(g[0], addr); g[1] = max(g[1], addr); g[2] += 1
    for (n, last, k, f, fl), (lo, hi, c, size) in groups.items():
        orig_print("TRACE after check %3d | %-5s x%-3d %#010x..%#010x size %d | pc in %s | lr in %s | %s" % (n, k, c, lo, hi, size, f, fl, last))
def raw_top():
    orig_print("TRACE ---- raw unmapped events at or above 0xfff00000 (and the 2 events before each), with the access pattern of the wild glyph reads:")
    for i, ev in enumerate(events):
        if ev[1] >= 0xfff00000:
            for j in range(max(0, i - 2), i + 1):
                k, addr, size, pc, lr, n, last, sp, regs = events[j]
                orig_print("TRACE   #%d %s %#010x size %d pc=%s lr=%s regs=%s" % (j, k, addr, size, fname(pc), fname(lr), [hex(x) for x in regs]))
atexit.register(summary); atexit.register(raw_top)
target = sys.argv[1]; sys.argv = [target] + sys.argv[2:]
runpy.run_path(target, run_name="__main__")
