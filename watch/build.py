#!/usr/bin/env python3
"""Build only the app. Does not read firmware or access Bluetooth."""
import argparse
import os
from pathlib import Path
import subprocess

PIN = "c9ecea8a3278553c3e768d648dc090fc4725de4f"
parser = argparse.ArgumentParser()
parser.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
parser.add_argument("--out", type=Path, default=Path("build/watch/home_controls.f3x"))
parser.add_argument("--probe-out", type=Path, default=Path("build/watch/sensor_probe.f3x"))
parser.add_argument("--step-probe-out", type=Path, default=Path("build/watch/step_probe.f3x"))
parser.add_argument("--level-out", type=Path, default=Path("build/watch/level.f3x"))
parser.add_argument("--map-probe-out", type=Path, default=Path("build/watch/map_probe.f3x"))
parser.add_argument("--map-app-out", type=Path, default=Path("build/watch/map_app.f3x"))
parser.add_argument("--todo-out", type=Path, default=Path("build/watch/todo.f3x"))
parser.add_argument("--reply-stub-out", type=Path, default=Path("build/watch/reply_stub.f3x"))
parser.add_argument("--kbd-out", type=Path, default=Path("build/watch/kbd_app.f3x"))
parser.add_argument("--seq-probe-out", type=Path, default=Path("build/watch/seq_probe.f3x"))
parser.add_argument("--notice-probe-out", type=Path, default=Path("build/watch/notice_probe.f3x"))
parser.add_argument("--notice-dump-out", type=Path, default=Path("build/watch/notice_dump.f3x"))
parser.add_argument("--shortcuts-out", type=Path, default=Path("build/watch/shortcuts.f3x"))
parser.add_argument("--gps-pin-test-out", type=Path, default=Path("build/watch/gps_pin_test.f3x"))
parser.add_argument("--tick-test-out", type=Path, default=Path("build/watch/tick_test.f3x"))
parser.add_argument("--tick-fault-out", type=Path, default=Path("build/watch/tick_fault.f3x"))
parser.add_argument("--flag-probe-out", type=Path, default=Path("build/watch/flag_probe.f3x"))
parser.add_argument("--list-probe-out", type=Path, default=Path("build/watch/list_probe.f3x"))
parser.add_argument("--bt-probe-out", type=Path, default=Path("build/watch/bt_probe.f3x"))
parser.add_argument("--fs-probe-out", type=Path, default=Path("build/watch/fs_probe.f3x"))
parser.add_argument("--gesture-probe-out", type=Path, default=Path("build/watch/gesture_probe.f3x"))
parser.add_argument("--space-probe-out", type=Path, default=Path("build/watch/space_probe.f3x"))
parser.add_argument("--opus-bench-out", type=Path, default=Path("build/watch/opus_bench.f3x"))
parser.add_argument("--flag-arm-out", type=Path, default=Path("build/watch/flag_arm.f3x"))
parser.add_argument("--gps-pin-check-out", type=Path, default=Path("build/watch/gps_pin_check.f3x"))
parser.add_argument("--reader-out", type=Path, default=Path("build/watch/reader_app.f3x"))
parser.add_argument("--photo-out", type=Path, default=Path("build/watch/photo_app.f3x"))
parser.add_argument("--whatsapp-viewer-out", type=Path, default=Path("build/watch/whatsapp_viewer.f3x"))
parser.add_argument("--ntfy-viewer-out", type=Path, default=Path("build/watch/ntfy_viewer.f3x"))
parser.add_argument("--battery-out", type=Path, default=Path("build/watch/battery.f3x"))
parser.add_argument("--music-out", type=Path, default=Path("build/watch/music_app.f3x"))
parser.add_argument("--sets-out", type=Path, default=Path("build/watch/sets_timer.f3x"))
# Optional targeted builds use the same recipes and icons as a full bundle build.
APP_OUTPUTS = {
    "home_controls": "out", "sets_timer": "sets_out", "sensor_probe": "probe_out",
    "step_probe": "step_probe_out", "level": "level_out", "todo": "todo_out",
    "map_probe": "map_probe_out", "map_app": "map_app_out", "notice_probe": "notice_probe_out", "reply_stub": "reply_stub_out", "kbd_app": "kbd_out", "seq_probe": "seq_probe_out",
    "notice_dump": "notice_dump_out", "shortcuts": "shortcuts_out", "gps_pin_test": "gps_pin_test_out",
    "tick_test": "tick_test_out", "tick_fault": "tick_fault_out", "flag_probe": "flag_probe_out",
    "bt_probe": "bt_probe_out", "list_probe": "list_probe_out", "space_probe": "space_probe_out", "fs_probe": "fs_probe_out", "gesture_probe": "gesture_probe_out", "flag_arm": "flag_arm_out",
    "gps_pin_check": "gps_pin_check_out", "photo_app": "photo_out", "reader_app": "reader_out", "whatsapp_viewer": "whatsapp_viewer_out", "ntfy_viewer": "ntfy_viewer_out", "battery": "battery_out", "music_app": "music_out", "opus_bench": "opus_bench_out",
}
parser.add_argument("--only", choices=APP_OUTPUTS, help="build only this app (use the bundle filename stem)")
parser.add_argument("--single-out", type=Path, help="output path for --only")
parser.add_argument("--music-hash-probe", action="store_true", help="experimental local-only Music hash diagnostic; targeted Music build only")
args = parser.parse_args()
if args.music_hash_probe and args.only != "music_app":
    parser.error("--music-hash-probe requires --only music_app")
if args.single_out and not args.only:
    parser.error("--single-out requires --only")
if args.single_out:
    setattr(args, APP_OUTPUTS[args.only], args.single_out)
if args.only:
    getattr(args, APP_OUTPUTS[args.only]).resolve().parent.mkdir(parents=True, exist_ok=True)
toolkit = args.toolkit.resolve()
revision = subprocess.check_output(["git", "-C", str(toolkit), "rev-parse", "HEAD"], text=True).strip()
if revision != PIN:
    raise SystemExit(f"Unsupported toolkit revision: {revision}; expected {PIN}")
source = Path(__file__).resolve().parent / "home_controls.c"
builder = Path(__file__).resolve().parent / "f3x_builder.py"
os.environ["F3X_TOOLKIT"] = str(toolkit)
if not args.only or args.only == "home_controls":
    subprocess.run(["python3", "-I", str(builder), str(source), str(args.out.resolve()), "--icon-kind", "hub"], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.out.resolve())], check=True)
# Sets timer: icon drawn here (64 x 64 PNG with transparency), then quantised by the toolkit builder.
from PIL import Image, ImageDraw

# Render at four samples per axis, then average coverage into RGBA. The F3X
# indexed palette retains partial alpha and blends these edges over the Hub row.
ICON_SCALE = 4

class IconDraw:
    def __init__(self):
        self.image = Image.new("RGBA", (64 * ICON_SCALE, 64 * ICON_SCALE), (0, 0, 0, 0))
        self.draw = ImageDraw.Draw(self.image)

    def _box(self, xy):
        x0, y0, x1, y1 = xy
        return (x0 * ICON_SCALE, y0 * ICON_SCALE, (x1 + 1) * ICON_SCALE - 1, (y1 + 1) * ICON_SCALE - 1)

    def ellipse(self, xy, **kw):
        if "width" in kw: kw["width"] *= ICON_SCALE
        self.draw.ellipse(self._box(xy), **kw)

    def rectangle(self, xy, **kw):
        self.draw.rectangle(self._box(xy), **kw)

    def rounded_rectangle(self, xy, radius, **kw):
        self.draw.rounded_rectangle(self._box(xy), radius=radius * ICON_SCALE, **kw)

    def line(self, xy, **kw):
        if "width" in kw: kw["width"] *= ICON_SCALE
        self.draw.line(tuple(v * ICON_SCALE for v in xy), **kw)

    def polygon(self, points, **kw):
        self.draw.polygon([(x * ICON_SCALE, y * ICON_SCALE) for x, y in points], **kw)

    def save(self, path):
        self.image.resize((64, 64), Image.Resampling.BOX).save(path)
if not args.only or args.only == "sets_timer":
    icon = args.sets_out.resolve().with_suffix(".png")
    d = IconDraw()   # transparent outside the circle
    d.ellipse((0, 0, 63, 63), fill=(40, 120, 220))
    d.ellipse((14, 16, 50, 52), outline=(255, 255, 255), width=5)
    d.rectangle((28, 8, 36, 14), fill=(255, 255, 255))
    d.line((32, 34, 32, 23), fill=(255, 255, 255), width=4); d.line((32, 34, 41, 34), fill=(255, 255, 255), width=4)
    d.save(icon)
    sets = Path(__file__).resolve().parent / "sets_timer.c"
    subprocess.run(["python3", "-I", str(builder), str(sets), str(args.sets_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.sets_out.resolve())], check=True)
# Sensor probe (experiment, docs/sensors.md): a green crosshair icon.
if not args.only or args.only == "sensor_probe":
    icon = args.probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(30, 140, 90))
    d.ellipse((16, 16, 48, 48), outline=(255, 255, 255), width=4)
    d.line((32, 6, 32, 58), fill=(255, 255, 255), width=3); d.line((6, 32, 58, 32), fill=(255, 255, 255), width=3)
    d.ellipse((27, 27, 37, 37), fill=(255, 255, 255))
    d.save(icon)
    probe = Path(__file__).resolve().parent / "sensor_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(probe), str(args.probe_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.probe_out.resolve())], check=True)
# Step counter diagnostic: a white footprint on green.
if not args.only or args.only == "step_probe":
    icon = args.step_probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(30, 140, 90))
    d.ellipse((22, 25, 40, 50), fill=(255, 255, 255))
    for x, y, r in ((23, 19, 4), (31, 15, 4), (39, 17, 3), (45, 22, 3)):
        d.ellipse((x-r, y-r, x+r, y+r), fill=(255, 255, 255))
    d.save(icon)
    step_probe = Path(__file__).resolve().parent / "step_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(step_probe), str(args.step_probe_out.resolve()), "--name", "Step probe", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.step_probe_out.resolve())], check=True)
# Level: a spirit-level bubble icon.
if not args.only or args.only == "level":
    icon = args.level_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(150, 90, 30))
    d.rounded_rectangle((6, 22, 57, 42), radius=10, fill=(235, 235, 235))
    d.ellipse((26, 26, 38, 38), fill=(60, 180, 90))
    d.line((22, 24, 22, 40), fill=(90, 90, 90), width=2); d.line((42, 24, 42, 40), fill=(90, 90, 90), width=2)
    d.save(icon)
    level = Path(__file__).resolve().parent / "level.c"
    subprocess.run(["python3", "-I", str(builder), str(level), str(args.level_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.level_out.resolve())], check=True)
# To-do: a check-list icon (docs/todo-sync.md).
if not args.only or args.only == "todo":
    icon = args.todo_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(60, 160, 100))
    for y in (20, 32, 44):
        d.line((14, y, 21, y + 5), fill=(255, 255, 255), width=3); d.line((21, y + 5, 28, y - 4), fill=(255, 255, 255), width=3)   # a tick
        d.line((34, y, 50, y), fill=(255, 255, 255), width=3)
    d.save(icon)
    todo = Path(__file__).resolve().parent / "todo_app.c"
    subprocess.run(["python3", "-I", str(builder), str(todo), str(args.todo_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.todo_out.resolve())], check=True)
# Map probe (experiment, docs/map-feasibility.md): a road-network icon.
if not args.only or args.only == "map_probe":
    icon = args.map_probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(40, 70, 140))
    d.line((8, 44, 26, 30), fill=(255, 255, 255), width=4); d.line((26, 30, 40, 38), fill=(255, 255, 255), width=4); d.line((40, 38, 56, 16), fill=(255, 255, 255), width=4)
    d.line((14, 14, 30, 30), fill=(150, 160, 190), width=3); d.line((26, 56, 40, 38), fill=(150, 160, 190), width=3)
    d.ellipse((34, 32, 46, 44), fill=(255, 165, 0))
    d.save(icon)
    map_probe = Path(__file__).resolve().parent / "map_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(map_probe), str(args.map_probe_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.map_probe_out.resolve())], check=True)
# Map app (docs/map-app.md): a folded map with an orange route and a cyan position dot.
if not args.only or args.only == "map_app":
    icon = args.map_app_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(30, 110, 80))
    d.polygon([(12, 18), (25, 13), (39, 18), (52, 13), (52, 46), (39, 51), (25, 46), (12, 51)], fill=(235, 235, 225))
    d.line((25, 13, 25, 46), fill=(170, 170, 160), width=2); d.line((39, 18, 39, 51), fill=(170, 170, 160), width=2)
    d.line((16, 44, 26, 34), fill=(255, 140, 0), width=4); d.line((26, 34, 36, 38), fill=(255, 140, 0), width=4); d.line((36, 38, 47, 22), fill=(255, 140, 0), width=4)
    d.ellipse((42, 17, 52, 27), fill=(0, 200, 230))
    d.save(icon)
    map_app = Path(__file__).resolve().parent / "map_app.c"
    subprocess.run(["python3", "-I", str(builder), str(map_app), str(args.map_app_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.map_app_out.resolve())], check=True)
# Notice probe (experiment, docs/band-data-paths.md section 10): a speech bubble with a check.
if not args.only or args.only == "notice_probe":
    icon = args.notice_probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(140, 60, 160))
    d.rounded_rectangle((12, 14, 52, 42), radius=8, fill=(255, 255, 255))
    d.polygon([(20, 40), (20, 52), (32, 40)], fill=(255, 255, 255))
    d.line((22, 28, 29, 35), fill=(140, 60, 160), width=4); d.line((29, 35, 42, 21), fill=(140, 60, 160), width=4)
    d.save(icon)
    notice_probe = Path(__file__).resolve().parent / "notice_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(notice_probe), str(args.notice_probe_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.notice_probe_out.resolve())], check=True)
# Reply stub (test app, watch/reply_host.c): a speech bubble with a check mark.
if not args.only or args.only == "reply_stub":
    icon = args.reply_stub_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(40, 120, 190))
    d.rounded_rectangle((12, 14, 52, 42), radius=8, fill=(255, 255, 255))
    d.polygon([(20, 40), (20, 52), (32, 40)], fill=(255, 255, 255))
    d.line((22, 28, 29, 35), fill=(40, 120, 190), width=4); d.line((29, 35, 42, 21), fill=(40, 120, 190), width=4)
    d.save(icon)
    reply_stub = Path(__file__).resolve().parent / "reply_stub.c"
    subprocess.run(["python3", "-I", str(builder), str(reply_stub), str(args.reply_stub_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.reply_stub_out.resolve())], check=True)
# Keyboard (docs/kbd-app.md): a white keyboard on a teal disc.
if not args.only or args.only == "kbd_app":
    icon = args.kbd_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(30, 140, 130))
    d.rounded_rectangle((8, 18, 55, 46), radius=6, fill=(255, 255, 255))
    for row, y in enumerate((22, 30)):
        for i in range(6 - row):
            x = 12 + row * 3 + i * 7
            d.rectangle((x, y, x + 4, y + 4), fill=(30, 140, 130))
    d.rectangle((20, 38, 43, 42), fill=(30, 140, 130))
    d.save(icon)
    kbd = Path(__file__).resolve().parent / "kbd_app.c"
    subprocess.run(["python3", "-I", str(builder), str(kbd), str(args.kbd_out.resolve()), "--name", "Keyboard", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.kbd_out.resolve())], check=True)
# Reserved seq probe (experiment, docs/ble-reserved-seq-probe.md): a speech bubble with an exclamation mark.
if not args.only or args.only == "seq_probe":
    icon = args.seq_probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(190, 90, 40))
    d.rounded_rectangle((12, 14, 52, 42), radius=8, fill=(255, 255, 255))
    d.polygon([(20, 40), (20, 52), (32, 40)], fill=(255, 255, 255))
    d.rectangle((30, 19, 34, 31), fill=(190, 90, 40)); d.rectangle((30, 34, 34, 38), fill=(190, 90, 40))
    d.save(icon)
    seq_probe = Path(__file__).resolve().parent / "seq_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(seq_probe), str(args.seq_probe_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.seq_probe_out.resolve())], check=True)
# Notice dump (diagnostic, docs/notice-probe.md): a speech bubble with list lines.
if not args.only or args.only == "notice_dump":
    icon = args.notice_dump_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(170, 110, 30))
    d.rounded_rectangle((12, 14, 52, 42), radius=8, fill=(255, 255, 255))
    d.polygon([(20, 40), (20, 52), (32, 40)], fill=(255, 255, 255))
    for y in (21, 28, 35): d.line((19, y, 45, y), fill=(170, 110, 30), width=3)
    d.save(icon)
    notice_dump = Path(__file__).resolve().parent / "notice_dump.c"
    subprocess.run(["python3", "-I", str(builder), str(notice_dump), str(args.notice_dump_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.notice_dump_out.resolve())], check=True)
# Shortcuts (feasibility prototype, docs/shortcuts-feasibility.md): a 2 x 4 grid icon.
if not args.only or args.only == "shortcuts":
    icon = args.shortcuts_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(70, 90, 170))
    for x in (16, 35):
        for y in (14, 33):
            d.rounded_rectangle((x, y, x + 14, y + 14), radius=4, fill=(255, 255, 255))
    d.save(icon)
    shortcuts = Path(__file__).resolve().parent / "shortcuts_app.c"
    subprocess.run(["python3", "-I", str(builder), str(shortcuts), str(args.shortcuts_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.shortcuts_out.resolve())], check=True)
# GPS pin test (band proof of the GPS pin patch's non-hook parts, docs/gps-pin-patch.md): a green map pin over a grey dot.
if not args.only or args.only == "gps_pin_test":
    icon = args.gps_pin_test_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(40, 70, 50))
    d.ellipse((20, 8, 44, 32), fill=(110, 207, 15))
    d.polygon([(21, 26), (43, 26), (32, 50)], fill=(110, 207, 15))
    d.ellipse((28, 16, 36, 24), fill=(40, 70, 50))
    d.ellipse((22, 52, 42, 60), fill=(173, 184, 216))
    d.save(icon)
    gps_pin_test = Path(__file__).resolve().parent / "gps_pin_test.c"
    subprocess.run(["python3", "-I", str(builder), str(gps_pin_test), str(args.gps_pin_test_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.gps_pin_test_out.resolve())], check=True)
# Tick test (diagnostic, docs/tick-test.md): a clock face with a tick mark.
if not args.only or args.only == "tick_test":
    icon = args.tick_test_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(50, 60, 90))
    d.ellipse((10, 10, 53, 53), fill=(255, 255, 255))
    d.line((32, 32, 32, 17), fill=(50, 60, 90), width=3); d.line((32, 32, 44, 38), fill=(50, 60, 90), width=3)
    for x, y in ((32, 12), (32, 51), (12, 32), (51, 32)): d.ellipse((x - 2, y - 2, x + 2, y + 2), fill=(50, 60, 90))
    d.save(icon)
    tick_test = Path(__file__).resolve().parent / "tick_test.c"
    subprocess.run(["python3", "-I", str(builder), str(tick_test), str(args.tick_test_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.tick_test_out.resolve())], check=True)
# Tick fault (diagnostic, docs/tick-test.md "Fault test"): the Tick test clock in red with a cross.
if not args.only or args.only == "tick_fault":
    icon = args.tick_fault_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(150, 30, 30))
    d.ellipse((10, 10, 53, 53), fill=(255, 255, 255))
    d.line((20, 20, 44, 44), fill=(150, 30, 30), width=5); d.line((44, 20, 20, 44), fill=(150, 30, 30), width=5)
    d.save(icon)
    tick_fault = Path(__file__).resolve().parent / "tick_fault.c"
    subprocess.run(["python3", "-I", str(builder), str(tick_fault), str(args.tick_fault_out.resolve()), "--name", "Tick fault", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.tick_fault_out.resolve())], check=True)
# Flag probe (diagnostic, read-only, docs/arming-flag.md): a flag on a grey chip.
if not args.only or args.only == "flag_probe":
    icon = args.flag_probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(60, 66, 80))
    d.rectangle((18, 12, 22, 54), fill=(255, 255, 255))
    d.polygon([(22, 13), (48, 21), (22, 31)], fill=(110, 207, 15))
    d.save(icon)
    flag_probe = Path(__file__).resolve().parent / "flag_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(flag_probe), str(args.flag_probe_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.flag_probe_out.resolve())], check=True)
# List probe (diagnostic, read-only, removed research doc, see git history): a list with three lines and a lens.
if not args.only or args.only == "list_probe":
    icon = args.list_probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(50, 90, 110))
    for y in (16, 27, 38): d.rounded_rectangle((13, y, 41, y + 6), radius=3, fill=(255, 255, 255))
    d.ellipse((36, 34, 52, 50), outline=(110, 207, 15), width=3); d.line((49, 47, 55, 54), fill=(110, 207, 15), width=3)
    d.save(icon)
    list_probe = Path(__file__).resolve().parent / "list_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(list_probe), str(args.list_probe_out.resolve()), "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.list_probe_out.resolve())], check=True)
# Space probe (diagnostic, read-only except one 128-byte result file /user/space.txt, docs/space-probe.md): a storage drum with a free-space gauge.
if not args.only or args.only == "space_probe":
    icon = args.space_probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(40, 70, 110))
    d.rounded_rectangle((16, 12, 47, 51), radius=5, fill=(255, 255, 255))
    d.rectangle((20, 16, 43, 47), fill=(40, 70, 110))
    d.rectangle((20, 33, 43, 47), fill=(110, 207, 15))
    d.save(icon)
    space_probe = Path(__file__).resolve().parent / "space_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(space_probe), str(args.space_probe_out.resolve()), "--name", "Storage manager", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.space_probe_out.resolve())], check=True)
# FS probe (test app, docs/fs-probe.md): validates the firmware directory/stat/unlink calls; writes /user/fsprobe.txt and one scratch file /user/fsprobe.tmp.
if not args.only or args.only == "fs_probe":
    icon = args.fs_probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(70, 60, 110))
    d.rectangle((14, 18, 49, 48), fill=(255, 255, 255))
    d.rectangle((14, 12, 30, 20), fill=(255, 255, 255))
    d.rectangle((18, 26, 45, 29), fill=(70, 60, 110))
    d.rectangle((18, 34, 45, 37), fill=(70, 60, 110))
    d.rectangle((18, 42, 38, 45), fill=(70, 60, 110))
    d.save(icon)
    fs_probe = Path(__file__).resolve().parent / "fs_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(fs_probe), str(args.fs_probe_out.resolve()), "--name", "FS probe", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.fs_probe_out.resolve())], check=True)
# Gesture probe (test app, docs/gestures.md): records labelled accelerometer takes to /user/gesture.bin.
if not args.only or args.only == "gesture_probe":
    icon = args.gesture_probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(150, 60, 30))
    d.line((10, 32, 18, 32, 24, 14, 32, 50, 40, 14, 46, 32, 54, 32), fill=(255, 255, 255), width=5)
    d.save(icon)
    gesture_probe = Path(__file__).resolve().parent / "gesture_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(gesture_probe), str(args.gesture_probe_out.resolve()), "--name", "Gesture probe", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.gesture_probe_out.resolve())], check=True)
# Classic Bluetooth inquiry experiment (test app, docs/bt-audio.md).
if not args.only or args.only == "bt_probe":
    icon = args.bt_probe_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(30, 82, 144))
    d.line((31, 12, 31, 51), fill=(255, 255, 255), width=4)
    d.line((31, 12, 46, 23, 18, 43), fill=(255, 255, 255), width=4)
    d.line((18, 21, 46, 41, 31, 51), fill=(255, 255, 255), width=4)
    d.save(icon)
    probe = Path(__file__).resolve().parent / "bt_probe.c"
    subprocess.run(["python3", "-I", str(builder), str(probe), str(args.bt_probe_out.resolve()), "--name", "BT Discovery", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.bt_probe_out.resolve())], check=True)
    # The resident copy has a tighter cap than the general Hub loader.
    import struct
    with args.bt_probe_out.open("rb") as f:
        hdr = f.read(64)
    image_size, _, reloc_len = struct.unpack_from("<III", hdr, 12)
    limits = (Path(__file__).resolve().parent / "btprobe.h").read_text()
    import re
    def bp_limit(name):
        return int(re.search(r"^#define " + name + r" (\d+)u$", limits, re.M).group(1))
    assert image_size <= bp_limit("BP_IMAGE_MAX") and reloc_len <= bp_limit("BP_RELOC_MAX"), "BT probe resident image exceeds its budget"
# Opus bench (diagnostic, docs/music-opus.md "Other codecs"): decodes a clip with the libopus plugin and times it. Icon and recipe as in watch/codec-study/build_bench.py.
if not args.only or args.only == "opus_bench":
    icon = args.opus_bench_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(120, 60, 170))
    d.ellipse((14, 18, 50, 54), outline=(255, 255, 255), width=5)
    d.rectangle((28, 8, 36, 14), fill=(255, 255, 255))
    d.line((32, 36, 32, 25), fill=(255, 255, 255), width=4); d.line((32, 36, 41, 31), fill=(255, 255, 255), width=4)
    d.save(icon)
    bench = Path(__file__).resolve().parent / "codec-study" / "opusbench_app.c"
    subprocess.run(["python3", "-I", str(builder), str(bench), str(args.opus_bench_out.resolve()), "--name", "Opus bench", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.opus_bench_out.resolve())], check=True)
# Flag arm test (diagnostic, writes ONE RAM word on a tap, docs/arming-flag.md section 5): the Flag probe flag in amber on a dark red chip.
if not args.only or args.only == "flag_arm":
    icon = args.flag_arm_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(110, 40, 40))
    d.rectangle((18, 12, 22, 54), fill=(255, 255, 255))
    d.polygon([(22, 13), (48, 21), (22, 31)], fill=(255, 176, 0))
    d.save(icon)
    flag_arm = Path(__file__).resolve().parent / "flag_arm.c"
    subprocess.run(["python3", "-I", str(builder), str(flag_arm), str(args.flag_arm_out.resolve()), "--name", "Flag arm test", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.flag_arm_out.resolve())], check=True)
# GPS pin check (diagnostic, read-only, docs/gps-pin-patch.md "Pointer check app"): the GPS pin test's green pin on a grey chip with a check mark.
if not args.only or args.only == "gps_pin_check":
    icon = args.gps_pin_check_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(60, 66, 80))
    d.ellipse((14, 8, 38, 32), fill=(110, 207, 15))
    d.polygon([(15, 26), (37, 26), (26, 50)], fill=(110, 207, 15))
    d.ellipse((22, 16, 30, 24), fill=(60, 66, 80))
    d.line((36, 42, 42, 50), fill=(255, 255, 255), width=4); d.line((42, 50, 54, 32), fill=(255, 255, 255), width=4)
    d.save(icon)
    gps_pin_check = Path(__file__).resolve().parent / "gps_pin_check.c"
    subprocess.run(["python3", "-I", str(builder), str(gps_pin_check), str(args.gps_pin_check_out.resolve()), "--name", "GPS pin check", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.gps_pin_check_out.resolve())], check=True)
# Photo (docs/photo-app.md): a camera-style picture frame on teal.
if not args.only or args.only == "photo_app":
    icon = args.photo_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(20, 130, 140))
    d.rounded_rectangle((10, 18, 53, 48), radius=6, fill=(255, 255, 255))
    d.rectangle((24, 13, 39, 19), fill=(255, 255, 255))
    d.ellipse((22, 23, 41, 42), fill=(20, 130, 140))
    d.ellipse((27, 28, 36, 37), fill=(255, 255, 255))
    d.save(icon)
    photo = Path(__file__).resolve().parent / "photo_app.c"
    subprocess.run(["python3", "-I", str(builder), str(photo), str(args.photo_out.resolve()), "--name", "Photo", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.photo_out.resolve())], check=True)
# Reader (docs/reader-app.md): an open book on indigo.
if not args.only or args.only == "reader_app":
    icon = args.reader_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(63, 81, 181))
    d.polygon([(12, 18), (30, 22), (30, 48), (12, 44)], fill=(255, 255, 255))
    d.polygon([(52, 18), (34, 22), (34, 48), (52, 44)], fill=(255, 255, 255))
    d.save(icon)
    reader = Path(__file__).resolve().parent / "reader_app.c"
    subprocess.run(["python3", "-I", str(builder), str(reader), str(args.reader_out.resolve()), "--name", "Reader", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.reader_out.resolve())], check=True)
# Exploratory WhatsApp notice list; does not guess a photo for a selected notice.
if not args.only or args.only == "whatsapp_viewer":
    icon = args.whatsapp_viewer_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(30, 145, 85))
    d.rounded_rectangle((10, 15, 53, 47), radius=6, fill=(255, 255, 255))
    d.ellipse((18, 22, 27, 31), fill=(30, 145, 85))
    d.line((18, 40, 29, 30, 37, 36, 44, 28), fill=(30, 145, 85), width=4)
    d.save(icon)
    src = Path(__file__).resolve().parent / "whatsapp_viewer.c"
    subprocess.run(["python3", "-I", str(builder), str(src), str(args.whatsapp_viewer_out.resolve()), "--name", "WhatsApp viewer", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.whatsapp_viewer_out.resolve())], check=True)
# ntfy viewer (docs/band-data-paths.md): the ntfy app's notices and their attached pictures, fetched by the companion; no firmware hook.
if not args.only or args.only == "ntfy_viewer":
    icon = args.ntfy_viewer_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(45, 105, 170))
    d.rounded_rectangle((10, 15, 53, 47), radius=6, fill=(255, 255, 255))
    d.ellipse((18, 22, 27, 31), fill=(45, 105, 170))
    d.line((18, 40, 29, 30, 37, 36, 44, 28), fill=(45, 105, 170), width=4)
    d.save(icon)
    src = Path(__file__).resolve().parent / "ntfy_viewer.c"
    subprocess.run(["python3", "-I", str(builder), str(src), str(args.ntfy_viewer_out.resolve()), "--name", "ntfy viewer", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.ntfy_viewer_out.resolve())], check=True)
# Battery (docs/battery-app.md): a battery outline with a green charge level.
if not args.only or args.only == "battery":
    icon = args.battery_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(40, 120, 70))
    d.rounded_rectangle((14, 20, 46, 44), radius=4, fill=(255, 255, 255))
    d.rectangle((46, 27, 51, 37), fill=(255, 255, 255))
    d.rectangle((18, 24, 36, 40), fill=(60, 190, 90))
    d.save(icon)
    src = Path(__file__).resolve().parent / "battery_app.c"
    subprocess.run(["python3", "-I", str(builder), str(src), str(args.battery_out.resolve()), "--name", "Battery", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.battery_out.resolve())], check=True)
# Music (docs/music-app.md): headphones with a note, on violet.
if not args.only or args.only == "music_app":
    icon = args.music_out.resolve().with_suffix(".png")
    d = IconDraw()
    d.ellipse((0, 0, 63, 63), fill=(110, 70, 190))
    d.ellipse((17, 38, 29, 50), fill=(255, 255, 255)); d.ellipse((35, 34, 47, 46), fill=(255, 255, 255))
    d.rectangle((26, 16, 29, 44), fill=(255, 255, 255)); d.rectangle((44, 12, 47, 40), fill=(255, 255, 255))
    d.polygon([(26, 14), (47, 10), (47, 17), (26, 21)], fill=(255, 255, 255))
    d.save(icon)
    music = Path(__file__).resolve().parent / "music_app.c"
    music_source = music.with_name("music_hash_probe.c") if args.music_hash_probe else music
    subprocess.run(["python3", "-I", str(builder), str(music_source), str(args.music_out.resolve()), "--name", "Music", "--icon", str(icon)], check=True)
    subprocess.run(["python3", "-I", str(builder), "--check", str(args.music_out.resolve())], check=True)
    # The resident engine keeps an image copy; enforce the same allowance as its heap assertion.
    import re, struct
    allowance = int(re.search(r"#define RESIDENT_IMAGE_ALLOW (0x[0-9a-fA-F]+)u", music.read_text()).group(1), 16)
    image_size = struct.unpack_from("<I", args.music_out.read_bytes(), 12)[0]
    if image_size > allowance:
        raise SystemExit(f"Music image {image_size} exceeds resident allowance {allowance}")
