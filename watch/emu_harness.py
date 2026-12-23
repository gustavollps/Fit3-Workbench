"""Shared machinery of the firmware-emulator harnesses (watch/capture*.py).  See docs/watch-emulator.md.

Every harness used to carry ~100 identical lines (package build, font extraction and seeding, file-system hooks, motor/screen hooks) and they drifted. This module owns them:

  parse/prepare   make_parser(), prepare(): pin and stock-hash checks, build of our apps and of the flash package, main image, fonts
  Harness         the emulator wrapper (a toolkit `Screen`): virtual file layer with correct handle semantics (read AND write handles are dropped on close), hooks that every
                  harness needs (fopen/fread/fwrite/fclose, a folder model for fs_opendir/fs_closedir/mkdir_p, wm_open log, motor log), the premapped top page, the unmapped-access audit, font boot.
  opt-in helpers  Harness.hook_sensor_hub(), hook_screen_power(), hook_notice_transport(): per-app fakes, installed only by the scripts that need them.

Guarantees for every harness that goes through Harness:
  * the page 0xfffff000 is mapped before the emulator runs anything (a fresh toolkit emulator raises UC_ERR_MAP on the first load through the pointer 0xffffffff that stock label drawing makes,
    nondeterministically in the full harness: docs/tiles-feasibility.md, "Unmapped accesses and the harness fault");
  * every access to memory the model does not have is logged, and `assert_clean()` fails unless each one comes from the allow-listed stock functions (BENIGN_PC / BENIGN_FETCH_FROM);
  * a closed file handle is gone, whether it was opened for reading or writing.

Hook points of the fidelity steps (constructor options / methods; each is the single place to change):
  (a) start-up:   Harness.run_startup(e)     called right after FwEmu construction (after the premap) and before lv_init (the toolkit's Probe runs it in its constructor). IMPLEMENTED: apply_startup + emu_rom, option `startup=` / --no-startup.
  (b) heap:       Harness.configure_heap(e)   IMPLEMENTED (fidelity step 4): every emulator heap is a watch/emu_heap.py Heap (first fit, coalescing free, copying realloc; double free, free of an unknown
                  pointer and exhaustion raise HeapError): the LVGL heap (firmware lv_mem_* = boot-ROM pool 3, and the harness's scratch e.alloc/put_cstr) at LVGL_BASE (options `lvgl_poison=`,
                  `lvgl_heap_size=`), the other ROM pools (watch/emu_rom.py) and, through Harness.install_app_heap(), app_malloc/app_free (capture_tile.py replaces that by its tracking allocator).
  (c) snapshot:   Harness.snapshot() / restore()   raise NotImplementedError; must cover Unicorn memory + registers and the Python-side state (fd, written, nextfile, heaps, hooks' counters).
"""
import argparse
import atexit
import hashlib
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parent.parent
PIN = "c9ecea8a3278553c3e768d648dc090fc4725de4f"
STOCK_HASH = "25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a"
TOP_PAGE = 0xfffff000
APP_HEAP = 0x20600000                                 # start of the toolkit Screen's app heap (the app image is loaded there)
APP_HEAP_END = 0x207c0000                             # end of the app heap: fw_emu's HEAP_END, below the emulator stack (STACK_TOP 0x207ff000)
LVGL_BASE = 0x20400000                                # LVGL heap of the emulator: fw_emu's HEAP_BASE, up to APP_HEAP (2 MB). The band's pool-3 base and size are set up by the boot ROM and
                                                      # are not in the main image (docs/watch-emulator.md, "Heaps"), so this stays the emulator's own layout.
BAND_FONT = ROOT / "build/band-fonts/FONT_ROBOTO_22_GBK_en.bin"   # optional private band font: fallback for glyphs the language-pack subsets lack (Harness.load_band_font)

# --toolkit decides where the toolkit's modules are imported from, so it is read before the first import below (every harness passes the same option to its own parser later).
_pre = argparse.ArgumentParser(add_help=False)
_pre.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
_pre.add_argument("--no-startup", action="store_true")
_pre.add_argument("--heap-poison", type=lambda x: int(x, 0), default=0xA5)
_pre_args = _pre.parse_known_args()[0]
POISON_DEFAULT = _pre_args.heap_poison & 0xff                          # default of Harness(lvgl_poison=None): fill byte of new firmware-heap blocks (--heap-poison)
TOOLKIT = _pre_args.toolkit.resolve()
# default of Harness(startup=None): boot-time RAM initialisation + ROM function models on, unless the script was started with --no-startup
STARTUP_DEFAULT = not _pre_args.no_startup
for _part in ("src/emu", "src/firmware", "src/assets", "src/f3x"):
    sys.path.insert(0, str(TOOLKIT / _part))
import fw_emu                                       # noqa: E402
import fwx                                          # noqa: E402
import lvlang                                       # noqa: E402
import lvfont                                       # noqa: E402
from screenshot import Screen, children             # noqa: E402,F401  (children is re-exported for the scripts)
from emu_startup import apply_startup               # noqa: E402
import emu_rom                                      # noqa: E402
from emu_heap import Heap, HeapError                # noqa: E402,F401  (HeapError is re-exported for the scripts)
from unicorn import UC_HOOK_CODE                                # noqa: E402
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_R2   # noqa: E402

# ---- unmapped-access allow-list. Every access to memory the model does not have is logged (the toolkit maps such a page lazily); an access from anywhere but these stock functions is new.
# They are all stock LVGL code, hit by the stock Hub of the known-good build as well (docs/tiles-feasibility.md, "Unmapped accesses"); an access from our glue, a loaded app or other stock code is unexpected.
# With start-up and the ROM models (the default) only the indev read is left: in all 7 harnesses (2026-12-01) the font-cache poison read, the label-draw reads derived from it and the ROM fetches are gone
# (the ROM code pages are mapped and modelled by watch/emu_rom.py). The old lists apply with --no-startup.
BENIGN_PC = {0x2c27d7a4: 282}                                                            # lv event dispatch: lv_indev_get_act() feedback hook of the NULL driver (READ 0x8)
BENIGN_FETCH_FROM = {}                                                                   # callers allowed to fetch from unmapped memory (none: a fetch outside the modelled ROM is a wild call)
BENIGN_PC_NO_STARTUP = {0x2c27d7a4: 282, 0x2c288aac: 230, 0x2c284ddc: 2394, 0x2c28a7bc: 480}        # + font glyph cache (a field of a fresh LVGL block, poisoned), label draw and its copy loop
BENIGN_FETCH_FROM_NO_STARTUP = {0x2c288ef4: 22, 0x2c288010: 1432, 0x2c213710: 416, 0x2c116eb4: 100}  # callers of ROM functions (tick, memset, pool alloc), answered "return 0" by the lazy mapper
_active = {"startup": True}                                                              # mode of the harness built last in this process (Harness.run_startup)
_last = {"harness": None, "reported": False}                                             # the harness built last: its heap report is printed at exit if assert_clean() did not print it


@atexit.register
def _report_heaps_at_exit():
    h = _last["harness"]
    if h is not None and not _last["reported"] and getattr(h, "lvgl_heap", None) is not None:
        print("Heaps at exit (the run did not reach assert_clean):\n" + h.heap_report(), flush=True)
KIND = {19: "READ", 20: "WRITE", 21: "FETCH"}


def _inside(table, a):
    a &= ~1
    if 0x0c000000 <= a < 0x0d000000: a += 0x20000000                 # flash alias -> flash
    return any(lo <= a < lo + n for lo, n in table.items())


def is_unexpected(event):
    """event = (access kind, address, size, pc, lr); True unless it comes from an allow-listed stock function"""
    access, _addr, _size, pc, lr = event
    pcs, fetch = (BENIGN_PC, BENIGN_FETCH_FROM) if _active["startup"] else (BENIGN_PC_NO_STARTUP, BENIGN_FETCH_FROM_NO_STARTUP)
    return not (_inside(pcs, pc) or (access == 21 and _inside(fetch, lr)))


_after_construct = []     # callbacks for the FwEmu being built right now (Harness.__init__ pushes one)
_audit_installed = False
def _install_audit():
    """wrap FwEmu._unmapped (class level, once, before any emulator is built: the toolkit binds the hook in its constructor); the log lives on the emulator instance as `unmapped_log`"""
    global _audit_installed
    if _audit_installed: return
    inner = fw_emu.FwEmu._unmapped
    def logged(self, uc, access, addr, size, value, ud):
        if not hasattr(self, "unmapped_log"): self.unmapped_log = []
        self.unmapped_log.append((access, addr, size, uc.reg_read(UC_ARM_REG_PC), uc.reg_read(UC_ARM_REG_LR)))
        return inner(self, uc, access, addr, size, value, ud)
    fw_emu.FwEmu._unmapped = logged
    # run the harness's set-up on the emulator right after FwEmu construction: the toolkit's Probe calls lv_init() in ITS constructor, i.e. before Screen.__init__ returns, so everything that must
    # precede the first firmware call (premap, .data/.bss start-up, heap options) has to happen here
    init = fw_emu.FwEmu.__init__
    def constructed(self, *a, **k):
        init(self, *a, **k)
        if _after_construct: _after_construct.pop()(self)
    fw_emu.FwEmu.__init__ = constructed
    _audit_installed = True


# ---- command line and package preparation
def make_parser(doc, *, hub_options=True):
    """the options every harness shares; hub_options adds --package/--install (the Hub-driven harnesses)"""
    p = argparse.ArgumentParser(description=doc)
    p.add_argument("--stock", type=Path, default=ROOT / ".research/fit3-flasher/firmware/stock-aza3.bin")
    p.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
    p.add_argument("--out", type=Path, default=ROOT / "build/screenshots")
    p.add_argument("--no-startup", action="store_true", help="old emulator behaviour for comparison: no boot-time .data/.bss/RAM-code initialisation and every ROM call returns 0")
    p.add_argument("--heap-poison", default="0xA5", help="fill byte of new LVGL and ROM-pool heap blocks (default 0xA5 shows reads of unwritten fields; 0x00 = zeroed blocks)")
    if hub_options:
        p.add_argument("--package", type=Path, help="emulate this prebuilt flash package (built from the same stock) instead of the demo Hub build")
        p.add_argument("--install", type=Path, action="append", default=[], help="extra .f3x files presented in slots a01, a02, ... after Home controls in a00")
    return p


def run(*items):
    subprocess.run([str(x) for x in items], check=True, cwd=ROOT)


def prepare(args, *, kind="hub", announce=True, tile_flags=(), only=()):
    """pin/stock checks, build of our apps (watch/build.py) and of the flash package, main image and Samsung language-pack fonts. kind: "hub" (toolkit demo Hub build), "tile"
    (watch/build_tile_package.py), "project-hub" (watch/build_tile_package.py --no-bluetooth-patches: the project Hub overlay, which takes app images up to 128 KiB where the toolkit
    Hub stops at 32 KiB; watch/capture_music.py) or "stock" (the unmodified stock package itself, nothing built: the stock baseline of watch/capture_stock_tiles.py).
    only: build just these apps (names of watch/build.py --only) instead of all of them, which takes most of a short run.
    tile_flags: extra watch/build_tile_package.py options for kind "tile" (e.g. "--reply-keyboard-hook")."""
    toolkit, stock, output = args.toolkit.resolve(), args.stock.resolve(), args.out.resolve()
    assert subprocess.check_output(["git", "-C", str(toolkit), "rev-parse", "HEAD"], text=True).strip() == PIN
    assert hashlib.sha256(stock.read_bytes()).hexdigest() == STOCK_HASH, "Wrong private stock input"
    private = ROOT / "build/watch-emulator-private"
    private.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)
    if kind != "stock" and only:
        for app in only: run("python3", ROOT / "watch/build.py", "--toolkit", toolkit, "--only", app)
    elif kind != "stock": run("python3", ROOT / "watch/build.py", "--toolkit", toolkit)
    if kind == "stock":
        package = stock
    elif getattr(args, "package", None):
        package = args.package.resolve()
        run("python3", "-I", toolkit / "src/firmware/validate_fwd.py", package)
    elif kind == "tile":
        package = private / "tile-emulator-only.bin"
        run("python3", ROOT / "watch/build_tile_package.py", stock, package, "--toolkit", toolkit, *tile_flags)
    elif kind == "project-hub":
        package = private / "project-hub-emulator-only.bin"
        run("python3", ROOT / "watch/build_tile_package.py", stock, package, "--toolkit", toolkit, "--no-bluetooth-patches")
    else:
        package = private / "hub-emulator-only.bin"
        run("python3", "-I", toolkit / "src/build_firmware.py", stock, package, "--hub", "counter,dice", "--no-bluetooth-patches")
    parts = fwx.components(package)
    main = private / {"tile": "main-tile.bin", "stock": "main-stock.bin", "project-hub": "main-project-hub.bin"}.get(kind, "main-hub.bin")
    main.write_bytes(parts[fwx.MAIN])
    fonts = private / "fonts"
    fonts.mkdir(exist_ok=True)
    lang = lvlang.Lang(parts["/nand/system/font/language_en.res"])
    font_sizes = {}
    for offset, size, key in lang.fonts:
        data = lang.d[offset:offset + size]
        font = lvfont.Font(data)
        path = fonts / f"language-{font.size}-{key}.bin"
        path.write_bytes(data)
        font_sizes.setdefault(font.size, path)
    if announce: print("Samsung language-pack font sizes:", sorted(font_sizes), flush=True)
    return SimpleNamespace(toolkit=toolkit, stock=stock, output=output, private=private, package=package, main=main, fonts=fonts, font_sizes=font_sizes, lang=lang)


def hub_virtual(args, *apps):
    """/user/hub files of a Hub-driven harness: Home controls in a00, `apps` (names of build/watch/<name>.f3x) in a01.., then the --install files"""
    virtual = {"/user/hub/a00.f3x": (ROOT / "build/watch/home_controls.f3x").read_bytes()}
    slot = 1
    for app in apps:
        virtual["/user/hub/a%02d.f3x" % slot] = (ROOT / "build/watch" / (app + ".f3x")).read_bytes(); slot += 1
    for extra in args.install:
        virtual["/user/hub/a%02d.f3x" % slot] = extra.resolve().read_bytes(); slot += 1
    return virtual


class Handle:
    """an open file of the virtual file layer: reads walk `data`, writes append to written[path]"""
    def __init__(self, path, data=None, writing=False):
        self.path, self.data, self.pos, self.writing = path, data, 0, writing


class Harness(Screen):
    """toolkit Screen + the shared hooks. Subclass it for the per-app fakes; construct with the prepared environment and the virtual files.

    virtual    path -> bytes the firmware can open for reading (mutable: scripts add/remove files during a run)
    writable   predicate(path) -> bool: which paths the firmware may open with mode "w"; the bytes it writes are collected in `written[path]` (a bytearray, reset by every open for writing)
    """
    def __init__(self, env, virtual, *, writable=None, lvgl_poison=None, lvgl_heap_size=APP_HEAP - LVGL_BASE, heap_errors="raise", startup=None):
        _install_audit()
        self.env, self.virtual, self.writable = env, virtual, writable or (lambda path: False)
        assert 0 < lvgl_heap_size <= APP_HEAP - LVGL_BASE, "the LVGL heap must end at or below the app heap (%#x)" % APP_HEAP
        self.startup_option, self.lvgl_options = startup, dict(poison=POISON_DEFAULT if lvgl_poison is None else lvgl_poison, size=lvgl_heap_size, errors=heap_errors)
        _after_construct.append(self._prepare_emulator)
        _last.update(harness=self, reported=False)
        super().__init__(str(env.main), str(env.fonts))
        assert not _after_construct, "FwEmu was not constructed by Screen.__init__"
        e = self.e
        self.install_app_heap()
        self.fd = {}; self.nextfile = 100; self.written = {}; self.write_opens = {}; self.io_errors = []; self.fail_read = set()
        self.opens = []; self.motor = []
        e.hook(0x2c0c575c, self.file_open)
        e.hook(0x2c142dcc, self.file_read)
        e.hook(0x2c142ee0, self.file_write)
        e.hook(0x2c142c24, self.file_close)
        self.dirs = set(); self.absent_dirs = set(); self.mkdirs = []; self.dir_handles = 0
        e.hook(0x2c1435e0, self.mkdir_p)                                                    # mkdir -p
        e.hook(0x2c143428, self.fs_opendir)
        e.hook(0x2c143530, lambda em: 0)                                                    # fs_closedir
        e.hook(0x2c225ddc, lambda em: self.opens.append(tuple(em.arg(i) for i in range(4))) or 0)   # wm_open(op, id, arg, anim)
        e.hook(0x2c1423f8, lambda em: self.motor.append(em.arg(0)) or 1)                    # motor_once

    # ---- hook points of the next fidelity steps (docstring above)
    def _prepare_emulator(self, e):
        """called by the patched FwEmu constructor: after construction and before lv_init (Probe) or any other firmware call"""
        e.uc.mem_map(TOP_PAGE, 0x1000); e._pages.add(TOP_PAGE)         # the premap (see the module docstring)
        e.poison = self.lvgl_options["poison"]                         # before the ROM models: their pool heap fills with it too
        self.run_startup(e)
        self.configure_heap(e)
    def run_startup(self, e):
        """(a) start-up, on by default (`startup=None` -> STARTUP_DEFAULT, i.e. unless --no-startup): the boot-time RAM contents (watch/emu_startup.py apply_startup: RAM vector table,
        RAM code, .data copy, .bss zero) and the Python models of the boot-ROM functions (watch/emu_rom.py: memset, memcpy, pool heap, panic/__stack_chk_fail, trace, tick; every other
        ROM call still returns 0 but is counted). `startup=False` reproduces the old emulator: RAM all zero, every ROM call "return 0" through the lazy mapper. Sets self.startup and self.rom."""
        self.startup = STARTUP_DEFAULT if self.startup_option is None else bool(self.startup_option)
        self.rom = None; _active["startup"] = self.startup
        if not self.startup: return
        apply_startup(e)
        self.rom = emu_rom.install(e, heap_errors=self.lvgl_options["errors"])
    def configure_heap(self, e):
        """(b) the LVGL heap: a watch/emu_heap.py Heap from LVGL_BASE (`lvgl_heap_size=` bytes, at most up to APP_HEAP) behind the firmware's lv_mem_alloc/realloc/free (0x2c14a7e4/ec/fe =
        boot-ROM heap_*(3, ...); the ROM model routes pool 3 here as well). New blocks are filled with `lvgl_poison=` (0xA5 by default, so a field read before it is written shows up as
        0xa5a5a5a5; 0x00 gives zeroed blocks); freed memory is reused (first fit, coalesced) and keeps its bytes, as a real heap does. The harness's own scratch memory (e.alloc, e.put_cstr)
        comes from the same heap (tag "scratch", never freed), so e.heap, the high-water mark, keeps its old meaning. Double free, free of an unknown pointer and exhaustion raise HeapError
        (`heap_errors="log"` records them in self.lvgl_heap.errors instead; stock baselines). The free/size behaviour of the band's own allocator is not known (docs/watch-emulator.md, "Heaps")."""
        h = self.lvgl_heap = e.lvgl_heap = Heap("LVGL", LVGL_BASE, LVGL_BASE + self.lvgl_options["size"], write=e.write, read=e.read, fill=e.poison, on_error=self.lvgl_options["errors"])
        e.heap = h.top
        def alloc(n, fill=None, tag=None):
            p = h.alloc(n, fill=-1 if fill is None else fill, tag=tag); e.heap = h.top; return p
        def realloc(p, n):
            q = h.realloc(p, n); e.heap = h.top; return q
        e.alloc = lambda n, fill=None: alloc(n, fill, "scratch")       # FwEmu.alloc(n, fill=None): raw scratch memory (put_cstr and the scripts' buffers)
        e.hook(fw_emu.FW_ALLOC, lambda em: alloc(em.arg(0)))
        e.hook(fw_emu.FW_REALLOC, lambda em: realloc(em.arg(0), em.arg(1)))
        e.hook(fw_emu.FW_FREE, lambda em: h.free(em.arg(0)) or 0)
    def install_app_heap(self):
        """(b) app_malloc/app_free (0x2c0eb00c/0x2c0eb018; on the band boot-ROM pool 2): a Heap over APP_HEAP..APP_HEAP_END with the toolkit Screen's conventions (16-byte blocks, zero
        filled), now with a working free (the Screen's bump allocator never freed). The Hub loader takes the app image's code block from here. capture_tile.py replaces both hooks by
        its own tracking allocator (never reuses an address, poisons on free: a stale pointer into a freed app shows up)."""
        e = self.e
        h = self.app_heap = Heap("app", APP_HEAP, APP_HEAP_END, write=e.write, read=e.read, fill=0, align=16, on_error=self.lvgl_options["errors"])
        e.hook(0x2c0eb00c, lambda em: h.alloc(em.arg(0)))
        e.hook(0x2c0eb018, lambda em: h.free(em.arg(0)) or 0)
    def heap_report(self):
        """one line per heap: LVGL, the ROM pools (with start-up) and the app heap"""
        heaps = [self.lvgl_heap] + ([self.rom.pool_heap] if self.rom else []) + ([self.app_heap] if getattr(self, "app_heap", None) else [])
        return "\n".join(h.report() for h in heaps)
    def snapshot(self): raise NotImplementedError("(c) state snapshot is not implemented yet")
    def restore(self, state): raise NotImplementedError("(c) state restore is not implemented yet")

    # ---- fonts: the firmware's own loader and the Samsung language-pack bitmap fonts
    def boot_fonts(self, font_sizes=None, announce=True):
        e = self.e; font_sizes = font_sizes or self.env.font_sizes
        self.seed_txt()
        loaded = {}
        for size, path in font_sizes.items():
            if size not in (20, 24, 32): continue
            ptr = e.call(0x2c288010, e.put_cstr("P:/nand/system/font/" + path.name), max_insns=200_000_000)
            assert ptr, f"Firmware failed to load {path.name}"
            e.w32(ptr + 0x18, 0)  # startup is absent; explicitly initialize fallback pointer
            loaded[size] = ptr
            self.honest_glyph_lookup(ptr, lvfont.Font(path.read_bytes()))
        band = self.load_band_font()
        for ptr in loaded.values(): e.w32(ptr + 0x18, band or 0)
        if announce:
            print("Glyphs missing from the language-pack fonts: " + ("drawn from the band's own %s (LVGL fallback)" % BAND_FONT.name if band
                  else "LVGL placeholder boxes (no %s in %s)" % (BAND_FONT.name, BAND_FONT.parent.relative_to(ROOT))), flush=True)
            print("Emulator LVGL heap after required font loads:", hex(e.heap), flush=True)
        assert e.heap < APP_HEAP, "LVGL font heap overlaps app heap"
        for index, size in enumerate([86, 48, 44, 40, 36, 32, 30, 28, 24, 23, 20]):
            e.w32(0x2010b0e0 + index * 4, loaded[min(loaded, key=lambda n: abs(n - size))])
        assert 20 in loaded and 24 in loaded and 32 in loaded
        return loaded
    def honest_glyph_lookup(self, font, parsed):
        """The language-pack fonts are subsets of the English UI strings, and their format0_full cmaps (0x20..) give absent characters offset 0, which the firmware's
        lv_font_get_glyph_dsc_fmt_txt (no zero check) answers with the range's first glyph, the space: '<' at 24 px drew nothing and LVGL never asked a fallback
        (docs/watch-emulator.md, "Fonts"). The font's get_glyph_dsc pointer (+0) is redirected to a one-instruction stub whose code hook answers "not found" for a
        character the file really lacks (lvfont's cmap reading) and jumps to the firmware function otherwise, so LVGL goes on to the fallback font or its placeholder box."""
        e = self.e; real = e.u32(font) | 1
        starts = {rs for _base, rs, _rl, _gs, _cnt, fmt in parsed.maps if fmt == 0}   # format0_full: offset 0 is a real glyph (glyph_id_start) only for the range's first code
        has = lambda cp: bool(parsed.gid(cp)) or cp in starts
        stub = e.alloc(4); e.write(stub, b"\x70\x47\x70\x47")           # bx lr (never executed: the hook below decides first)
        def lookup(uc, addr, size, _):
            if has(uc.reg_read(UC_ARM_REG_R2)):
                uc.reg_write(UC_ARM_REG_PC, real)
            else:
                uc.reg_write(UC_ARM_REG_R0, 0); uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        e.uc.hook_add(UC_HOOK_CODE, lookup, begin=stub, end=stub)
        e.w32(font, stub | 1)
    def load_band_font(self):
        """BAND_FONT (the band's own FONT_ROBOTO_22_GBK_en.bin; private, pulled from a band, never committed), loaded with the firmware's loader for use as the
        LVGL fallback (lv_font_t.fallback, +0x18) of the substitutes, or None when the file is not there"""
        if not BAND_FONT.is_file(): return None
        (self.env.fonts / BAND_FONT.name).write_bytes(BAND_FONT.read_bytes())
        ptr = self.e.call(0x2c288010, self.e.put_cstr("P:/nand/system/font/" + BAND_FONT.name), max_insns=200_000_000)
        assert ptr, "Firmware failed to load " + BAND_FONT.name
        self.e.w32(ptr + 0x18, 0)
        return ptr

    # ---- file layer (fopen 0x2c0c575c, fread 0x2c142dcc, fwrite 0x2c142ee0, fclose 0x2c142c24)
    def file_open(self, em):
        path, mode = self.e.cstr(em.arg(0)), self.e.cstr(em.arg(1))
        if mode == "w" and self.writable(path):
            self.nextfile += 1; self.fd[self.nextfile] = Handle(path, writing=True)
            self.written[path] = bytearray(); self.write_opens[path] = self.write_opens.get(path, 0) + 1
            return self.nextfile
        if path not in self.virtual or mode != "r": return 0xfffffffe
        self.nextfile += 1; self.fd[self.nextfile] = Handle(path, self.virtual[path])
        return self.nextfile
    def file_read(self, em):
        h = self.fd[em.arg(0)]
        if h.writing: self.io_errors.append(("read from a handle opened for writing", h.path)); return 0xffffffff
        if h.path in self.fail_read: return 0xffffffff                       # an injected read error (-1)
        chunk = h.data[h.pos:h.pos + em.arg(2)]
        self.e.write(em.arg(1), chunk); h.pos += len(chunk)
        return len(chunk)
    def file_write(self, em):
        h = self.fd.get(em.arg(0))
        if h is None or not h.writing:
            self.io_errors.append(("write to a handle that is closed or not open for writing", h.path if h else None)); return 0xffffffff
        data = bytes(self.e.read(em.arg(1), em.arg(2)))
        self.written[h.path].extend(data); return len(data)
    def file_close(self, em):
        self.fd.pop(em.arg(0), None)                                         # read and write handles alike
        return 0

    # ---- folder model (fs_opendir 0x2c143428, fs_closedir 0x2c143530, mkdir_p 0x2c1435e0; watch/appdata.h). Scripts that model a file tree (capture_fs_probe, capture_space_probe) hook their own.
    def dir_exists(self, path):
        """a folder exists when mkdir_p made it, or when a virtual file lies below it and the script did not mark it absent (self.absent_dirs: "the folder is missing")"""
        if path in self.dirs: return True
        return path not in self.absent_dirs and any(k.startswith(path + "/") for k in self.virtual)
    def fs_opendir(self, em):
        if not self.dir_exists(self.e.cstr(em.arg(0))): return 0xfffffffe              # -2, as the firmware answers a missing path
        self.dir_handles += 1; return self.dir_handles
    def mkdir_p(self, em):
        path = self.e.cstr(em.arg(0)); self.mkdirs.append(path)
        while path:
            self.dirs.add(path); self.absent_dirs.discard(path); path = path.rpartition("/")[0]
        return 0

    # ---- opt-in fakes
    def hook_sensor_hub(self):
        """subscribe / unsubscribe / set-rate of the sensor hub: recorded in subs, unsubs, rates (Level, sensor probe)"""
        e = self.e; self.subs = []; self.unsubs = []; self.rates = []
        e.hook(0x2c0f036c, lambda em: self.subs.append((em.arg(0), em.arg(1))) or 0)
        e.hook(0x2c0f03f0, lambda em: self.unsubs.append((em.arg(0), em.arg(1))) or 0)
        e.hook(0x2c0f04a0, lambda em: self.rates.append((em.arg(0), em.arg(1))) or 0)
    def hook_screen_power(self, record_disabled=True):
        """screen-on request (counted in screen_on) and, with record_disabled, the screen-off disable flag (disabled)"""
        self.screen_on = 0; self.disabled = 0
        if record_disabled: self.e.hook(0x2c224d60, lambda em: setattr(self, "disabled", em.arg(0)) or 0)
        self.e.hook(0x2c224f2c, lambda em: setattr(self, "screen_on", self.screen_on + 1) or 0)
    def hook_notice_transport(self):
        """Phone side of the notification-reply transport (watch/notice.h): the link flag, the band's notice store and the reply sender, at the firmware addresses the toolkit's reply keyboard uses on a watch."""
        self.linked = 0; self.notices = []; self.sent = []; self.fetches = 0; self.lists = 0
        e = self.e
        e.hook(0x2c0e6ef4, lambda em: self.linked)
        e.hook(0x2c0ed1f8, self.fetch_notice)
        e.hook(0x2c0eb840, self.list_notice)
        e.hook(0x2c112f58, lambda em: self.sent.append((em.arg(0), self.e.cstr(em.arg(1), 120)[:em.arg(2)])) or 1)
    def fetch_notice(self, em):
        # (rec, 1, key, index, &count): record `index` of the group with that key (watch/notice.h).
        rec, group, index, count = em.arg(0), em.arg(2), em.arg(3), em.arg(4)
        assert em.arg(1) == 1, em.arg(1)
        self.fetches += 1
        inside = [n for n in self.notices if n[0] == group]
        self.e.write(count, bytes([len(inside)]))
        if index < len(inside):
            self.put_notice(rec, inside[index])
        return 0
    def list_notice(self, em):
        # (rec, 1, 0, 0, ordinal, &groups): head record of the group at list position `ordinal`
        rec, ordinal, count = em.arg(0), em.arg(4), em.arg(5)
        assert (em.arg(1), em.arg(2), em.arg(3)) == (1, 0, 0), (em.arg(1), em.arg(2), em.arg(3))
        self.lists += 1
        keys = list(dict.fromkeys(n[0] for n in self.notices))   # groups in order of first appearance
        self.e.write(count, bytes([len(keys)]))
        if ordinal >= len(keys): return 0
        self.put_notice(rec, next(n for n in self.notices if n[0] == keys[ordinal]))
        return 1
    def put_notice(self, rec, n):
        key, seq, pkg, title, text = n
        self.e.w32(rec + 0x118, key); self.e.w32(rec + 0x124, seq)
        for off, value in ((0x1b8, title), (0x25a, text), (0x524, pkg)):
            self.e.write(rec + off, value.encode() + b"\0")

    # ---- unmapped-access audit
    @property
    def unmapped(self):
        return getattr(self.e, "unmapped_log", [])
    def unexpected_unmapped(self):
        return [ev for ev in self.unmapped if is_unexpected(ev)]
    def format_unexpected(self, limit=5):
        return [(KIND.get(a, a), hex(ad), sz, "pc=" + hex(pc), "lr=" + hex(lr)) for a, ad, sz, pc, lr in self.unexpected_unmapped()[:limit]]
    def audit_control(self):
        """negative control: the allow-list flags an access from app glue (flash alias), from loaded app code in RAM and a fetch called from other code, and accepts the indev read at 0x0c27d7e4
        (and, with --no-startup, the label-draw read at 0x0c284e9a)"""
        return (is_unexpected((19, 0x1234, 4, 0x0c3a1000, 0)) and is_unexpected((19, 0x1234, 4, 0x20601000, 0)) and is_unexpected((21, 0x10, 2, 0x10, 0x2c3a1000))
                and not is_unexpected((19, 0x8, 4, 0x0c27d7e4, 0)) and (_active["startup"] or not is_unexpected((19, 0xffffffff, 4, 0x0c284e9a, 0))))
    def assert_no_unexpected_unmapped(self, label=""):
        assert self.audit_control(), "unmapped-access allow-list control failed"
        bad = self.unexpected_unmapped()
        assert not bad, "%d unexpected accesses to memory the model does not have (of %d): %s" % (len(bad), len(self.unmapped), self.format_unexpected(10))
        print("Unmapped-access audit%s: %d accesses, all from the allow-listed stock LVGL functions" % (" (%s)" % label if label else "", len(self.unmapped)), flush=True)
        return len(self.unmapped)
    def assert_clean(self, label=""):
        """end-of-run check of every harness: the unmapped-access audit and no file-layer misuse (reads/writes on closed or wrong-mode handles)"""
        assert not self.io_errors, self.io_errors[:5]
        assert self.e.heap <= APP_HEAP, "firmware heap overran the app region: %#x" % self.e.heap
        n = self.assert_no_unexpected_unmapped(label)
        print(self.rom.report() if self.rom else "Start-up and ROM models off (--no-startup): RAM zero at start, every ROM call answered 0", flush=True)
        print(self.heap_report(), flush=True); _last["reported"] = True
        return n
