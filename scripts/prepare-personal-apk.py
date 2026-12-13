#!/usr/bin/env python3
"""Build the private Tuya cloud asset for the personal APK, without printing any credential values.

Reads the git-ignored .cache/tuya-direct/cloud.json, validates it with the same rules as the app
(CloudConfig.validate) and writes assets/fit3_tuya_cloud.json under an ignored, owner-only directory.
The app imports it once into Keystore-encrypted storage; later builds can omit it.
"""
import json
import os
import re
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HOSTS = ("us", "eu", "cn", "in", "us-e", "eu-w")
SCENE_KEYS = ("KITCHEN_LIGHTS", "LIVING_ROOM_LIGHTS", "BUG_TRAP", "PORCH_LIGHTS", "POOL_LIGHTS", "OFFICE_LIGHTS", "BEDROOM_LIGHTS")
OPTIONAL_SCENE_KEYS = ("ALL_OFF",)
ASSET = "fit3_tuya_cloud.json"
ID = re.compile(r"[A-Za-z0-9_-]{1,128}")
CREDENTIAL = re.compile(r"[A-Za-z0-9_-]{8,128}")
SHA256 = re.compile(r"[0-9a-f]{64}")


def _text(value, pattern=None):
    return isinstance(value, str) and (pattern.fullmatch(value) is not None if pattern else 1 <= len(value) <= 200)


def validate(data):
    """Return a clean copy with only the known fields. Messages never include values."""
    if not isinstance(data, dict):
        raise ValueError("cloud.json must be an object")
    if data.get("region") not in HOSTS:
        raise ValueError("region must be one of " + ", ".join(HOSTS))
    if not _text(data.get("access_id"), CREDENTIAL) or not _text(data.get("access_secret"), CREDENTIAL):
        raise ValueError("access_id/access_secret missing or malformed")
    scenes = data.get("scenes")  # a "devices" field (old direct relay control) is ignored
    if not isinstance(scenes, dict) or not set(SCENE_KEYS) <= set(scenes) or not set(scenes) <= set(SCENE_KEYS + OPTIONAL_SCENE_KEYS):
        raise ValueError("scenes must contain " + ", ".join(SCENE_KEYS) + "; ALL_OFF is optional")
    clean = {"region": data["region"], "access_id": data["access_id"], "access_secret": data["access_secret"], "scenes": {}}
    for key in SCENE_KEYS + OPTIONAL_SCENE_KEYS:
        if key not in scenes:
            continue
        scene = scenes[key]
        if not (isinstance(scene, dict) and _text(scene.get("home_id"), ID) and _text(scene.get("scene_id"), ID)
                and _text(scene.get("actions_sha256"), SHA256) and _text(scene.get("name"))):
            raise ValueError("scene " + key + " needs home_id, scene_id, actions_sha256 (lowercase sha256) and name")
        clean["scenes"][key] = {name: scene[name] for name in ("home_id", "scene_id", "actions_sha256", "name")}
    if len({(c["home_id"], c["scene_id"]) for c in clean["scenes"].values()}) != len(clean["scenes"]):
        raise ValueError("controls must not map to the same scene")
    return clean


def prepare(source=None, destination=None):
    source = Path(source) if source else ROOT / ".cache/tuya-direct/cloud.json"
    destination = Path(destination) if destination else ROOT / ".cache/tuya-direct/android-asset"
    clean = validate(json.loads(source.read_text(encoding="utf-8")))
    os.umask(0o077)
    if destination.exists():
        shutil.rmtree(destination)
    (destination / "assets").mkdir(parents=True, mode=0o700)
    target = destination / "assets" / ASSET
    target.write_text(json.dumps(clean, separators=(",", ":")), encoding="utf-8")
    target.chmod(0o600)
    return target


if __name__ == "__main__":
    try:
        prepare()
    except (OSError, ValueError) as error:
        # OSError/ValueError messages above never contain credential values; json errors may, so they are not echoed.
        reason = str(error) if isinstance(error, ValueError) and not isinstance(error, json.JSONDecodeError) else type(error).__name__
        raise SystemExit("Private Tuya cloud asset preparation failed: " + reason)
    print("Private Tuya cloud asset prepared in ignored .cache/tuya-direct/android-asset")
