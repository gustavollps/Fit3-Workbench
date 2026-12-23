#!/usr/bin/env python3
"""Build the ONE flash package of "Option 2" (docs/tiles-feasibility.md): the normal Hub package of docs/firmware-install-plan.md section 2 (Hub + installable .f3x loader in the World Clock
app-list entry, Bluetooth patches) PLUS five stock tiles that host installed apps inside the tile: World Clock (tile id 0x12, descriptor 20), Together (0xd, descriptor 16), Stress (0x10, descriptor 14),
Steps (0xc, descriptor 13) and Food (0xa, descriptor 7). Which app a tile hosts is decided on the band, not here: the glue reads /user/tiles.cfg (watch/tile_config.h, written by watch/tiles_cfg.py).

    python3 watch/build_tile_package.py <stock.bin> <out.bin> [--toolkit /opt/fit3-toolkit] [--no-bluetooth-patches]

The defaults of the cfg come from ONE place, watch/tile_config.h (read here by regex, used by the C glue through #include); the build refuses defaults that are out of range or shared.
Nothing in the pinned toolkit checkout is modified: the toolkit's own generator, loader builder and package builder are imported and called, the loader is built from watch/tile_loader.c
(a checked image-limit overlay of hub.c + watch/tile_host.c) and the descriptors of the five tiles are patched afterwards by TILES/tile_patches, with the same discipline as SPP_PATCHES (every stock byte of every
descriptor is checked first, the registry must map each tile id to the descriptor patched, the patch ranges may not touch anything else the package builder changed, the main image CRC is
repaired and the result goes through validate_fwd.py again). No Samsung bytes are stored here. Only the stock package AZA3 (toolkit revision c9ecea8) is supported. No device is touched."""
import argparse, os, re, struct, subprocess, sys, tempfile
from pathlib import Path

PIN = "c9ecea8a3278553c3e768d648dc090fc4725de4f"
HERE = Path(__file__).resolve().parent
BASE = 0x2c080000
# flash image of the 21 tile descriptors (copied to RAM 0x200fa3b4 at boot). The descriptor INDEX is the position in this table; the tile ID is the key of the registry 0x2c2f32dc and the value
# kept in the selected-tile list, and the two differ (docs/tiles-feasibility.md, "Option 2 emulator result"). The registry is checked against the stock image before anything is patched.
TILE_TABLE, TILE_DESC, TILE_RAM, REGISTRY = 0x2c3b30d0, 0x1c, 0x200fa3b4, 0x2c2f32dc
# descriptor: +0 create, +4 enter hook, +8 event, +0xc unused, +0x10 leave hook, +0x14 s16 window opened on tap (0xffff = none), +0x18 u32 param. Pointers use the 0x0c...... flash alias and the Thumb bit.
# Per tile: (name, tile id, descriptor index, loader symbol, cfg index/default name, stock bytes by offset). A field in PATCHED_OFFSETS is changed, every other field must stay as listed.
Z4 = "00000000"
def stock(create, event, leave, window, param, create_what, leave_what, event_what="event (none)"):
    return [(0x00, create, create_what), (0x04, Z4, "enter hook (none)"), (0x08, event, event_what), (0x0c, Z4, "unused"), (0x10, leave, leave_what),
            (0x14, window, "window opened on tap"), (0x16, "0000", "padding"), (0x18, param, "param")]
TILES = [
    ("World Clock", 0x12, 20, "tile_create_world", "WORLD", stock("adcb1e0c", "69cd1e0c", "09cf1e0c", "2b00", "6f170000", "create = app_worldclock_tile_init 0x2c1ecbac", "leave hook = 0x2c1ecf08, stock World Clock destroy (unsubscribes nothing, frees state, deletes its timer)",
                                                              "event = 0x2c1ecd68, the Hub's window event")),
    ("Together", 0x0d, 16, "tile_create_together", "TOGETHER", stock("f51b1f0c", Z4, "a5281f0c", "2800", "02000000", "create = Together tile 0x2c1f1bf4", "leave hook = 0x2c1f28a4, frees the stock tile's 0x18-byte state (no-op while that pointer 0x20116f2c is 0)")),
    ("Stress", 0x10, 14, "tile_create_stress", "STRESS", stock("f5a21c0c", "e1a31c0c", "b1a31c0c", "1300", Z4, "create = Stress tile 0x2c1ca2f4 (state 0x80 bytes, topic 0x20a)",
                                                              "leave hook = 0x2c1ca3b0: unsubscribes topic 0x20a, stops measurement, frees state (all guarded by the state pointer 0x20115fe4)",
                                                              "event = 0x2c1ca3e0: window/sensor events, every branch but one global write guarded by the state pointer")),
    ("Steps", 0x0c, 13, "tile_create_steps", "STEPS", stock("ad49180c", Z4, "0d44180c", "3200", Z4, "create = Steps tile 0x2c1849ac (state, one data request 0x2c0cb8a8)", "leave hook = 0x2c18440c, frees the state 0x201153a8 (no-op while it is 0)")),
    ("Food", 0x0a, 7, "tile_create_food", "FOOD", stock("51d81e0c", Z4, "39d91e0c", "2700", Z4, "create = Food tile 0x2c1ed850 (state, subscribes topic 0x221)", "leave hook = 0x2c1ed938: unsubscribes topic 0x221, frees state 0x20116950")),
]
# the ring (docs/tiles-feasibility.md, "Carousel as a ring", watch/tile_wrap.c): window record (flash 0x2c3b4200 + 0x30 * id) +0x24 = event pointer of the two end windows -> our wrapper
WIN_RECORDS, WIN_EVENT = 0x2c3b4200, 0x24
WRAPS = [("notifications", 0x1a, "f1f91c0c", "wrap_notice_event", "stock event 0x2c1cf9f0"), ("add-tile page", 0x5e, "a9b0170c", "wrap_add_event", "stock event 0x2c17b0a8")]
PATCHED_OFFSETS = (0x00, 0x08, 0x10, 0x14, 0x18)     # create -> glue; event, leave -> none (nothing of the stock tile exists to serve); window -> 0xffff (a tap outside a control opens nothing); param -> 0
# --music-native (watch/music_native.c, docs/music-app.md "Native Music control"): the stock Music controller shows and controls the band's resident player.
# Static analysis of R390XXU0AZA3; every original byte is asserted below. Not part of the default package.
MUSIC_TX = (0x2c10cbcc, "2de9f041", "proto_api_send entry `push.w {r4-r8,lr}` (212 b.w and 13 bl reach only this entry) -> b.w music_tx_hook")
MUSIC_RX = (0x2c2e0e50, "2955110c", "PROTO rx table entry of sid 9 (0x0c115529, read by both dispatchers 0x2c10d5a0 / 0x2c10d920) -> music_rx_filter")
MUSIC_LINKED, MUSIC_LINKED_SITES = 0x2c0e6ef4, (   # `bl 0x2c0e6ef4` (phone linked) -> `bl music_linked`; 0x2c1da5b6 and 0x2c1daf74 (face code) are deliberately left alone
    (0x2c1d90ea, "Music window 0x1c create"), (0x2c1d926e, "Music window enter"), (0x2c1d9390, "Music window event"), (0x2c1d95a2, "Music window event"),
    (0x2c1d9c16, "AOD music 0x9a"), (0x2c1d9cee, "AOD music 0x9a create"),
    (0x2c1d5988, "music tile"), (0x2c1d5ad4, "music tile"), (0x2c1d5b4e, "music tile"), (0x2c1d5cc0, "music tile"))
MUSIC_SLOT_FLASH, HOOK_ID = 0x2c3af904, 0x4e54414e    # watch/musicsvc.h MSV_SLOT_FLASH (must stay zero: the reset copy clears the player's slot word from it), MSV_HOOK_ID


# --call-name (watch/call_name.c): the one patched call and the reset-zeroed mailbox (sizeof(CnBox), watch/callname.h)
CALL_SITE, CALL_STOCK, CALL_BOX_SIZE = 0x2c152d12, 0x2c152b54, 68


def read_musicsvc():
    """MSV_ABI, MSV_SHARED_SIZE, MSV_HOOK_ID and MSV_SLOT_FLASH from watch/musicsvc.h, the single source (the C build asserts sizeof(MsvShared) == MSV_SHARED_SIZE)"""
    text = (HERE / "musicsvc.h").read_text()
    out = {m.group(1): int(m.group(2), 0) for m in re.finditer(r"^#define\s+(MSV_ABI|MSV_SHARED_SIZE|MSV_HOOK_ID|MSV_SLOT_FLASH)\s+(0x[0-9a-fA-F]+|\d+)u?\b", text, re.M)}
    assert len(out) == 4, "watch/musicsvc.h: missing one of MSV_ABI, MSV_SHARED_SIZE, MSV_HOOK_ID, MSV_SLOT_FLASH (%s)" % sorted(out)
    return out


def music_native_patches(glues, loader_bytes, encode_b, encode_bl):
    """[(vma, stock bytes, new bytes, what)] of --music-native"""
    tx = glues["music_tx_hook"]; off = tx - 0x2c3a0524
    svc = read_musicsvc(); want = (svc["MSV_HOOK_ID"], svc["MSV_ABI"] | svc["MSV_SHARED_SIZE"] << 16)
    assert svc["MSV_HOOK_ID"] == HOOK_ID and svc["MSV_SLOT_FLASH"] == MUSIC_SLOT_FLASH, "watch/musicsvc.h and this script disagree on MSV_HOOK_ID / MSV_SLOT_FLASH"
    assert tx % 4 == 0 and struct.unpack_from("<II", loader_bytes, off - 8) == want, \
        "music_tx_hook is not preceded by (MSV_HOOK_ID, MSV_HOOK_WORD %#010x) of watch/musicsvc.h: a stale loader build?" % want[1]
    out = [(MUSIC_TX[0], bytes.fromhex(MUSIC_TX[1]), encode_b(MUSIC_TX[0], tx), MUSIC_TX[2]),
           (MUSIC_RX[0], bytes.fromhex(MUSIC_RX[1]), struct.pack("<I", (glues["music_rx_filter"] - 0x20000000) | 1), MUSIC_RX[2])]
    for site, what in MUSIC_LINKED_SITES:
        out.append((site, encode_bl(site, MUSIC_LINKED), encode_bl(site, glues["music_linked"]), "%s: bl 0x2c0e6ef4 -> bl music_linked" % what))
    return out


def read_config():
    """TILE_DEF_* defaults and TILE_N from watch/tile_config.h, the single source (the cfg file on the band overrides the defaults at run time)"""
    text = (HERE / "tile_config.h").read_text()
    defs = {m.group(1): int(m.group(2), 0) for m in re.finditer(r"^#define\s+(TILE_DEF_\w+)\s+(0x[0-9a-fA-F]+|\d+)\b", text, re.M)}
    n = int(re.search(r"^#define\s+TILE_N\s+(\d+)", text, re.M).group(1))
    assert n == len(TILES) and len(defs) == n, "tile_config.h has %d tiles / %d defaults, the build has %d" % (n, len(defs), len(TILES))
    for t in TILES: assert "TILE_DEF_" + t[4] in defs, "TILE_DEF_%s missing in tile_config.h" % t[4]
    assert all(0 <= v < 16 or v == 0xff for v in defs.values()), "default slot out of range 0..15 / 0xff: %s" % defs          # F3X_SLOTS = 16 in the toolkit's ui.h
    real = [v for v in defs.values() if v != 0xff]; assert len(set(real)) == len(real), "two tiles share a default slot: %s" % defs
    assert [t[3] for t in TILES] == ["tile_create_" + t[4].lower() for t in TILES]
    return defs


def desc_addr(index): return TILE_TABLE + TILE_DESC * index


def check_registry(orig, tile_id, index):
    """the registry maps tile id -> RAM descriptor pointer; that must be the descriptor we patch (index != id)"""
    off = REGISTRY - BASE + 8 * tile_id
    rid, ptr = struct.unpack_from("<II", orig, off)
    assert rid == tile_id and ptr == TILE_RAM + TILE_DESC * index, "registry entry %#x holds id %#x ptr %#x: tile %#x is not descriptor %d (another firmware?)" % (REGISTRY + 8 * tile_id, rid, ptr, tile_id, index)


def tile_patches(glues):
    """[(vma, stock bytes, new bytes, what)] for every tile: create -> glue (Thumb, 0x0c alias), event/leave -> none, window 0xffff, param 0"""
    out = []
    for name, tid, index, sym, _slot, fields in TILES:
        d = desc_addr(index); new = {0x00: struct.pack("<I", (glues[sym] - 0x20000000) | 1), 0x08: bytes(4), 0x10: bytes(4), 0x14: b"\xff\xff", 0x18: bytes(4)}
        for off, hexbytes, what in fields:
            if off in PATCHED_OFFSETS: out.append((d + off, bytes.fromhex(hexbytes), new[off], "%s: %s" % (name, what)))
    for name, win, old, sym, what in WRAPS:
        out.append((WIN_RECORDS + 0x30 * win + WIN_EVENT, bytes.fromhex(old), struct.pack("<I", (glues[sym] - 0x20000000) | 1), "window %#x (%s) event: %s -> %s" % (win, name, what, sym)))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("stock", type=Path); ap.add_argument("out", type=Path)
    ap.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
    ap.add_argument("--no-bluetooth-patches", action="store_true")
    ap.add_argument("--original-tiles", action="store_true", help="compile with TILE_ORIGINAL_SUPPORTED=1 (0xfe = the stock tile; the capability answer advertises it; docs/tiles.md#original-tiles)")
    ap.add_argument("--reply-keyboard-hook", action="store_true", help="also add the \"Write reply\" row on the stock Reply page that opens the keyboard app chosen in /user/kbd.cfg (watch/reply_host.c, docs/reply-keyboard.md): 2 patched page builders")
    ap.add_argument("--music-native", action="store_true", help="also let the stock Music controller drive the band's resident Music player (watch/music_native.c, docs/music-app.md): 12 guarded stock patches")
    ap.add_argument("--gps-pin", action="store_true", help="also add the GPS pin of the watch face (watch/gps_pin/, docs/gps-pin-patch.md): one hook in the face window + code and pixels in the free flash")
    ap.add_argument("--whatsapp-notification", action="store_true", help="EXPERIMENTAL WhatsApp notification action; emulator only")
    ap.add_argument("--call-name", action="store_true", help="EXPERIMENTAL: the name the phone sends with a /user/cn/ or /user/cp/ read replaces \"Unknown\" or the number on the ringing page (watch/call_name.c); 1 patched call; emulator only")
    a = ap.parse_args(); tk = a.toolkit.resolve()
    rev = subprocess.check_output(["git", "-C", str(tk), "rev-parse", "HEAD"], text=True).strip()
    if rev != PIN: sys.exit("Unsupported toolkit revision %s; expected %s" % (rev, PIN))
    slots = read_config()
    for d in ("watch", "assets", "firmware"): sys.path.insert(0, str(tk / "src" / d))
    import build_loader, gen, mkicon, build_package as bp, fwd

    work = tempfile.mkdtemp(prefix="fit3_tile_"); loader = os.path.join(work, "loader.bin"); tmp = os.path.join(work, "hub.bin")
    # Generate a checked source overlay. Never edit the pinned toolkit checkout.
    hub = (tk / "src/watch/hub.c").read_text()
    old_limit = "#define MAX_IMAGE 0x8000u"
    assert hub.count(old_limit) == 1, "unexpected toolkit Hub image limit"
    Path(work, "project_hub.c").write_text(hub.replace(old_limit, "#define MAX_IMAGE 0x20000u"))
    # the same configuration as `build_firmware.py stock out.bin` (Hub, no built-in apps, installable apps, native transitions) with our source; the slots come from tile_config.h through #include
    gdir = gen.generate([], True, os.path.join(work, "gen"), True, True)
    syms = build_loader.build(str(HERE / "tile_loader.c"), loader, quiet=True, defines=["WINDOW_ID=0x2b"] + (["TILE_ORIGINAL_SUPPORTED=1"] if a.original_tiles else []) + (["REPLY_HOOK=1"] if a.reply_keyboard_hook else []) + (["MUSIC_NATIVE=1"] if a.music_native else []) + (["WA_NATIVE=1"] if a.whatsapp_notification else []) + (["CALL_NAME=1"] if a.call_name else []), include_dirs=[gdir, work, str(HERE)])
    glues = {}
    for _n, _t, _i, sym, _s, _f in TILES:
        assert sym in syms, "%s was dropped from the loader" % sym
        glues[sym] = syms[sym] & ~1
    assert len(set(glues.values())) == len(glues), "two tiles share one create entry"
    for _n, _w, _o, sym, _x in WRAPS:
        assert sym in syms, "%s was dropped from the loader" % sym
        glues[sym] = syms[sym] & ~1
    assert "tile_cap_open" in syms, "tile_cap_open was dropped from the loader"
    glues["tile_cap_open"] = syms["tile_cap_open"] & ~1
    reply_syms = ("reply_page", "reply_refresh")                  # the "Write reply" row (reply_host.c): toolkit build_package.py reply_hook patches the two page builders
    if a.reply_keyboard_hook:
        for sym in reply_syms:
            assert sym in syms, "%s was dropped from the loader" % sym
            glues[sym] = syms[sym] & ~1
    else: assert not any(sym in syms for sym in reply_syms), "Reply hook compiled without --reply-keyboard-hook"
    music_syms = ("music_tx_hook", "music_rx_filter", "music_linked")
    if a.music_native:
        for sym in music_syms:
            assert sym in syms, "%s was dropped from the loader" % sym
            glues[sym] = syms[sym] & ~1
    else: assert not any(sym in syms for sym in music_syms), "Music hooks compiled without --music-native"
    if a.whatsapp_notification:
        assert "wa_native_hook" in syms
        glues["wa_native_hook"] = syms["wa_native_hook"] & ~1
        assert 0x2c3a052c <= glues["wa_native_hook"] < 0x2c3af900 and glues["wa_native_hook"] % 4 == 0, "WhatsApp hook outside viewer capability bounds"
    if a.call_name:
        assert "call_label" in syms, "call_label was dropped from the loader"
        glues["call_label"] = syms["call_label"] & ~1
    else: assert "call_label" not in syms, "Caller name compiled without --call-name"
    icon = mkicon.encode(*mkicon.draw("hub"))
    bp.build(str(a.stock), tmp, open(loader, "rb").read(), label="Application Hub", icon=icon, slot=0x2b, languages="en", validate=False, quiet=True,
             bluetooth_patches=not a.no_bluetooth_patches, takeover={"create": syms["world_create"] | 1, "event": syms["world_event"] | 1},
             reply_hook={"main": syms["reply_page"] | 1, "refresh": syms["reply_refresh"] | 1} if a.reply_keyboard_hook else None)
    size = os.path.getsize(loader); used = size + 16 + len(icon) + 15; free = bp.FREE_END - bp.FREE_START
    # --- the descriptor patches
    stock = fwd.Package.load(str(a.stock)); orig = stock.raw(fwd.MAIN)
    pkg = fwd.Package.load(tmp); raw = bytearray(pkg.raw(fwd.MAIN))
    changed = [i for i in range(len(orig)) if orig[i] != raw[i]]
    for name, tid, index, sym, slot_name, fields in TILES:
        check_registry(orig, tid, index)
        d = desc_addr(index); assert TILE_TABLE <= d and d + TILE_DESC <= TILE_TABLE + 21 * TILE_DESC
        assert sum(len(bytes.fromhex(h)) for _o, h, _w in fields) == TILE_DESC, "descriptor field list of %s does not cover 0x1c bytes" % name
        for off, hexbytes, what in fields:                  # EVERY stock byte of the descriptor, patched or not, must be what was analysed
            old = bytes.fromhex(hexbytes); lo = d + off - BASE
            assert orig[lo:lo + len(old)] == old, "tile descriptor %#x does not hold %s (%s: %s): another version?" % (d + off, old.hex(), name, what)
        assert glues[sym] < bp.FREE_START + size
    patches = tile_patches(glues)
    cap_site = 0x2c0c3388
    cap_old = bytes.fromhex("7ff0a8fc")
    assert bp.encode_bl(cap_site, 0x2c142cdc) == cap_old, "unexpected capability hook original target"
    patches.append((cap_site, cap_old, bp.encode_bl(cap_site, glues["tile_cap_open"]), "061 export open -> tile capability dispatcher"))
    if a.whatsapp_notification:
        patches.append((0x2c1d17f2, bytes.fromhex("334b0026"), bp.encode_bl(0x2c1d17f2, glues["wa_native_hook"]), "notification menu -> WhatsApp action"))
    if a.call_name:
        # ringing page builder 0x2c152bd8: `add r3, sp, #0x118` (r3 = the call record) then `bl 0x2c152b54` (the name label)
        assert orig[CALL_SITE - 2 - BASE:CALL_SITE - BASE] == bytes.fromhex("46ab"), "caller-name guard at %#x: another version?" % (CALL_SITE - 2)
        assert bp.encode_bl(CALL_SITE, CALL_STOCK) == bytes.fromhex("fff71fff"), "unexpected caller-name call target"
        patches.append((CALL_SITE, bytes.fromhex("fff71fff"), bp.encode_bl(CALL_SITE, glues["call_label"]), "ringing page: bl 0x2c152b54 -> bl call_label"))
    if a.music_native:
        assert bp.encode_bl(MUSIC_LINKED_SITES[0][0], MUSIC_LINKED) == bytes.fromhex("0df703ff"), "encode_bl does not reproduce the stock call at 0x2c1d90ea"
        patches += music_native_patches(glues, open(loader, "rb").read(), bp.encode_b, bp.encode_bl)
    for sym, g in glues.items(): assert bp.FREE_START <= g < bp.FREE_START + size, "%s %#x is not inside the loader" % (sym, g)
    ranges = []
    for vma, old, new, what in patches:
        lo, hi = vma - BASE, vma - BASE + len(old)
        assert orig[lo:hi] == old, "tile descriptor %#x does not hold %s (%s): another version?" % (vma, old.hex(), what)
        assert raw[lo:hi] == old, "%#x was already changed by the package builder" % vma
        assert not (bp.FREE_START <= vma < bp.FREE_END), "patch %#x is inside the loader area" % vma
        assert not any(i in range(lo, hi) for i in changed), "patch %#x overlaps another change" % vma
        assert not any(lo < h and l < hi for l, h in ranges), "patch %#x overlaps another tile patch" % vma
        assert len(new) == len(old)
        ranges.append((lo, hi)); raw[lo:hi] = new
    pin = None
    if a.gps_pin:
        sys.path.insert(0, str(HERE / "gps_pin")); import gps_pin
        assert bp.FREE_START + used <= gps_pin.CODE_BASE, "loader + icon end at %#x, past the GPS pin code at %#x" % (bp.FREE_START + used, gps_pin.CODE_BASE)
        pin = gps_pin.apply(raw, orig, changed_elsewhere=set(changed) | {i for lo, hi in ranges for i in range(lo, hi)})
        print(gps_pin.describe(pin[0], pin[1]))
    assert raw[MUSIC_SLOT_FLASH - BASE:MUSIC_SLOT_FLASH - BASE + 4] == bytes(4), "flash %#x (the Music player's slot word, watch/musicsvc.h) is not zero" % MUSIC_SLOT_FLASH
    # The capability signature is embedded next to the hook in loader code;
    # never initialize a separate stock-owned touch-buffer word at boot.
    if a.whatsapp_notification:
        cap = glues["wa_native_hook"] - BASE - 8
        assert raw[cap:cap + 8] == bytes.fromhex("57414332a8bebccd"), "WhatsApp hook signature missing"
    # A probe may keep its callbacks alive until reset (watch/btprobe.h).
    # Reserve the zero initializer; this assertion itself adds no firmware bytes.
    probe_slot = int(re.search(r"^#define BP_SLOT_FLASH (0x[0-9a-fA-F]+)u$", (HERE / "btprobe.h").read_text(), re.M).group(1), 16)
    assert raw[probe_slot - BASE:probe_slot - BASE + 4] == bytes(4), "BT probe slot initializer overlaps firmware data"
    # The Battery sampler's slot word (watch/battresident.h): its reset copy must be zero.
    batt_slot = int(re.search(r"^#define BR_SLOT_FLASH (0x[0-9a-fA-F]+)u", (HERE / "battresident.h").read_text(), re.M).group(1), 16)
    assert raw[batt_slot - BASE:batt_slot - BASE + 4] == bytes(4), "Battery slot initializer overlaps firmware data"
    # Reset-zeroed native WhatsApp handoff mailbox (watch/wa_handoff.h).
    assert raw[0x2c3af910 - BASE:0x2c3af920 - BASE] == bytes(16), "WhatsApp handoff initializer overlaps firmware data"
    if a.whatsapp_notification:
        assert raw[0x2c3af8fc - BASE:0x2c3af900 - BASE] == bytes(4), "WhatsApp arm initializer overlaps firmware data"
    if a.call_name:
        text = (HERE / "callname.h").read_text()
        box = int(re.search(r"^#define CN_FLASH (0x[0-9a-fA-F]+)u", text, re.M).group(1), 16)
        assert raw[box - BASE:box - BASE + CALL_BOX_SIZE] == bytes(CALL_BOX_SIZE), "caller-name mailbox initializer overlaps firmware data"
    pkg.set_raw(fwd.MAIN, fwd.fix_main_crc(bytes(raw))); pkg.save(str(a.out))
    r = subprocess.run([sys.executable, "-I", str(tk / "src/firmware/validate_fwd.py"), str(a.out)], capture_output=True, text=True)
    print(r.stdout.rstrip())
    if r.returncode: sys.exit("validate_fwd.py FAILED:\n" + r.stdout + r.stderr)
    # --- every changed byte must be one we meant to change (expected: image CRC, BT patches, loader+icon, take-over of 0x2b, list-row icon pointer, bx lr no-ops, language label, the descriptors)
    final = fwd.Package.load(str(a.out)).raw(fwd.MAIN)
    diff = [BASE + i for i in range(len(orig)) if orig[i] != final[i]]
    outside = [x for x in diff if not (bp.FREE_START <= x < bp.FREE_END)]
    spans = []
    for x in outside:
        if spans and x - spans[-1][1] <= 1: spans[-1][1] = x
        else: spans.append([x, x])
    print("default slots (watch/tile_config.h, overridden by /user/tiles.cfg on the band): " + ", ".join("%s=%s" % (k, "none" if v == 0xff else "%d (/user/hub/a%02d.f3x)" % (v, v)) for k, v in slots.items()))
    for name, tid, index, sym, slot_name, _f in TILES:
        d = desc_addr(index)
        print("%s (tile id %#x, descriptor %d at %#x): create -> %s %#x, loads the slot of cfg entry %d (default %s); descriptor now %s" % (name, tid, index, d, sym, glues[sym], [t[0] for t in TILES].index(name), "none" if slots["TILE_DEF_" + slot_name] == 0xff else slots["TILE_DEF_" + slot_name], final[d - BASE:d - BASE + TILE_DESC].hex()))
    for vma, old, new, what in patches: print("  %#x %s -> %s%s  (%s)" % (vma, old.hex(), new.hex(), "" if old != new else " (unchanged)", what))
    print("changed ranges outside the loader area (%d ranges, %d bytes):" % (len(spans), len(outside)))
    for s, e in spans: print("  %#x..%#x  %d byte(s)" % (s, e, e - s + 1))
    print("loader %d bytes (tile glue at %s), free flash %d of %d bytes used, %d left" % (size, ", ".join("%s %#x" % kv for kv in glues.items()), used, free, free - used))
    print("done:", a.out)


if __name__ == "__main__": main()
