"""emu_rom.py: Python models of the boot-ROM functions the Fit3 main image (R390XXU0AZA3) calls, for the toolkit's emulator (fw_emu.FwEmu).

The main image reaches its boot ROM (addresses below 0x01000000; no ROM dump is available) through 10-byte veneers
`push {r0}; ldr r0, =target; mov ip, r0; pop {r0}; bx ip` (574 in the image, 364 of them to ROM). The toolkit's emulator has no ROM: the
first fetch maps a page of `movs r0, #0; bx lr` and every ROM call "returns 0" (memset and memcpy do nothing, every pool allocation
returns NULL, failed asserts return). install(emu) replaces that by one code hook over the whole low address space:

  * calls to a ROM function listed in ROM (below) run its Python model (AAPCS: r0-r3 arguments, result in r0, return to lr); this includes the
    CMSIS-RTOS2 layer (RTOS below: kernel state, thread id, mutexes, semaphores), modelled single-threaded: RomBlock is raised for a wait that
    could only be ended by another thread (osWaitForever on a held mutex or an empty semaphore);
  * memset/memcpy on memory the model does not have map it like the lazy mapper does and log it in the harness audit (pc = the ROM function);
  * the pool heap (heap_alloc/realloc/free for pools other than 3, malloc, RTOS objects) is a watch/emu_heap.py Heap: working free, copying
    realloc, HeapError on double free / unknown pointer / exhaustion;
  * every other call there returns 0 as before, but is counted per target and caller (RomModel.unknown()), so the ones that matter
    can be found and modelled next;
  * the ROM code pages named by the veneers are mapped up front (zero-filled, the same bytes the lazy mapper would give a data read), so
    a call into ROM is no longer logged as an access to memory the model does not have. A call through a NULL or other wild pointer
    still is (and is counted here as well).

ROM table: address -> (name, model, evidence). Evidence labels: [fact] read from bytes / decompiled call sites, [inference] deduced from
several facts, [guess] unverified. Full table with call-site evidence: watch/emu_startup.md, "ROM functions".

    from emu_rom import install
    rom = install(e)              # after FwEmu construction (and after apply_startup), before the first firmware call
    rom.report()                  # counts per modelled function, top unknown ROM targets"""
import struct
from collections import Counter, defaultdict

from unicorn import UC_HOOK_CODE, UcError
from emu_heap import Heap
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_LR, UC_ARM_REG_PC

FLASH, IMG_MAX = 0x2c080000, 0x400000
ROM_END = 0x01000000                                  # everything below is ROM (or NULL-ish wild pointers)
POOL_BASE, POOL_END = 0x20200000, 0x20400000          # emulator heap of the ROM pools other than 3 (and malloc, RTOS objects); free RAM between .bss end 0x2013a54c and the LVGL heap
LVGL_POOL = 3                                         # firmware lv_mem_alloc/realloc/free (0x2c14a7e4/ec/fe) are `heap_*(3, ...)` [fact]
FW_ALLOC, FW_REALLOC, FW_FREE = 0x2c14a7e4, 0x2c14a7ec, 0x2c14a7fe


class RomPanic(Exception):
    """the firmware called a no-return ROM function (assert/panic, __stack_chk_fail): on the band this halts or resets"""


class RomBlock(Exception):
    """an RTOS call that would block forever in this single-threaded model (wait forever on a mutex this thread holds, an empty semaphore/queue with nobody to give)"""


# CMSIS-RTOS2 status codes (cmsis_os2.h)
OS_OK, OS_ERROR_TIMEOUT, OS_ERROR_RESOURCE, OS_ERROR_PARAMETER = 0, -2, -3, -4
OS_WAIT_FOREVER = 0xffffffff
KERNEL_RUNNING = 2                                    # osKernelRunning (osKernelState_t), = FreeRTOS taskSCHEDULER_RUNNING


# (name, evidence) of every modelled ROM function. Caller counts are Ghidra's, both flash aliases summed.
ROM = {
    0x002c2b6c: ("memset", "[fact] crt0 0x0c099918 clears .bss with (start, 0, end-start) through veneer 0x0c2bd8f8; 3426 call sites, typically (buf, 0, 0x200)"),
    0x002c2980: ("memcpy", "[fact] veneers 0x0c2be678 (912) and 0x0c2bd9e8 (48); call sites (dst, src, n) e.g. (local, &rec, 0x15c). Modelled as memmove (overlap-safe superset) [inference]"),
    0x002d2ee4: ("heap_alloc", "[fact] lv_mem_alloc 0x2c14a7e4 is `mov r1, r0; movs r0, #3; b.w 0x0c2bdc28` -> (pool, size); 663 call sites, most (2, 0x200) with a NULL check"),
    0x002d3128: ("heap_realloc", "[fact] lv_mem_realloc 0x2c14a7ec: (3, p, n) through veneer 0x0c2be288, or heap_alloc(3, n) when p is NULL"),
    0x002d3064: ("heap_free", "[fact] lv_mem_free 0x2c14a7fe: `cbz r0`, then (3, p) through veneer 0x0c2bd578; 495 call sites (pool, p)"),
    0x002d305c: ("malloc", "[inference] veneer 0x0c2be5c8, (size) -> pointer, NULL checked and followed by the panic below (\"NULL != sensor_callback_list[index]\"); pool unknown"),
    0x002c6428: ("__stack_chk_fail", "[fact] veneer 0x0c2bdef8, 3699 call sites, all `if (*__stack_chk_guard != canary) f();` at function exits, marked no-return"),
    0x002c91c8: ("panic", "[fact] veneer 0x0c2be2c8, 770 call sites, 769 marked no-return; args (fmt \"%s %s, %d\\n\", expr, func, line) or (\"LVGL\") from LV_ASSERT_OBJ (0x2c294fxx)"),
    0x002c8b08: ("trace_printf", "[fact] veneer 0x0c2be1b8, 1948 call sites (module/level id, fmt, ...), e.g. (0x17d0, \"[SERVICE_FLASH_IF]FLASH--Parameter error\"); result unused. Returns 0, logs fmt"),
    0x002cca7c: ("timer_get_ticks", "[inference] veneer 0x0c2be038, 258 call sites, no args; `t0 = f(); ... if (0x13f < f() - t0)` timeouts and poll loops with a delay (0x2ccaa8) inside. Modelled as a counter +1 per call so timeouts expire"),
}
# The ROM's CMSIS-RTOS2 layer over FreeRTOS (the image tail names KERNEL=FREERTOS), modelled single-threaded: watch/emu_startup.md, "RTOS primitives". One thread exists (the caller); objects are
# real blocks of the ROM pool heap (unique, non-NULL); take/give track counts; a wait that could only end by another thread raises RomBlock if it waits forever, and otherwise behaves as listed.
RTOS = {
    0x002d386c: ("osKernelGetState", "[fact] veneer 0x0c2be2d8, 12 sites: no args, every site tests `== 2` (osKernelRunning) before an RTOS call. Returns 2"),
    0x002d3a06: ("osThreadGetId", "[inference] veneer 0x0c2be378, 21 sites: no args, result stored as an owner id; 0x0c268e44 compares it with osMutexGetOwner(m). Returns one fixed thread id"),
    0x002d404c: ("osMutexNew", "[fact] veneer 0x0c2be1f8, 11 sites `if (!*p) *p = f(attr)`; 0x0c297ff8 passes an osMutexAttr_t {name, attr_bits, cb_mem, cb_size 0x50 = sizeof StaticSemaphore_t}; NULL -> panic(\"locker 0\")"),
    0x002d40a0: ("osMutexAcquire", "[fact] veneer 0x0c2bdb18, 102 sites (id, timeout): 0xffffffff (osWaitForever) or 8000; paired with osMutexRelease on the same id"),
    0x002d40fc: ("osMutexRelease", "[fact] veneer 0x0c2bd5c8, 133 sites (id), after an osMutexAcquire of the same id"),
    0x002d4150: ("osMutexGetOwner", "[inference] veneer 0x0c2bda98, 1 site 0x0c268e4c: (id) after osThreadGetId, the two results compared"),
    0x002d416c: ("osMutexDelete", "[inference] only through the OS-ops thunk 0x0c0c555a, between the mutex-new and mutex-acquire thunks (0x0c0c5556 / 0x0c0c555e)"),
    0x002d41a8: ("osSemaphoreNew", "[fact] veneer 0x0c2bd588, 14 sites (max, initial, attr): (0xffff, 0, 0), (1, 1, 0)"),
    0x002d4234: ("osSemaphoreAcquire", "[fact] veneer 0x0c2bd648, 20 sites (id, timeout): 0xffffffff or 5000, result tested"),
    0x002d42c4: ("osSemaphoreRelease", "[fact] veneer 0x0c2bd848, 24 sites (id), also the OS-ops thunk 0x0c0c5572"),
    0x002d4344: ("osSemaphoreGetCount", "[inference] veneer 0x0c2bd838, 2 sites (id) -> value"),
}
ROM.update(RTOS)


def find_veneers(read):
    """read(addr, n) over the canonical flash image -> {veneer address: ROM/flash target (Thumb bit cleared)}"""
    img = read(FLASH, IMG_MAX)
    out = {}
    for o in range(0, len(img) - 12, 2):
        h = struct.unpack_from("<5H", img, o)
        if h[0] == 0xb401 and (h[1] & 0xff00) == 0x4800 and h[2] == 0x4684 and h[3] == 0xbc01 and h[4] == 0x4760:
            out[FLASH + o] = struct.unpack_from("<I", img, ((o + 2 + 4) & ~3) + (h[1] & 0xff) * 4)[0] & ~1
    return out


class RomModel:
    def __init__(self, emu, *, panic="raise", trace_keep=200, heap_errors="raise"):
        self.e, self.panic_mode = emu, panic
        self.counts, self.callers = Counter(), defaultdict(Counter)
        self.traces, self.trace_keep, self.panics, self.ticks = [], trace_keep, [], 0
        # one emulator heap for every ROM pool but 3 (pool 3 is LVGL: routed to the harness's lv_mem_* handler); each block is tagged with its pool, and a free through another pool
        # fails like a double free or a free of an unknown pointer (watch/emu_heap.py). The band keeps separate pools; their bases and sizes are set up by the ROM (not known).
        self.pool_heap = Heap("ROM pools", POOL_BASE, POOL_END, write=emu.write, read=emu.read, fill=emu.poison, on_error=heap_errors)
        self.objects, self.anomalies, self.thread = {}, [], None              # RTOS objects: handle -> dict(kind, ...); unusual RTOS uses (kept, reported)
        self.impl = {0x002d386c: self.os_kernel_get_state, 0x002d3a06: self.os_thread_get_id, 0x002d404c: self.os_mutex_new, 0x002d40a0: self.os_mutex_acquire,
                     0x002d40fc: self.os_mutex_release, 0x002d4150: self.os_mutex_get_owner, 0x002d416c: self.os_delete, 0x002d41a8: self.os_semaphore_new,
                     0x002d4234: self.os_semaphore_acquire, 0x002d42c4: self.os_semaphore_release, 0x002d4344: self.os_semaphore_get_count}
        self.impl |= {0x002c2b6c: self.memset, 0x002c2980: self.memmove, 0x002d2ee4: self.heap_alloc, 0x002d3128: self.heap_realloc,
                     0x002d3064: self.heap_free, 0x002d305c: self.malloc, 0x002c6428: self.stack_chk_fail, 0x002c91c8: self.panic,
                     0x002c8b08: self.trace_printf, 0x002cca7c: self.timer_get_ticks}
        assert set(self.impl) == set(ROM)
        img = emu.img
        self.veneers = find_veneers(lambda a, n: img[a - FLASH:a - FLASH + n])
        self.rom_targets = {t for t in self.veneers.values() if t < ROM_END}

    def install(self):
        e = self.e
        for page in sorted({t & ~0xfff for t in self.rom_targets}):
            if page not in e._pages:
                e.uc.mem_map(page, 0x1000); e._pages.add(page)                       # zero-filled, like a lazily mapped data page
        e.uc.hook_add(UC_HOOK_CODE, self._code, begin=0, end=ROM_END - 1)
        e.rom = self
        return self

    # ---- dispatch: every instruction fetched below ROM_END is a function entry (the hook always returns to lr)
    def _code(self, uc, addr, size, _):
        lr = uc.reg_read(UC_ARM_REG_LR)
        self.counts[addr] += 1; self.callers[addr][lr & ~1] += 1
        f = self.impl.get(addr)
        r = f() if f else 0
        if r is not None: uc.reg_write(UC_ARM_REG_R0, r & 0xffffffff)
        uc.reg_write(UC_ARM_REG_PC, lr)

    # ---- models
    def _lazy(self, op, ranges):
        """run op(); if it touches memory the model does not have, map those pages the way fw_emu's lazy mapper does for firmware code (zero pages, logged in mmio_log and, through
        the harness audit, in unmapped_log with this ROM function as pc), then run it again. A Python-side read/write does not reach Unicorn's unmapped hook by itself."""
        try: return op()
        except UcError: pass
        e, uc = self.e, self.e.uc
        mapped = [(b, end) for b, end, _ in uc.mem_regions()]
        pc, lr = uc.reg_read(UC_ARM_REG_PC), uc.reg_read(UC_ARM_REG_LR)
        missing = [(p, w, a, n) for a, n, w in ranges for p in range(a & ~0xfff, a + n, 0x1000) if not any(b <= p <= end for b, end in mapped)]
        if len(missing) > 64: raise RomPanic("%s at pc %#x from %#x: %d unmapped pages (wild pointer or length)" % (ROM[pc & ~1][0], pc, lr & ~1, len(missing)))
        for p, w, a, n in missing:
            if p in e._pages: continue
            uc.mem_map(p, 0x1000); e._pages.add(p)
            e.mmio_log.append((p, "W" if w else "R", pc))
            if not hasattr(e, "unmapped_log"): e.unmapped_log = []
            e.unmapped_log.append((20 if w else 19, max(a, p), n, pc, lr))
        return op()
    def memset(self):
        e = self.e; d, c, n = e.arg(0), e.arg(1) & 0xff, e.arg(2)
        if n: self._lazy(lambda: e.write(d, bytes([c]) * n), [(d, n, True)])
        return d
    def memmove(self):
        e = self.e; d, s, n = e.arg(0), e.arg(1), e.arg(2)
        if n: self._lazy(lambda: e.write(d, e.read(s, n)), [(s, n, False), (d, n, True)])
        return d
    def _fw(self, addr, *regs):
        """run the harness's current handler of a firmware heap wrapper (lv_mem_*) with its own argument registers"""
        e = self.e
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1), regs): e.uc.reg_write(r, v)
        return e.hooks[addr](e)
    def _pool_alloc(self, n, pool=None):
        return self.pool_heap.alloc(n, tag=pool)
    def _pool_free(self, p, pool=None):
        self.pool_heap.free(p, tag=pool)
    def heap_alloc(self):
        pool, n = self.e.arg(0), self.e.arg(1)
        return self._fw(FW_ALLOC, n) if pool == LVGL_POOL else self._pool_alloc(n, pool)
    def heap_realloc(self):
        e = self.e; pool, p, n = e.arg(0), e.arg(1), e.arg(2)
        if pool == LVGL_POOL: return self._fw(FW_REALLOC, p, n)
        return self.pool_heap.realloc(p, n, tag=pool)
    def heap_free(self):
        pool, p = self.e.arg(0), self.e.arg(1)
        if pool == LVGL_POOL: return self._fw(FW_FREE, p)
        self._pool_free(p, pool); return 0
    def malloc(self): return self._pool_alloc(self.e.arg(0))        # untagged: which pool newlib-style malloc uses on the band is not known
    def _noreturn(self, what):
        lr = self.e.reg(UC_ARM_REG_LR) & ~1
        self.panics.append((what, lr))
        if self.panic_mode == "raise": raise RomPanic("%s called from %#x" % (what, lr))
        return 0
    def stack_chk_fail(self): return self._noreturn("__stack_chk_fail")
    def panic(self):
        e = self.e; a0 = e.arg(0)
        try:
            fmt = e.cstr(a0, 120)
            if fmt.count("%s") >= 2: fmt = "%s: %s %s line %d" % (fmt.strip(), e.cstr(e.arg(1), 120), e.cstr(e.arg(2), 80), e.arg(3))
        except Exception: fmt = "%#x" % a0
        return self._noreturn("panic(%s)" % fmt)
    def trace_printf(self):
        if len(self.traces) < self.trace_keep:
            try: self.traces.append((self.e.reg(UC_ARM_REG_LR) & ~1, self.e.arg(0), self.e.cstr(self.e.arg(1), 120)))
            except Exception: pass
        return 0
    def timer_get_ticks(self):
        self.ticks += 1; return self.ticks

    # ---- CMSIS-RTOS2 primitives (RTOS above), single-threaded
    def _anomaly(self, what):
        self.anomalies.append((what, self.e.reg(UC_ARM_REG_LR) & ~1))
    def _new(self, kind, **state):
        h = self._pool_alloc(0x50, "rtos")                                    # a real block: unique, non-NULL, and readable if the firmware peeks
        self.objects[h] = dict(kind=kind, **state); return h
    def _obj(self, h, kind):
        o = self.objects.get(h)
        if o is None or o["kind"] != kind:
            self._anomaly("%s call on %s handle %#x" % (kind, o["kind"] if o else "unknown", h)); return None
        return o
    def _wait(self, what, timeout):
        """a wait that only another thread or an interrupt could end: osErrorResource without timeout, RomBlock forever, else the band's result after the timeout"""
        if timeout == 0: return OS_ERROR_RESOURCE
        if timeout == OS_WAIT_FOREVER: raise RomBlock("%s waits forever (called from %#x)" % (what, self.e.reg(UC_ARM_REG_LR) & ~1))
        self._anomaly("%s timed out (%d ticks)" % (what, timeout)); return OS_ERROR_TIMEOUT
    def os_kernel_get_state(self): return KERNEL_RUNNING
    def os_thread_get_id(self):
        if self.thread is None: self.thread = self._pool_alloc(0x60, "rtos")
        return self.thread
    def os_mutex_new(self):
        attr = self.e.arg(0)
        return self._new("mutex", count=0, recursive=bool(attr and self.e.u32(attr + 4) & 1))   # osMutexRecursive = bit 0 of attr_bits
    def os_mutex_acquire(self):
        m, timeout = self.e.arg(0), self.e.arg(1)
        o = self._obj(m, "mutex")
        if o is None: return OS_ERROR_PARAMETER
        if o["count"] and not o["recursive"]: return self._wait("osMutexAcquire of a mutex this thread holds (not recursive) %#x" % m, timeout)
        o["count"] += 1; return OS_OK
    def os_mutex_release(self):
        o = self._obj(self.e.arg(0), "mutex")
        if o is None: return OS_ERROR_PARAMETER
        if not o["count"]: self._anomaly("osMutexRelease of a free mutex %#x" % self.e.arg(0)); return OS_ERROR_RESOURCE
        o["count"] -= 1; return OS_OK
    def os_mutex_get_owner(self):
        o = self.objects.get(self.e.arg(0))
        return self.os_thread_get_id() if o and o.get("count") else 0
    def os_delete(self):
        h = self.e.arg(0)
        if self.objects.pop(h, None) is None: self._anomaly("delete of unknown handle %#x" % h); return OS_ERROR_PARAMETER
        self._pool_free(h, "rtos"); return OS_OK
    def os_semaphore_new(self):
        mx, initial = self.e.arg(0), self.e.arg(1)
        if not mx or initial > mx: self._anomaly("osSemaphoreNew(%d, %d)" % (mx, initial)); return 0
        return self._new("semaphore", count=initial, max=mx)
    def os_semaphore_acquire(self):
        sem, timeout = self.e.arg(0), self.e.arg(1)
        o = self._obj(sem, "semaphore")
        if o is None: return OS_ERROR_PARAMETER
        if o["count"]: o["count"] -= 1; return OS_OK
        return self._wait("osSemaphoreAcquire of an empty semaphore %#x" % sem, timeout)
    def os_semaphore_release(self):
        o = self._obj(self.e.arg(0), "semaphore")
        if o is None: return OS_ERROR_PARAMETER
        if o["count"] >= o["max"]: return OS_ERROR_RESOURCE
        o["count"] += 1; return OS_OK
    def os_semaphore_get_count(self):
        o = self._obj(self.e.arg(0), "semaphore")
        return o["count"] if o else 0

    # ---- reporting
    def unknown(self):
        """[(target, calls, {caller: n})] of ROM/low addresses without a model, most called first"""
        return sorted(((a, n, dict(self.callers[a])) for a, n in self.counts.items() if a not in self.impl), key=lambda x: -x[1])
    def report(self, top=8):
        known = ", ".join("%s %d" % (ROM[a][0], n) for a, n in self.counts.most_common() if a in self.impl)
        unk = self.unknown()
        lines = ["ROM calls: %d modelled (%s); %d unmodelled to %d targets, answered 0" % (
            sum(n for a, n in self.counts.items() if a in self.impl), known or "-", sum(n for _, n, _ in unk), len(unk))]
        if self.objects or self.anomalies:
            kinds = Counter(o["kind"] for o in self.objects.values())
            lines.append("  RTOS objects live: %s; anomalies %d%s" % (dict(kinds) or "-", len(self.anomalies),
                         (": " + "; ".join("%s from %#x" % a for a in self.anomalies[:3])) if self.anomalies else ""))
        for a, n, c in unk[:top]:
            lines.append("  ROM %#08x x%d from %s" % (a, n, ", ".join("%#x" % x for x, _ in Counter(c).most_common(3))))
        return "\n".join(lines)


def install(emu, **kw):
    return RomModel(emu, **kw).install()
