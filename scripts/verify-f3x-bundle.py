#!/usr/bin/env python3
"""Reject APKs whose band apps differ from the complete freshly built bundle."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import zipfile

from bundle_f3x import KEYBOARD_APPS, REPO_APPS, TOOLKIT_APPS, icon_block

ROOT = Path(__file__).resolve().parent.parent
EXPECTED_FILES = {name + ".f3x" for name, _ in REPO_APPS} | {name + ".f3x" for name in TOOLKIT_APPS}
APK_PREFIX = "assets/f3x/"


def verify(apk, bundle_dir, *, expected_files=EXPECTED_FILES, stage_dir=None, app=None):
    bundle_dir = Path(bundle_dir)
    index_data = (bundle_dir / "index.json").read_bytes()
    entries = json.loads(index_data)["apps"]
    if not isinstance(entries, list) or not entries:
        raise ValueError("bundle index has no apps")
    files = [entry["file"] for entry in entries]
    if len(files) != len(set(files)) or set(files) != set(expected_files):
        raise ValueError("bundle index does not contain exactly all expected band apps")
    flags = [entry.get("bundled", True) for entry in entries]
    if any(not isinstance(flag, bool) for flag in flags):
        raise ValueError("bundle index has an invalid bundled flag")
    if any((entry.get("kind") == "test") == entry.get("bundled", True) for entry in entries):
        raise ValueError("bundle index: exactly the test apps must be unbundled")
    if any("keyboard" in entry and entry["keyboard"] is not True for entry in entries):
        raise ValueError("bundle index has an invalid keyboard flag (only true, or absent)")
    stems = {entry["file"][:-4] for entry in entries}
    if {entry["file"][:-4] for entry in entries if entry.get("keyboard")} != KEYBOARD_APPS & stems:
        raise ValueError("bundle index: exactly the keyboard apps must carry the keyboard flag")
    bundled_files = [entry["file"] for entry in entries if entry.get("bundled", True)]
    icon_files = ["icons/" + entry["file"][:-4] + ".icon" for entry in entries if not entry.get("bundled", True)]
    if {p.name for p in bundle_dir.iterdir()} != set(bundled_files) | {"index.json"} | ({"icons"} if icon_files else set()):
        raise ValueError("bundle directory has missing or unexpected files")
    if icon_files and {"icons/" + p.name for p in (bundle_dir / "icons").iterdir()} != set(icon_files):
        raise ValueError("bundle icons directory has missing or unexpected files")
    built = {}
    for entry in entries:
        name = entry["file"]
        if not entry.get("bundled", True):
            # Catalogued only: the index must describe exactly the freshly built stage file (the PC installs those bytes, the base_sha256 is this sha).
            if stage_dir is None:
                raise ValueError("unbundled entry %s cannot be verified without the build stage" % name)
            staged = (Path(stage_dir) / name).read_bytes()
            if len(staged) != entry["size"] or hashlib.sha256(staged).hexdigest() != entry["sha256"]:
                raise ValueError("index entry differs from freshly built app: " + name)
            icon = (bundle_dir / "icons" / (name[:-4] + ".icon")).read_bytes()
            if icon != icon_block(staged):
                raise ValueError("icon asset differs from freshly built app: " + name)
            continue
        data = (bundle_dir / name).read_bytes()
        if len(data) != entry["size"] or hashlib.sha256(data).hexdigest() != entry["sha256"]:
            raise ValueError("bundle size/hash mismatch: " + name)
        if stage_dir is not None and data != (Path(stage_dir) / name).read_bytes():
            raise ValueError("bundle differs from freshly built app: " + name)
        built[name] = data
    with zipfile.ZipFile(apk) as archive:
        names = [n for n in archive.namelist() if n.startswith(APK_PREFIX) and not n.endswith("/")]
        expected_names = {APK_PREFIX + name for name in bundled_files} | {APK_PREFIX + name for name in icon_files} | {APK_PREFIX + "index.json"}
        if len(names) != len(set(names)) or set(names) != expected_names:
            raise ValueError("APK has missing, duplicate or unexpected band app assets")
        if archive.read(APK_PREFIX + "index.json") != index_data:
            raise ValueError("APK band app index differs from freshly built bundle")
        for name in icon_files:
            if archive.read(APK_PREFIX + name) != (bundle_dir / name).read_bytes():
                raise ValueError("APK contains a stale or changed icon: " + name)
        for name, data in built.items():
            if archive.read(APK_PREFIX + name) != data:
                raise ValueError("APK contains a stale or changed band app: " + name)
    if app is not None and Path(app).read_bytes() not in built.values():
        raise ValueError("requested band app is not identical to an app bundled in this APK (test apps are not bundled: scripts/update-band-app, then band-install install-private; docs/install.md)")
    return len(built)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", type=Path)
    parser.add_argument("--bundle-dir", type=Path, default=ROOT / "android/app/build-f3x/assets/f3x")
    parser.add_argument("--stage-dir", type=Path, default=ROOT / "build/f3x-stage")
    parser.add_argument("--app", type=Path, help="also require this band app to match an APK asset exactly")
    args = parser.parse_args()
    try:
        count = verify(args.apk, args.bundle_dir, stage_dir=args.stage_dir, app=args.app)
    except (OSError, ValueError, KeyError, TypeError, zipfile.BadZipFile) as error:
        parser.exit(1, "Band app bundle verification failed: %s\nRebuild with scripts/build-personal-apk --no-cloud-secret before installing.\n" % error)
    print("Verified %d bundled band apps (plus the unbundled catalog entries) against their build outputs and APK%s." %
          (count, "; requested app matches" if args.app else ""))


if __name__ == "__main__":
    main()
