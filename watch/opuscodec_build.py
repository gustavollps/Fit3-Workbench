#!/usr/bin/env python3
"""Build the Music engine's Opus codec plugin (opuscodec.c: libopus CELT fixed-point decoder + libsbc encoder, ABI 2 of opuscodec_api.h) into an F3LB library file.
Same recipe, toolchain and flags as codec-study/plugin_build.py (the benchmark plugin, ABI 1), which this script imports for the shared parts (sources, flags, linker steps) without modifying it:
  scripts/dev python3 watch/opuscodec_build.py --out build/codec/opuscodec_engine.f3lb [--opt O2|Os] [--no-edsp]
Push the result as the library `opuscodec` (/user/appdata/music/opuscodec.f3x): scripts/band-install push opuscodec FILE (docs/install.md). `--check FILE` validates a built file.
Writes OUT.stack-usage.txt (the compiler's per-function stack listing) and prints the sizes."""
import argparse, os, struct, sys, tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "codec-study"))
import f3lb, plugin_build as pb

OC_ABI = 2                                  # opuscodec_api.h OC_ABI (opusengine_test.c compares the two)
LIB_ID = "opuscodec"


def build(out, opt, edsp=True):
    toolkit = Path(os.environ.get("F3X_TOOLKIT", "/opt/fit3-toolkit")).resolve()
    sys.path.insert(0, str(toolkit / "src/f3x"))
    import f3x
    wd = Path(tempfile.mkdtemp(prefix="opuscodec_engine_"))
    inc = ["-I" + str(i) for i in pb.INCLUDES]     # opuscodec.c finds opuscodec_api.h next to itself
    units = [(pb.OPUS / "celt" / (n + ".c"), False) for n in pb.CELT_SOURCES] + [(pb.SBC / "sbc.c", False), (pb.SBC / "bits.c", False), (HERE / "opuscodec.c", True)]
    objs = []
    for src, strict in units:
        o = wd / (src.stem + ".o")
        pb.run("arm-none-eabi-gcc", *pb.BASE_FLAGS, opt, "-Wall", *(["-Werror"] if strict else []), *pb.DEFS, *([] if edsp else ["-UFIT3_BAND"]), *inc, "-c", src, "-o", o)
        objs.append(o)
    joined = wd / "plugin.o"
    pb.run("arm-none-eabi-ld", "-r", "-o", joined, *objs)
    a, sa = f3x._link(str(joined), f3x.LINK_BASE, str(wd), "a"); b, sb = f3x._link(str(joined), f3x.OTHER_BASE, str(wd), "b")
    if len(a) != len(b) or "f3x_app" not in sa: raise SystemExit("the two links differ in size, or f3x_app is missing")
    delta = f3x.OTHER_BASE - f3x.LINK_BASE; rel = []
    for i in range(0, len(a), 4):
        if a[i:i + 4] != b[i:i + 4]:
            if struct.unpack_from("<I", b, i)[0] - struct.unpack_from("<I", a, i)[0] != delta: raise SystemExit("the word at offset %#x differs between the links by something other than the base: cannot relocate" % i)
            rel.append(i)
    relset = set(rel)
    if any(a[j] != b[j] for j in range(len(a)) if j // 4 * 4 not in relset): raise SystemExit("bytes differ between the links outside whole words")
    data = f3lb.pack(LIB_ID, OC_ABI, a, sa["f3x_app"] - f3x.LINK_BASE, rel)
    Path(out).parent.mkdir(parents=True, exist_ok=True); Path(out).write_bytes(data)
    su = sorted((l.split("\t") for o in objs for l in Path(str(o)[:-2] + ".su").read_text().splitlines()), key=lambda r: -int(r[1]))
    Path(str(out) + ".stack-usage.txt").write_text("".join("%s\t%s\t%s\n" % (r[1], r[2], r[0].split(":")[-1] if ":" in r[0] else r[0]) for r in su))
    print("wrote %s: %d bytes (image %d, %d relocations, relocation list %d bytes), opt %s" % (out, len(data), len(a), len(rel), len(data) - 64 - len(a), opt))
    for l in pb.run("arm-none-eabi-size", "-A", str(wd / "app_a.elf")).splitlines()[:3]: print(" ", l)
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0]); ap.add_argument("--out"); ap.add_argument("--opt", default="O2", choices=["Os", "O2", "O3"]); ap.add_argument("--check")
    ap.add_argument("--no-edsp", action="store_true", help="do not use the ARM inline-asm fixed-point macros (celt/arm/fixed_armv5e.h)")
    a = ap.parse_args()
    if a.check:
        d = f3lb.parse(Path(a.check).read_bytes(), expect_id=LIB_ID, expect_abi=OC_ABI)
        print("%s: ok, id %s ABI %d image %d bytes %d relocations anchor +%#x" % (a.check, d["id"], d["abi"], len(d["image"]), len(d["relocs"]), d["app_off"])); return 0
    if not a.out: ap.error("--out is required")
    return build(a.out, "-" + a.opt, not a.no_edsp)


if __name__ == "__main__":
    sys.exit(main())
