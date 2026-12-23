"""The app version stamped in an .f3x header (docs/band-hardware.md, "App image (.f3x)").

The toolkit header ends with 12 reserved bytes at offset 52 (F3xHeader.reserved). A stamped file holds 'V', the version as
1..10 ASCII characters of VERSION_CHARS, then NUL padding. The header is outside the CRC, so stamping changes neither the
CRC nor what the band loads. All-zero bytes (every older build) mean no version. Mirror: BandInstall.kt F3x.version.
"""
import hashlib
import re

AT, LEN, MARK = 52, 12, b"V"
VERSION = re.compile(r"[0-9A-Za-z.+_-]{1,10}\Z")


def read(data: bytes):
    """The stamped version, or None (no marker, or a malformed field)."""
    field = data[AT:AT + LEN]
    if len(field) != LEN or field[:1] != MARK or b"\0" not in field[1:]:
        return None
    text, _, pad = field[1:].partition(b"\0")
    if pad.strip(b"\0"):
        return None
    try:
        version = text.decode("ascii")
    except UnicodeDecodeError:
        return None
    return version if VERSION.match(version) else None


def stamp(data: bytes, version: str) -> bytes:
    """[data] with [version] in the reserved header bytes (replacing any earlier stamp)."""
    if not VERSION.match(version):
        raise ValueError("version must be 1..10 characters of 0-9 A-Z a-z . + _ -: %r" % version)
    if len(data) < AT + LEN:
        raise ValueError("too short for an .f3x header")
    field = (MARK + version.encode("ascii")).ljust(LEN, b"\0")
    return data[:AT] + field + data[AT + LEN:]


def content_sha(data: bytes) -> str:
    """SHA-256 of [data] with the version field zeroed: the build's identity in watch/app-versions.json, the same before and after stamping."""
    return hashlib.sha256(data[:AT] + b"\0" * LEN + data[AT + LEN:]).hexdigest()
