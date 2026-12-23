#!/usr/bin/env python3
"""Band map files (/user/appdata/map/map.bin) for tests and the emulator capture, matching the companion's MapBuilder.build.
Little endian: "MAP1", "MAP2", "MAP3" or "MAP4", u16 road count, u16 route point count, u32 route length (m),
i32 origin lat e7, i32 origin lon e7. MAP2 adds u16 water record count. Road records, then MAP2 water
records, contain u8 class, u8 point count and (i16 x, i16 y) points; route points follow all records.
MAP3 adds a u16 ring count. MAP4 is the MAP3 header plus u16 scale and a zero u16 (28 bytes): every i16 is in units of
`scale` metres from the origin (decode() returns the stored units and the scale; callers multiply).
Water class 0 is river/canal, class 1 is stream/drain/ditch. decode() mirrors MapFile.decode.

    python3 -I watch/mapbin.py fixtures OUTDIR     # the fixtures tests/mapfile_test.c reads
"""
import struct
import sys
from pathlib import Path


def encode(roads, route, length_m, lat_e7=0, lon_e7=0, magic=b"MAP1", road_count=None, route_count=None, water=(), water_count=None, rings=(), scale=1):
    """roads: [(cls, [(x, y), ...]), ...]; route: [(x, y), ...]. road_count / route_count override the header (corrupt files)."""
    out = bytearray(magic)
    # Kotlin: putShort(size.toShort()), putShort(routePts.size.toShort()), putInt(lenM.toInt()), putInt(lat), putInt(lon)
    out += struct.pack("<HHIii", (len(roads) if road_count is None else road_count) & 0xFFFF,
                       (len(route) if route_count is None else route_count) & 0xFFFF, length_m & 0xFFFFFFFF, lat_e7, lon_e7)
    if magic in (b"MAP2", b"MAP3", b"MAP4"):
        out += struct.pack("<H", (len(water) if water_count is None else water_count) & 0xFFFF)
    if magic in (b"MAP3", b"MAP4"):
        out += struct.pack("<H", len(rings))
    if magic == b"MAP4":
        out += struct.pack("<HH", scale, 0)
    for cls, pts in list(roads) + list(water):
        out += struct.pack("<BB", cls & 0xFF, len(pts) & 0xFF)          # put(cls.toByte()), put(pts.size.toByte())
        for x, y in pts:
            out += struct.pack("<hh", x, y)
    for role, pts in rings:
        out += struct.pack("<BH", role, len(pts))
        for x, y in pts:
            out += struct.pack("<hh", x, y)
    for x, y in route:
        out += struct.pack("<hh", x, y)
    return bytes(out)


def decode(data):
    """MapFile.decode: raises ValueError where Kotlin's require / BufferUnderflowException would fail."""
    if data[:4] not in (b"MAP1", b"MAP2", b"MAP3", b"MAP4"):
        raise ValueError("bad magic")
    if len(data) < 20:
        raise ValueError("underflow")
    nroads, nroute, length, lat, lon = struct.unpack_from("<HHIii", data, 4)
    hdr = {b"MAP1": 20, b"MAP2": 22, b"MAP3": 24, b"MAP4": 28}[data[:4]]
    if len(data) < hdr:
        raise ValueError("underflow")
    nwater = struct.unpack_from("<H", data, 20)[0] if data[:4] != b"MAP1" else 0
    nrings = struct.unpack_from("<H", data, 22)[0] if data[:4] in (b"MAP3", b"MAP4") else 0
    scale = struct.unpack_from("<H", data, 24)[0] if data[:4] == b"MAP4" else 1
    if not 1 <= scale <= 8:
        raise ValueError("bad scale")
    off, roads, water = hdr, [], []
    for record in range(nroads + nwater):
        if off + 2 > len(data):
            raise ValueError("underflow")
        cls, n = data[off], data[off + 1]; off += 2
        if off + 4 * n > len(data):
            raise ValueError("underflow")
        (roads if record < nroads else water).append((cls, [struct.unpack_from("<hh", data, off + 4 * i) for i in range(n)])); off += 4 * n
    rings = []
    for _ in range(nrings):
        if off + 3 > len(data):
            raise ValueError("underflow")
        role, count = struct.unpack_from("<BH", data, off); off += 3
        if role > 1 or count < 3 or off + 4 * count > len(data):
            raise ValueError("bad ring")
        rings.append((role, [struct.unpack_from("<hh", data, off + 4 * i) for i in range(count)])); off += 4 * count
    if off + 4 * nroute > len(data):
        raise ValueError("underflow")
    route = [struct.unpack_from("<hh", data, off + 4 * i) for i in range(nroute)]; off += 4 * nroute
    if off != len(data):
        raise ValueError("trailing bytes")
    return dict(roads=roads, water=water, rings=rings, route=route, length_m=length, lat_e7=lat, lon_e7=lon, scale=scale)


def sample():
    """A small town: a grid of minor streets, two major roads, paths, and a route along them, all segments <= 126 m."""
    roads = []
    for i in range(-4, 5):                                   # residential grid every 100 m, 120 m steps
        roads.append((2, [(i * 100, y) for y in range(-480, 481, 120)]))
        roads.append((2, [(x, i * 100) for x in range(-480, 481, 120)]))
    roads.append((0, [(x, -x // 2) for x in range(-600, 601, 100)]))      # a diagonal major road
    roads.append((1, [(-600, 250), (-500, 300), (-400, 320), (-300, 330), (-200, 330), (-100, 320), (0, 300)]))
    roads.append((3, [(50, 50), (80, 90), (120, 100), (150, 160), (170, 230)]))
    roads.append((3, [(-350, -350), (-300, -420), (-250, -460)]))
    route = [(-400, -300), (-300, -300), (-200, -300), (-100, -300), (0, -300), (0, -200), (0, -100), (0, 0),
             (100, 0), (200, 0), (300, 0), (300, 100), (300, 200)]
    length = sum(abs(route[i + 1][0] - route[i][0]) + abs(route[i + 1][1] - route[i][1]) for i in range(len(route) - 1))
    return roads, route, length


def big(target):
    """Close to `target` bytes of straight 2-point to 200-point roads spread over 6 km, plus a long route."""
    roads, k = [], 0
    route = [(-3000 + 100 * i, (i * 37) % 100 - 50) for i in range(61)]
    size = 20 + 4 * len(route)
    while True:
        n = 2 + (k * 7) % 199
        x0, y0 = (k * 523) % 6000 - 3000, (k * 811) % 6000 - 3000
        pts = [(max(-32000, min(32000, x0 + 100 * j)), y0 + (j % 3) * 20) for j in range(n)]
        if size + 2 + 4 * n > target:
            break
        roads.append((k % 4, pts)); size += 2 + 4 * n; k += 1
    return roads, route, 6000


def synthetic():
    """Match the companion's 512 KiB synthetic map for parser tests."""
    roads = [(i % 4, [((j - 127) * 16, (i - 257) * 10) for j in range(255 if i < 512 else 125)]) for i in range(514)]
    data = encode(roads, [], 0)
    assert len(data) == 512 * 1024
    return data


def fixtures(out):
    out.mkdir(parents=True, exist_ok=True)
    (out / "areas.bin").write_bytes(encode([], [(-50, -50), (50, -50)], 100, magic=b"MAP3", rings=[
        (0, [(-100, -100), (100, -100), (100, 100), (-100, 100)]),
        (1, [(-20, -20), (20, -20), (20, 20), (-20, 20)]),
        (0, [(10, -10), (30, -10), (30, 10), (10, 10)]),
    ]))
    roads, route, length = sample()
    valid = encode(roads, route, length, 523000000, 134000000)
    water = [(0, [(-300, 150), (-200, 160), (-100, 140), (0, 150)]), (1, [(100, 250), (150, 260)])]
    with_water = encode(roads, route, length, magic=b"MAP2", water=water)
    assert decode(with_water)["water"] == water
    assert decode(valid)["route"] == route and len(decode(valid)["roads"]) == len(roads)
    fr, froute, flen = big(512 * 1024)
    full = encode(fr, froute, flen)
    assert 512 * 1024 - 1000 < len(full) <= 512 * 1024
    # a MAP4 file, 4 m units: a 100 km route (30 units = 120 m a segment) and two roads
    sroute = [(x, 0) for x in range(-12500, 12500, 30)] + [(12500, 0)]
    sroads = [(0, [(-10, 0), (10, 0)]), (2, [(10000, 5), (10030, 5)])]
    scaled = encode(sroads, sroute, 100000, 480000000, 110000000, magic=b"MAP4", scale=4)
    assert decode(scaled)["scale"] == 4 and decode(scaled)["route"] == sroute
    # a 500 km route in 8 m units (15 units = 120 m a segment), ends 250 km from the origin, and one major road
    froute8 = [(x, 0) for x in range(-31250, 31250, 15)] + [(31250, 0)]
    far = encode([(0, [(-7, 0), (7, 0)])], froute8, 500000, 480000000, 110000000, magic=b"MAP4", scale=8)
    assert decode(far)["scale"] == 8 and len(decode(far)["route"]) == len(froute8)
    files = {
        "scaled_far.bin": far,
        "scaled.bin": scaled,
        "scaled_long_segment.bin": encode(sroads + [(2, [(0, 0), (33, 0)])], sroute, 100000, magic=b"MAP4", scale=4),
        "scaled_bad_scale.bin": encode(sroads, sroute, 100000, magic=b"MAP4", scale=9),
        "synthetic.bin": synthetic(),
        "valid.bin": valid,
        "truncated.bin": valid[:-3],
        "header_only.bin": valid[:12],
        "bad_magic.bin": b"MAP9" + valid[4:],
        "water.bin": with_water,
        "water_bad_class.bin": encode(roads, route, length, magic=b"MAP2", water=[(2, [(0, 0), (10, 10)])]),
        "water_short.bin": with_water[:21],
        "water_overrun.bin": encode(roads, route, length, magic=b"MAP2", water=water, water_count=20),
        "water_long_segment.bin": encode(roads, route, length, magic=b"MAP2", water=[(0, [(0, 0), (200, 0)])]),
        "roads_overrun.bin": encode(roads, route, length, road_count=len(roads) + 40),
        "route_overrun.bin": encode(roads, route, length, route_count=len(route) + 5),
        "bad_class.bin": encode(roads[:3] + [(4, [(0, 0), (10, 10)])] + roads[3:], route, length),
        "one_point.bin": encode(roads + [(1, [(5, 5)])], route, length),
        "long_segment.bin": encode(roads + [(2, [(0, 0), (200, 0)])], route, length),
        "no_route.bin": encode(roads, route[:1], length),
        "trailing.bin": valid + b"\0\0\0\0",
        "full.bin": full,
        "too_big.bin": encode(fr + [(0, [(10 * j, 0) for j in range(200)])], froute, flen),
    }
    for name, data in files.items():
        (out / name).write_bytes(data)
    return files


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "fixtures":
        for name, data in fixtures(Path(sys.argv[2])).items():
            print("%-20s %6d B" % (name, len(data)))
    else:
        raise SystemExit(__doc__)
