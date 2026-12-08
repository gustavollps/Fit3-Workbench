#!/usr/bin/env python3
"""Build the Opus codec plugin (libopus CELT fixed-point decoder + libsbc encoder + benchmark thread) into an F3LB library file.
Runs where arm-none-eabi-gcc/ld/nm/objcopy are on the PATH and the toolkit is at F3X_TOOLKIT (default /opt/fit3-toolkit): the project container, e.g.
  scripts/dev python3 watch/codec-study/plugin_build.py --out build/codec/opuscodec.f3lb [--opt O2|Os]
Same recipe as every .f3x (the toolkit's two-link relocation trick, f3x._link: no .data/.bss, no undefined symbols, so no libc or libgcc), but the image is built
from 18 objects instead of one source, joined with `ld -r`, and wrapped in the F3LB header (f3lb.py) instead of the .f3x one. The toolkit is not modified.
`--check FILE` validates a built file. Writes next to OUT: OUT.stack-usage.txt (the compiler's per-function stack listing) for the static stack figures."""
import argparse, os, struct, subprocess, sys, tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import f3lb

CB_ABI = 1                                  # codec_api.h CB_ABI (a unit test compares the two)
LIB_ID = "opuscodec"
OPUS = HERE / "third_party/opus-1.6.1"
SBC = HERE.parent.parent / "android/app/src/main/cpp/libsbc"
CELT_SOURCES = ["bands", "celt", "celt_decoder", "celt_lpc", "cwrs", "entcode", "entdec", "entenc", "kiss_fft", "laplace", "mathops", "mdct", "modes", "pitch", "quant_bands", "rate", "vq"]
BASE_FLAGS = ["-mcpu=cortex-m4", "-mthumb", "-mfloat-abi=soft", "-ffreestanding", "-fno-builtin", "-fno-pic", "-fno-stack-protector", "-fno-exceptions",
              "-fno-tree-loop-distribute-patterns", "-ffunction-sections", "-fdata-sections", "-fstack-usage"]
DEFS = ["-DHAVE_CONFIG_H", "-DFIT3_BAND"]
INCLUDES = [HERE / "opus_config", OPUS / "celt", OPUS / "include", SBC, HERE]


def run(*a):
    r = subprocess.run([str(x) for x in a], capture_output=True, text=True)
    if r.returncode:
        raise SystemExit("%s failed:\n%s%s" % (" ".join(str(x) for x in a[:2]), r.stdout, r.stderr))
    return r.stdout


def build(out, opt, edsp=True):
    toolkit = Path(os.environ.get("F3X_TOOLKIT", "/opt/fit3-toolkit")).resolve()
    sys.path.insert(0, str(toolkit / "src/f3x"))
    import f3x                                                       # the toolkit's linker/relocation steps (its _link refuses .data/.bss and undefined symbols)
    wd = Path(tempfile.mkdtemp(prefix="opuscodec_"))
    inc = ["-I" + str(i) for i in INCLUDES]
    units = [(OPUS / "celt" / (n + ".c"), False) for n in CELT_SOURCES] + [(SBC / "sbc.c", False), (SBC / "bits.c", False), (HERE / "opus_plugin.c", True)]
    objs = []
    for src, strict in units:
        o = wd / (src.stem + ".o")
        run("arm-none-eabi-gcc", *BASE_FLAGS, opt, "-Wall", *(["-Werror"] if strict else []), *DEFS, *([] if edsp else ["-UFIT3_BAND"]), *inc, "-c", src, "-o", o)   # third-party files: warnings shown, never errors
        objs.append(o)
    joined = wd / "plugin.o"
    run("arm-none-eabi-ld", "-r", "-o", joined, *objs)
    a, sa = f3x._link(str(joined), f3x.LINK_BASE, str(wd), "a"); b, sb = f3x._link(str(joined), f3x.OTHER_BASE, str(wd), "b")
    if len(a) != len(b) or "f3x_app" not in sa: raise SystemExit("the two links differ in size, or f3x_app is missing")
    delta = f3x.OTHER_BASE - f3x.LINK_BASE; rel = []
    for i in range(0, len(a), 4):
        if a[i:i + 4] != b[i:i + 4]:
            if struct.unpack_from("<I", b, i)[0] - struct.unpack_from("<I", a, i)[0] != delta: raise SystemExit("the word at offset %#x differs between the links by something other than the base: cannot relocate" % i)
            rel.append(i)
    relset = set(rel)
    if any(a[j] != b[j] for j in range(len(a)) if j // 4 * 4 not in relset): raise SystemExit("bytes differ between the links outside whole words")
    data = f3lb.pack(LIB_ID, CB_ABI, a, sa["f3x_app"] - f3x.LINK_BASE, rel)
    Path(out).parent.mkdir(parents=True, exist_ok=True); Path(out).write_bytes(data)
    su = sorted((l.split("\t") for o in objs for l in Path(str(o)[:-2] + ".su").read_text().splitlines()), key=lambda r: -int(r[1]))
    Path(str(out) + ".stack-usage.txt").write_text("".join("%s\t%s\t%s\n" % (r[1], r[2], r[0].split(":")[-1] if ":" in r[0] else r[0]) for r in su))
    sizes = run("arm-none-eabi-size", "-A", str(wd / "app_a.elf")).splitlines()
    print("wrote %s: %d bytes (image %d, %d relocations, relocation list %d bytes), opt %s" % (out, len(data), len(a), len(rel), len(data) - 64 - len(a), opt))
    for l in sizes[:3]: print(" ", l)
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0]); ap.add_argument("--out"); ap.add_argument("--opt", default="O2", choices=["Os", "O2", "O3"]); ap.add_argument("--check"); ap.add_argument("--no-edsp", action="store_true", help="do not use the ARM inline-asm fixed-point macros (celt/arm/fixed_armv5e.h)")
    a = ap.parse_args()
    if a.check:
        d = f3lb.parse(Path(a.check).read_bytes(), expect_id=LIB_ID, expect_abi=CB_ABI)
        print("%s: ok, id %s ABI %d image %d bytes %d relocations anchor +%#x" % (a.check, d["id"], d["abi"], len(d["image"]), len(d["relocs"]), d["app_off"])); return 0
    if not a.out: ap.error("--out is required")
    return build(a.out, "-" + a.opt, not a.no_edsp)


if __name__ == "__main__":
    sys.exit(main())
