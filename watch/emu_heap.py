"""emu_heap.py: the one allocator of the firmware emulator's heaps (watch/emu_harness.py, watch/emu_rom.py).

A first-fit allocator over a fixed address range of emulator memory, with an address-ordered free list that coalesces neighbours, so freed
memory is reused the way a real heap reuses it. Pure Python over two callables (write(addr, bytes) and read(addr, n)), so it is tested on
the host without Unicorn (watch/tests/emu_heap_test.py).

  * alloc(n): the lowest free range that fits (first fit), split; the block is filled with `fill` (the poison byte, default 0xA5: a field
    the firmware reads before writing shows up as 0xa5a5a5a5); None = leave memory as it is.
  * free(p): NULL is ignored (C semantics); a pointer that is not a live block raises HeapError ("double free" when it lies in a free range,
    "free of an unknown pointer" otherwise). `free_fill` optionally poisons freed memory (off by default: a real heap leaves the bytes).
  * realloc(p, n): a new block, min(old, new) bytes copied, the old block freed (always moves, so a stale pointer to the old block is not
    silently still right); realloc(NULL, n) = alloc(n).
  * exhaustion raises HeapError with the request and the free-space picture, instead of returning NULL or running into the next region.
  * on_error="log" records errors in .errors and returns (0 for alloc) instead of raising: for stock-firmware baselines that must report
    where they stop rather than die in the allocator.

No block headers: blocks are packed (with `align` rounding), so an overrun of a few bytes lands in the neighbour block, as it would land in
a header on the band. Statistics (stats()): allocations, frees, live blocks and bytes, peak live bytes, high-water address, free ranges and
the largest one."""
import bisect


class HeapError(AssertionError):
    """an allocator misuse or exhaustion (double free, free of an unknown pointer, out of memory); an AssertionError so the harnesses' checks report it"""


class Heap:
    def __init__(self, name, base, end, *, write, read=None, fill=0xA5, free_fill=None, align=8, on_error="raise"):
        assert base % align == 0 and end > base and on_error in ("raise", "log")
        self.name, self.base, self.end, self.align = name, base, end, align
        self.write, self.read, self.fill, self.free_fill, self.on_error = write, read, fill, free_fill, on_error
        self.live = {}                                  # address -> rounded size
        self.tags = {}                                  # address -> tag (pool id, "scratch", ...), only for tagged blocks
        self.starts, self.sizes = [base], [end - base]  # free ranges, address order, never adjacent (coalesced)
        self.allocs = self.frees = self.null_frees = self.reallocs = 0
        self.live_bytes = self.peak_live = 0
        self.top = base                                 # high-water mark: end of the highest block ever handed out
        self.errors = []

    # ---- core
    def _round(self, n):
        return (max(n, 1) + self.align - 1) & -self.align

    def _error(self, msg):
        msg = "%s heap: %s" % (self.name, msg)
        if self.on_error == "raise": raise HeapError(msg)
        self.errors.append(msg)

    def alloc(self, n, *, fill=-1, tag=None):
        size = self._round(n)
        for i, (start, room) in enumerate(zip(self.starts, self.sizes)):
            if room >= size: break
        else:
            self._error("exhausted: %d bytes wanted, %d free in %d ranges, largest %d (range %#x..%#x, %d live blocks)"
                        % (n, sum(self.sizes), len(self.sizes), max(self.sizes, default=0), self.base, self.end, len(self.live)))
            return 0
        if room == size: del self.starts[i], self.sizes[i]
        else: self.starts[i] += size; self.sizes[i] -= size
        self.live[start] = size
        if tag is not None: self.tags[start] = tag
        self.allocs += 1; self.live_bytes += size; self.peak_live = max(self.peak_live, self.live_bytes); self.top = max(self.top, start + size)
        f = self.fill if fill == -1 else fill
        if f is not None: self.write(start, bytes([f]) * max(n, 1))          # the requested bytes (as fw_emu did); the rounding tail keeps what was there
        return start

    def free(self, p, *, tag=None):
        if not p: self.null_frees += 1; return
        size = self.live.pop(p, None)
        if size is None:
            i = bisect.bisect_right(self.starts, p) - 1
            inside = i >= 0 and p < self.starts[i] + self.sizes[i]
            self._error("%s %#x" % ("double free of" if inside else "free of an unknown pointer", p) if self.base <= p < self.end else "free of %#x, outside the heap (%#x..%#x)" % (p, self.base, self.end))
            return
        owner = self.tags.pop(p, None)
        if tag is not None and owner is not None and owner != tag:
            self._error("block %#x allocated with tag %r freed with tag %r" % (p, owner, tag))
        self.frees += 1; self.live_bytes -= size
        if self.free_fill is not None: self.write(p, bytes([self.free_fill]) * size)
        i = bisect.bisect_left(self.starts, p)
        # merge with the following range, then with the preceding one
        if i < len(self.starts) and p + size == self.starts[i]:
            size += self.sizes[i]; del self.starts[i], self.sizes[i]
        if i > 0 and self.starts[i - 1] + self.sizes[i - 1] == p:
            self.sizes[i - 1] += size
        else:
            self.starts.insert(i, p); self.sizes.insert(i, size)

    def realloc(self, p, n, *, tag=None):
        if not p: return self.alloc(n, tag=tag)
        old = self.live.get(p)
        if old is None:
            self._error("realloc of %#x, not a live block" % p); return 0
        q = self.alloc(n, tag=tag if tag is not None else self.tags.get(p))
        if not q: return 0                                          # C semantics: the old block stays valid
        self.reallocs += 1
        if n: self.write(q, self.read(p, min(old, n)))
        self.free(p)
        return q

    # ---- queries
    def size_of(self, p):
        return self.live.get(p)

    def owner(self, a):
        """(block start, size) of the live block that contains address a, or None"""
        for p, n in self.live.items():
            if p <= a < p + n: return p, n
        return None

    def stats(self):
        return dict(allocs=self.allocs, frees=self.frees, null_frees=self.null_frees, reallocs=self.reallocs, live=len(self.live), live_bytes=self.live_bytes,
                    peak_live=self.peak_live, top=self.top, free_ranges=len(self.sizes), largest_free=max(self.sizes, default=0), size=self.end - self.base,
                    errors=len(self.errors))

    def report(self):
        s = self.stats()
        return ("%s heap %#x..%#x (%d KB): %d allocs, %d frees (+%d NULL), %d reallocs; live %d blocks / %d bytes; peak live %d bytes; high-water %#x "
                "(%d KB used); %d free ranges, largest %d bytes%s") % (
            self.name, self.base, self.end, s["size"] // 1024, s["allocs"], s["frees"], s["null_frees"], s["reallocs"], s["live"], s["live_bytes"], s["peak_live"],
            s["top"], (s["top"] - self.base) // 1024, s["free_ranges"], s["largest_free"], "; %d errors logged" % s["errors"] if s["errors"] else "")

    def check(self):
        """internal consistency (tests): free ranges sorted, coalesced, inside the heap, disjoint from live blocks, and everything accounted for"""
        assert all(a + n < b for a, n, b in zip(self.starts, self.sizes, self.starts[1:])), "free ranges overlap or touch"
        assert all(self.base <= a and a + n <= self.end for a, n in zip(self.starts, self.sizes))
        spans = sorted(list(zip(self.starts, self.sizes)) + list(self.live.items()))
        assert all(a + n <= b for (a, n), (b, _) in zip(spans, spans[1:])), "a live block overlaps a free range or another block"
        assert sum(n for _, n in spans) == self.end - self.base, "bytes lost"
        assert self.live_bytes == sum(self.live.values())
