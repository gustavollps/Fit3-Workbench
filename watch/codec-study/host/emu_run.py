#!/usr/bin/env python3
"""Runs the BUILT band plugin (the F3LB file, Thumb code) in a Unicorn CPU emulator (Cortex-M4 model) and checks it: header, relocation (the same algorithm as the
band app's f3lb_loader.h), the anchor, the decoder/SBC sizes, then the benchmark thread on a clip. No firmware, no band: the two firmware calls the plugin makes
(lv_tick_get, os_delay) are stubbed at their absolute addresses. Needs `unicorn` (the project's watch-emulator container image has it).
  docker ... python3 watch/codec-study/host/emu_run.py PLUGIN.f3lb CLIP.f3oc [--mode decode|sbc] [--passes N] [--stack BYTES] [--count-packets N] [--dump-pcm OUT]
Functional run: tick returns the number of tick calls / 2 (so durations are meaningless); the result fields rms/peak/frames/sbc_frames are exact and are compared with the host
run of the same sources (bench_host). --count-packets N: a second pass counts the executed Thumb instructions per decode (and per SBC encode with --mode sbc) of the first N packets."""
import argparse, struct, sys, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import f3lb
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE, UcError
from unicorn.arm_const import *
try:
    from unicorn.unicorn_const import UC_CPU_ARM_CORTEX_M4
except ImportError:
    UC_CPU_ARM_CORTEX_M4 = None

TICK, DELAY = 0x2c288ef4, 0x2c2be4f8
FIELDS = ("magic clip clip_len mode passes stack_bytes dly_per_ms decoder sbc pcm fifo state err pass packet heartbeat frames dec_ms enc_ms wall_ms max_dec_ms max_enc_ms "
          "late_frames sbc_frames sbc_bytes hist0 hist1 hist2 hist3 hist4 hist5 hist6 hist7 stack_used calib rms peak").split()
assert len(FIELDS) == 37
RAM, RAM_SIZE = 0x3c000000, 0x800000
CB_MAGIC, CB_ABI = 0x31424f43, 1


def run(a):
    data = Path(a.plugin).read_bytes(); lib = f3lb.parse(data, expect_id="opuscodec", expect_abi=CB_ABI)
    clip = Path(a.clip).read_bytes()
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    if UC_CPU_ARM_CORTEX_M4 is not None: uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
    uc.mem_map(RAM, RAM_SIZE); uc.mem_map(0x2c200000, 0x100000)
    uc.mem_write(0x2c200000, b"\x70\x47" * 0x80000)                                   # bx lr everywhere in the firmware window: the stubbed calls return immediately
    state = dict(ticks=0, n=0, marks=[], counting=False, pcm=[]); pcm_addr = [0]

    def on_tick(uc, addr, size, ud):
        state["ticks"] += 1
        uc.reg_write(UC_ARM_REG_R0, state["ticks"] // 2)
        state["marks"].append(state["n"])
        if a.dump_all:                                                     # tick call after the decode of a packet: 1 = start, then t0, t1 (decode done) [, t1b, t2 in sbc mode]
            per = 4 if a.mode == "sbc" else 2
            if state["ticks"] >= 3 and (state["ticks"] - 3) % per == 0: state["pcm"].append(bytes(uc.mem_read(pcm_addr[0], 960 * 4)))
    def on_delay(uc, addr, size, ud): uc.emu_stop()
    uc.hook_add(UC_HOOK_CODE, on_tick, begin=TICK, end=TICK); uc.hook_add(UC_HOOK_CODE, on_delay, begin=DELAY, end=DELAY)
    def on_insn(uc, addr, size, ud): state["n"] += 1

    # the loader: the plugin file block at an 8-aligned heap-like address, relocated exactly as lb_relocate does
    base = RAM + 0x1000; uc.mem_write(base, data)
    img = base + f3lb.HEADER_SIZE; delta = (img - f3lb.LINK_BASE) & 0xffffffff
    for off in lib["relocs"]:
        w = struct.unpack("<I", uc.mem_read(img + off, 4))[0]; uc.mem_write(img + off, struct.pack("<I", (w + delta) & 0xffffffff))
    anchor = img + lib["app_off"]
    magic, abi, dec_fn, sbc_fn, thr_fn = struct.unpack("<5I", bytes(uc.mem_read(anchor, 20)))
    assert (magic, abi) == (CB_MAGIC, CB_ABI), "anchor magic/ABI %#x %d" % (magic, abi)
    stub = RAM + 0x800; uc.mem_write(stub, b"\x70\x47")

    def call(fn, *args):
        for i, v in enumerate(args): uc.reg_write(UC_ARM_REG_R0 + i, v)
        uc.reg_write(UC_ARM_REG_SP, RAM + 0x7f0000); uc.reg_write(UC_ARM_REG_LR, stub | 1)
        uc.emu_start(fn, stub); return uc.reg_read(UC_ARM_REG_R0)
    dec_bytes, sbc_bytes = call(dec_fn), call(sbc_fn)
    print("plugin ok: image %d bytes at %#x, %d relocations; decoder state %d bytes, SBC state %d bytes (32-bit, from the ARM build)" % (len(lib["image"]), img, len(lib["relocs"]), dec_bytes, sbc_bytes))

    heap = RAM + 0x100000
    def alloc(n):
        nonlocal heap
        p = heap; heap = (heap + n + 7) & ~7; return p
    clip_addr = alloc(len(clip)); uc.mem_write(clip_addr, clip)
    ctx = alloc(37 * 4); dec = alloc(dec_bytes); sbc = alloc(sbc_bytes); pcm = alloc(960 * 4); fifo = alloc((960 + 128) * 4)
    pcm_addr[0] = pcm
    stack_real = max(a.stack, 0x10000); stack_lo = alloc(stack_real); top = stack_lo + stack_real - 16
    v = dict.fromkeys(FIELDS, 0)
    v.update(magic=CB_MAGIC, clip=clip_addr, clip_len=len(clip), mode={"decode": 0, "sbc": 1, "calib": 2}[a.mode], passes=a.passes, stack_bytes=0 if a.no_paint else a.stack, dly_per_ms=1, decoder=dec, sbc=sbc, pcm=pcm, fifo=fifo)
    uc.mem_write(ctx, struct.pack("<37I", *(v[k] for k in FIELDS)))
    if a.count_packets:
        uc.mem_write(ctx + FIELDS.index("passes") * 4, struct.pack("<I", 1))        # counting: one pass; the clip is truncated by the caller
        uc.hook_add(UC_HOOK_CODE, on_insn)
    if a.trace:
        import collections; last = collections.deque(maxlen=a.trace)
        uc.hook_add(UC_HOOK_CODE, lambda uc, addr, size, ud: last.append(addr))
    uc.reg_write(UC_ARM_REG_SP, top); uc.reg_write(UC_ARM_REG_R0, ctx); uc.reg_write(UC_ARM_REG_LR, stub | 1)
    t0 = time.time()
    try:
        uc.emu_start(thr_fn, 0)                                                      # runs until the thread parks in os_delay (the hook stops the emulation)
    except UcError as e:
        sys.exit("emulation error %s at pc %#x" % (e, uc.reg_read(UC_ARM_REG_PC)))
    secs = time.time() - t0
    if a.trace:
        seq = list(last); k = next((i for i, x in enumerate(seq) if 0x2c200000 <= x < 0x2c300000), 0)
        print('around first firmware-window entry:', ' '.join('%#x' % (x - img) if img <= x < img + len(lib['image']) else '%#x' % x for x in seq[max(0, k - 25):k + 6]))
    print('stopped at pc %#x ticks %d' % (uc.reg_read(UC_ARM_REG_PC), state['ticks']))
    out = dict(zip(FIELDS, struct.unpack("<37I", bytes(uc.mem_read(ctx, 37 * 4)))))
    print("run: state %d err %d frames %d sbc_frames %d sbc_bytes %d rms %d peak %d stack_used %d (of %d)  [%.1f s emulation, %d instructions counted]" %
          (out["state"], out["err"], out["frames"], out["sbc_frames"], out["sbc_bytes"], out["rms"], out["peak"], out["stack_used"], a.stack, secs, state["n"]))
    if a.dump_all: Path(a.dump_all).write_bytes(b"".join(state["pcm"]))
    if a.dump_pcm: Path(a.dump_pcm).write_bytes(bytes(uc.mem_read(pcm, 960 * 4)))
    if a.count_packets:
        m = state["marks"][1:]; per = 4 if a.mode == "sbc" else 2           # tick calls per packet: t0, t1 [, t1b, t2 in sbc mode]; the very first call (run start) is dropped
        npk = len(m) // per
        decs = [m[k * per + 1] - m[k * per] for k in range(npk)]
        print("executed Thumb instructions per decoded packet over %d packets: min %d avg %d max %d  (= %.1f / %.1f / %.1f MHz-eq at one instruction per cycle, 50 packets/s)"
              % (npk, min(decs), sum(decs) // npk, max(decs), min(decs) * 50e-6, sum(decs) / npk * 50e-6, max(decs) * 50e-6))
        if a.mode == "sbc":
            encs = [m[k * per + 3] - m[k * per + 2] for k in range(npk)]
            print("executed Thumb instructions for the SBC encoding of one packet's PCM (%.2f frames of 128): avg %d, %d per 128-sample frame (%.1f MHz-eq at 375 frames/s)"
                  % (out["sbc_frames"] / npk, sum(encs) // npk, sum(encs) // out["sbc_frames"], sum(encs) / out["sbc_frames"] * 375e-6))
    return out


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("plugin"); ap.add_argument("clip"); ap.add_argument("--mode", choices=["decode", "sbc", "calib"], default="decode")
    ap.add_argument("--passes", type=int, default=1); ap.add_argument("--stack", type=int, default=0x6000); ap.add_argument("--count-packets", type=int, default=0); ap.add_argument("--dump-pcm"); ap.add_argument("--dump-all", help="write every decoded frame (s16le stereo) to this file"); ap.add_argument("--trace", type=int, default=0); ap.add_argument("--no-paint", action="store_true", help="do not paint the stack (stack_used is then 0)")
    a = ap.parse_args(); out = run(a)
    return 0 if out["state"] == 2 and out["err"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
