#!/usr/bin/env python3
"""Build the Opus benchmark band app (opusbench_app.c) into a normal .f3x with the project's builder (watch/f3x_builder.py, the pinned toolkit).
Runs in the project container:  scripts/dev python3 watch/codec-study/build_bench.py [--out build/codec/opus_bench.f3x]
The app is NOT part of watch/build.py or the companion's bundled set (scripts/bundle_f3x.py); see docs/music-opus.md ("Other codecs") for how it reaches the band."""
import argparse, os, subprocess
from pathlib import Path

HERE = Path(__file__).resolve().parent
ap = argparse.ArgumentParser(); ap.add_argument("--out", type=Path, default=Path("build/codec/opus_bench.f3x")); ap.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
a = ap.parse_args()
out = a.out.resolve(); out.parent.mkdir(parents=True, exist_ok=True)
os.environ["F3X_TOOLKIT"] = str(a.toolkit.resolve())
from PIL import Image, ImageDraw
S = 4
im = Image.new("RGBA", (64 * S, 64 * S), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
d.ellipse((0, 0, 64 * S - 1, 64 * S - 1), fill=(120, 60, 170))                       # purple disc, a stopwatch: the app times a decoder
d.ellipse((14 * S, 18 * S, 50 * S, 54 * S), outline=(255, 255, 255), width=5 * S)
d.rectangle((28 * S, 8 * S, 36 * S, 14 * S), fill=(255, 255, 255))
d.line((32 * S, 36 * S, 32 * S, 25 * S), fill=(255, 255, 255), width=4 * S); d.line((32 * S, 36 * S, 41 * S, 31 * S), fill=(255, 255, 255), width=4 * S)
icon = out.with_suffix(".png"); im.resize((64, 64), Image.Resampling.BOX).save(icon)
builder = HERE.parent / "f3x_builder.py"
subprocess.run(["python3", "-I", str(builder), str(HERE / "opusbench_app.c"), str(out), "--name", "Opus bench", "--icon", str(icon)], check=True)
subprocess.run(["python3", "-I", str(builder), "--check", str(out)], check=True)
