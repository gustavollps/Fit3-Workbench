#!/usr/bin/env python3
"""Host tests of watch/emu_heap.py (the emulator's heap allocator) over a bytearray; no Unicorn needed: python3 -I watch/tests/emu_heap_test.py"""
import random
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from emu_heap import Heap, HeapError

BASE, SIZE = 0x20400000, 0x1000
n = 0
def check(cond, what):
    global n
    if not cond: sys.exit("FAIL: " + what)
    n += 1; print("  ok  ", what)
def heap(**kw):
    mem = bytearray(SIZE)
    def write(a, b): assert BASE <= a and a + len(b) <= BASE + SIZE, hex(a); mem[a - BASE:a - BASE + len(b)] = b
    def read(a, k): return bytes(mem[a - BASE:a - BASE + k])
    h = Heap("test", BASE, BASE + SIZE, write=write, read=read, **kw); h.mem = mem
    return h
def raises(fn, text):
    try: fn()
    except HeapError as ex: return text in str(ex)
    return False

h = heap()
a = h.alloc(10); b = h.alloc(1); c = h.alloc(0)
check((a, b, c) == (BASE, BASE + 16, BASE + 24), "first allocations are packed in address order, 8-byte rounded (also 0 bytes)")
check(h.mem[0:10] == b"\xa5" * 10, "a new block is filled with the poison byte")
h.free(b); d = h.alloc(8)
check(d == b, "a freed block is reused (first fit)")
h.free(a); h.free(d); h.check()
check(h.starts[0] == BASE and h.sizes[0] == 24, "neighbouring free blocks coalesce (a+b into one 24-byte range)")
h.free(c); h.check()
check(h.starts == [BASE] and h.sizes == [SIZE] and not h.live, "after freeing everything the heap is one free range again")
check(raises(lambda: h.free(a), "double free"), "double free raises")
check(raises(lambda: h.free(BASE + 0x2000), "outside the heap"), "free of a pointer outside the heap raises")
x = h.alloc(32); h.alloc(16)
check(raises(lambda: h.free(x + 8), "unknown pointer"), "free of a pointer inside a live block (not its start) raises")
h.free(0); check(h.null_frees == 1, "free(NULL) is a counted no-op")
check(raises(lambda: h.alloc(SIZE), "exhausted"), "exhaustion raises with the free-space picture")

h = heap(); p = h.alloc(8); h.write(p, b"ABCDEFGH"); q = h.realloc(p, 24)
check(q != p and h.mem[q - BASE:q - BASE + 8] == b"ABCDEFGH" and h.mem[q - BASE + 8:q - BASE + 24] == b"\xa5" * 16, "realloc grows by copying; the new tail is poison")
check(p not in h.live and q in h.live, "realloc frees the old block")
r = h.realloc(q, 4); check(h.mem[r - BASE:r - BASE + 4] == b"ABCD", "realloc shrinks by copying the first n bytes")
check(h.realloc(0, 5) in h.live, "realloc(NULL, n) allocates")
z = h.alloc(8); h.free(z); check(raises(lambda: h.realloc(z, 8), "not a live block"), "realloc of a freed block raises")

h = heap(fill=0x00, free_fill=0xdd); p = h.alloc(16)
check(h.mem[0:16] == bytes(16), "poison byte configurable (0x00)")
h.free(p); check(h.mem[0:16] == b"\xdd" * 16, "optional fill on free")
h = heap(fill=None); h.mem[0:4] = b"WXYZ"; p = h.alloc(4); check(h.mem[0:4] == b"WXYZ", "fill=None leaves memory as it is")

h = heap(on_error="log"); p = h.alloc(8); h.free(p); h.free(p)
check(len(h.errors) == 1 and "double free" in h.errors[0] and h.alloc(SIZE * 2) == 0 and len(h.errors) == 2, "on_error='log' records misuse and returns NULL on exhaustion")

h = heap(); p = h.alloc(8, tag=2)
check(raises(lambda: h.free(p, tag=4), "tag"), "a block freed with another pool tag raises")

rng = random.Random(1); h = heap(); live = {}
for step in range(4000):
    if live and rng.random() < 0.5:
        p = rng.choice(list(live)); assert h.mem[p - BASE:p - BASE + 1] == bytes([live.pop(p)]); h.free(p)
    else:
        try: p = h.alloc(rng.randint(0, 200))
        except HeapError: continue
        tagbyte = rng.randint(1, 255); h.write(p, bytes([tagbyte])); live[p] = tagbyte
    if step % 50 == 0: h.check()
h.check()
check(h.stats()["live"] == len(live) and h.peak_live >= h.live_bytes, "random alloc/free: no overlap, no lost bytes, contents of live blocks intact (4000 steps)")
for p in list(live): h.free(p)
check(h.starts == [BASE] and h.sizes == [SIZE], "random run ends coalesced into one range")
print("emu_heap_test: %d checks passed" % n)
