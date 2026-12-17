#!/usr/bin/env python3
"""Builds every band app and the Music Opus codec library for the companion (run inside docker: scripts/bundle-f3x).

Writes android/app/build-f3x/assets/f3x/<file>.f3x plus index.json (file, name, size, sha256, kind app|test, version; "bundled": false on test apps), and assets/libs/opuscodec.f3lb plus its verified index; Gradle packages them as APK assets.
Only apps of kind "app" are copied next to the index (the test apps keep just their icon block in icons/<stem>.icon): the optional test apps stay catalogued (the companion lists them, detects their state and versions) but their .f3x is not in the APK;
they are installed on demand from the PC (docs/install.md, "Private band-app updates"). Their built files stay in build/f3x-stage/.
Sources: watch/build.py (this repo) and the toolkit's demo apps (src/watch/apps/*.c). Each file is checked with the toolkit's parser
(build_f3x.py --check) and with the companion's rules (F3x.parse in BandInstall.kt: magic, firmware id, sizes, CRC, name).
"""
import hashlib, json, shutil, struct, subprocess, sys, zlib
from pathlib import Path

root = Path(__file__).resolve().parent.parent
toolkit = Path("/opt/fit3-toolkit")
builder = root / "watch/f3x_builder.py"
stage = root / "build/f3x-stage"
out = root / "android/app/build-f3x/assets/f3x"
FW_ID = zlib.crc32(b"R390XXU0AZA3")
# App versions: watch/app-versions.json maps an app name to its builds, oldest first: [{"version": "1.0", "sha256": ...}, ...]. A build whose bytes
# are not listed yet is appended as the next version (1.<n>), so the version only moves when the .f3x bytes change. The index carries the bundled
# version of every app and the whole history, so the companion can tell what version a band slot holds (unknown bytes = another build).
VERSIONS = root / "watch/app-versions.json"

# (file in stage, kind). The names come from the .f3x headers.
REPO_APPS = [("home_controls", "app"), ("map_app", "app"), ("todo", "app"), ("shortcuts", "app"), ("sets_timer", "app"), ("level", "app"), ("photo_app", "app"), ("music_app", "app"), ("whatsapp_viewer", "app"),
             ("sensor_probe", "test"), ("step_probe", "test"), ("map_probe", "test"), ("notice_probe", "test"), ("notice_dump", "test"),
             ("gps_pin_test", "test"), ("tick_test", "test"), ("tick_fault", "test"), ("flag_probe", "test"), ("flag_arm", "test"), ("list_probe", "test"), ("space_probe", "app"), ("fs_probe", "test"), ("gps_pin_check", "test"), ("opus_bench", "test"), ("bt_probe", "test")]
TOOLKIT_APPS = ["counter", "dice", "tennis", "mars"]


def is_bundled(kind: str) -> bool:
    """Test apps are catalogued but their .f3x bytes are not packaged in the companion APK."""
    return kind != "test"


ICON_OFFSET, ICON_SIZE = 64, 64 + 64 * 64 // 2      # the palette + pixels BandIcons.argb reads after the .f3x header


def icon_block(data: bytes) -> bytes:
    """The 64 x 64 icon (16-colour palette, then pixels) of an .f3x: what the companion keeps of an unbundled app (assets/f3x/icons/<stem>.icon)."""
    return data[ICON_OFFSET:ICON_OFFSET + ICON_SIZE]


def companion_check(data: bytes) -> str:
    """The checks of BandInstall.kt F3x.parse; returns the app name."""
    u16 = lambda a: int.from_bytes(data[a:a + 2], "little"); u32 = lambda a: int.from_bytes(data[a:a + 4], "little")
    assert len(data) >= 64, "too short"
    assert data[:4] == b"F3X1" and u16(4) == 1 and u16(6) == 0, "not an .f3x of version 1"
    assert u32(8) == FW_ID, "built for another firmware"
    isz, aoff, rlen, crc = u32(12), u32(16), u32(20), u32(24)
    assert 16 <= isz <= 0x20000 and isz % 4 == 0 and rlen <= 0x2000 and aoff % 4 == 0 and aoff + 20 <= isz, "sizes out of range"
    assert len(data) == 64 + 64 * 32 + 64 + isz + rlen, "length differs from the header"
    assert zlib.crc32(data[64:]) == crc, "CRC mismatch"
    name = data[28:52]
    assert name[23] == 0 and name[0] != 0 and all(b <= 0x7e for b in name.rstrip(b"\0")), "bad name"
    return name.rstrip(b"\0").decode("ascii")


def register(registry: dict, name: str, sha: str) -> str:
    """The version of the build with [sha] of app [name]; a new build is appended to [registry] as 1.<number of earlier builds>."""
    builds = registry.setdefault(name, [])
    for b in builds:
        if b["sha256"] == sha:
            return b["version"]
    version = "1.%d" % len(builds)
    builds.append({"version": version, "sha256": sha})
    return version


def run(*cmd):
    subprocess.run([str(c) for c in cmd], check=True, cwd=root)


STAMP = stage.parent / "f3x-stage.inputs"


def inputs_digest():
    """Hash of everything the band apps are built from: watch/ (minus host tests and generated files), this script and the toolkit's sources."""
    h = hashlib.sha256()
    roots = [(root / "watch", {"tests", "__pycache__"}), (toolkit / "src", {"__pycache__"}), (toolkit / "tools", {"__pycache__"})]
    extra = [root / "scripts/bundle_f3x.py"]
    for base, skip in roots:
        for p in sorted(base.rglob("*")) if base.exists() else []:
            if p.is_file() and not (skip & set(p.relative_to(base).parts)) and p.name != "app-versions.json":
                h.update(str(p.relative_to(base)).encode() + b"\0" + p.read_bytes())
    for p in extra:
        h.update(p.read_bytes())
    return h.hexdigest()


def up_to_date(digest):
    """The stage and the bundle exist and were built from exactly these inputs (a changed .c, header or toolkit file forces the rebuild)."""
    libs = out.parent / "libs"
    try:
        return (STAMP.read_text().strip() == digest and (out / "index.json").exists()
                and (libs / "index.json").exists() and (libs / "opuscodec.f3lb").exists()
                and all((stage / f"{n}.f3x").exists() for n, _ in REPO_APPS))
    except OSError:
        return False


def main():
    digest = inputs_digest()
    if "--force" not in sys.argv[1:] and up_to_date(digest):
        print("band apps unchanged since the last bundle (inputs hash %s): rebuild skipped; --force rebuilds" % digest[:12])
        return
    shutil.rmtree(stage, ignore_errors=True); stage.mkdir(parents=True)
    files = {n: stage / f"{n}.f3x" for n, _ in REPO_APPS}
    run("python3", "watch/build.py", "--toolkit", toolkit, "--out", files["home_controls"], "--probe-out", files["sensor_probe"], "--step-probe-out", files["step_probe"], "--level-out", files["level"],
        "--map-probe-out", files["map_probe"], "--map-app-out", files["map_app"], "--todo-out", files["todo"], "--notice-probe-out", files["notice_probe"],
        "--notice-dump-out", files["notice_dump"], "--shortcuts-out", files["shortcuts"],
        "--gps-pin-test-out", files["gps_pin_test"], "--tick-test-out", files["tick_test"], "--tick-fault-out", files["tick_fault"],
        "--flag-probe-out", files["flag_probe"], "--flag-arm-out", files["flag_arm"], "--list-probe-out", files["list_probe"], "--space-probe-out", files["space_probe"], "--fs-probe-out", files["fs_probe"], "--gps-pin-check-out", files["gps_pin_check"], "--sets-out", files["sets_timer"], "--photo-out", files["photo_app"], "--whatsapp-viewer-out", files["whatsapp_viewer"], "--music-out", files["music_app"], "--opus-bench-out", files["opus_bench"], "--bt-probe-out", files["bt_probe"])
    sources = [(n, k, files[n]) for n, k in REPO_APPS]
    for a in TOOLKIT_APPS:
        dest = stage / f"{a}.f3x"
        run("python3", "-I", builder, toolkit / f"src/watch/apps/{a}.c", dest)
        sources.append((a, "app", dest))
    opuscodec_stage = stage / "opuscodec.f3lb"
    run("python3", "watch/opuscodec_build.py", "--out", opuscodec_stage)
    run("python3", "watch/opuscodec_build.py", "--check", opuscodec_stage)
    shutil.rmtree(out.parent.parent, ignore_errors=True); out.mkdir(parents=True)
    libs_out = out.parent / "libs"; libs_out.mkdir(parents=True)
    lib_data = opuscodec_stage.read_bytes()
    (libs_out / "opuscodec.f3lb").write_bytes(lib_data)
    (libs_out / "index.json").write_text(json.dumps({"libs": [{"id": "opuscodec", "file": "opuscodec.f3lb", "size": len(lib_data), "sha256": hashlib.sha256(lib_data).hexdigest()}]}, indent=1) + "\n")
    index = []
    registry = json.loads(VERSIONS.read_text()) if VERSIONS.exists() else {}
    for stem, kind, path in sources:
        run("python3", "-I", builder, "--check", path)
        data = path.read_bytes(); name = companion_check(data)
        bundled = is_bundled(kind)
        if bundled: (out / f"{stem}.f3x").write_bytes(data)
        else: (out / "icons").mkdir(exist_ok=True); (out / "icons" / f"{stem}.icon").write_bytes(icon_block(data))
        sha = hashlib.sha256(data).hexdigest()
        index.append({"file": f"{stem}.f3x", "name": name, "size": len(data), "sha256": sha, "kind": kind, "version": register(registry, name, sha), **({} if bundled else {"bundled": False})})
    names = [e["name"] for e in index]
    assert len(set(names)) == len(names), f"duplicate app names: {names}"
    VERSIONS.write_text(json.dumps(registry, indent=1, sort_keys=True) + "\n")
    history = {n: {b["sha256"]: b["version"] for b in builds} for n, builds in registry.items() if n in names}
    (out / "index.json").write_text(json.dumps({"apps": index, "history": history}, indent=1) + "\n")
    STAMP.write_text(digest + "\n")
    kept = [e for e in index if e.get("bundled", True)]
    print(f"bundled {len(kept)} apps ({sum(e['size'] for e in kept)} bytes) in {out.relative_to(root)}; catalogued without bytes: {len(index) - len(kept)} test apps ({sum(e['size'] for e in index if not e.get('bundled', True))} bytes): " + ", ".join(names))


if __name__ == "__main__":
    try: main()
    except (subprocess.CalledProcessError, AssertionError) as e: sys.exit(f"bundle-f3x failed: {e}")
