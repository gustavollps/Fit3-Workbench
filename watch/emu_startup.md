# Boot-time RAM initialisation of the main image (R390XXU0AZA3) and `emu_startup.py`

Read-only study of `local/main.bin` (base `0x2c080000`, alias `0x0c080000`); nothing ran on a band. Labels: **[fact]** read from bytes
(address given) or observed in the emulator, **[inference]** deduced from several facts, **[guess]** unverified.

## Start-up path

- **[fact] Image entry stub** at image offset `0x10`: `ldr r0,=0x0c080015; bx r0`. The first 16 bytes are a header, not a vector table
  (`+0x0c` = `0x2c3b6ff8` = end of the `.data` load image). **[inference]** the boot loader jumps to image base + `0x10`.
- **[fact] Reset handler `0x0c080014`**: MSP = `0x20140000`, MSPLIM = `0x2013e000` (ARMv8-M register: the core is an M33-class, not M4;
  the emulator's M4 model does not matter for this code), CONTROL = 0, then `bl 0x0c082668` (RAM vector table), `bl 0x0c0827f4`
  (FPU/CPACR, SCB), `bl 0x0c0827b8` (system init), then an inline `.data` copy loop and `bl 0x0c099900` (newlib crt0 `_mainCRTStartup`).
- **[fact] No `__scatterload` / ARM Compiler region table and no compression.** The toolchain is GCC + newlib (crtstuff `frame_dummy`
  `0x0c0998e4`, `__do_global_dtors_aux` `0x0c0998c0`, `__libc_init_array` `0x0c2ae0e8`). The "table" is the set of linker-symbol literals
  of hand-written word loops, in four places (the BES SDK style: build strings in the image tail say `best1502x`, `KERNEL=FREERTOS`).
- **[fact] System init `0x0c0827b8`** calls hardware setup (`0x0c08110c`, `0x0c081138`, `0x0c08113c`, `0x0c081070`), and in between:
  `0x0c0826b0` (RAM text copy + zero), `0x0c0826f4` (fast data copy, empty copy, zero), a ROM veneer `0x0c082ab8` -> ROM `0x002c7f80`
  (unknown), and tail-calls `0x0c08275c` (PSRAM copy (empty) and zero). `r9` is loaded with `0x2c082b98` before.
- **[fact] crt0 `0x0c099900`**: SP, `memset(__bss_start=0x200fe2dc, 0, 0x2013a54c-0x200fe2dc)` through the veneer `0x0c2bd8f8`
  -> **ROM `0x002c2b6c`**, `hardware_init_hook` = 0 (skipped), `software_init_hook` = **`0x002d3325` (ROM, called)**, `atexit(0x0c2adcd1)`,
  `__libc_init_array`, `main` = `0x0c099974`, `exit`.

## Regions (in execution order; `python3 -I watch/emu_startup.py [main.bin]`)

| kind | src (flash) | dst | end | size | found at | note |
|---|---|---|---|---|---|---|
| vectors | `0x2c082b58` | `0x200c0000` | `0x200c016c` | `0x16c` | `0x0c082668` | 16 words from the table, 75 default handler `0x0c08265d`; VTOR = `0x200c0000` |
| copy | `0x2c082b98` | `0x200c2980` | `0x200cee20` | `0xc4a0` | `0x0c0826b6` | **RAM-resident code** (Ghidra's function list starts at `0x0c0998c0`, i.e. this range was never analysed at its run address) |
| zero | | `0x200cee20` | `0x200cfd10` | `0xef0` | `0x0c0826ca` | |
| copy | `0x2c08f038` | `0x200cfd20` | `0x200da540` | `0xa820` | `0x0c0826fa` | second RAM section (code or data, not classified) |
| copy | `0x2c099858` | `0x20020000` | | 0 | `0x0c082706` | empty: end literal `0x2c096af8` < start, loop does not run |
| zero | | `0x200da540` | `0x200e7680` | `0xd140` | `0x0c08271a` | |
| copy | `0x2c0998c0` | `0x3c000000` | | 0 | `0x0c082762` | empty (PSRAM section) |
| zero | | `0x3c000000` | `0x3cf23820` | `0xf23820` | `0x0c082776` | PSRAM, outside emulator RAM: not written (lazy zero pages are equivalent) |
| zero | | `0x38f23820` | `0x38ffb840` | `0xd8020` | `0x0c082780` | PSRAM (other alias), not written |
| copy | `0x2c3a03a4` | `0x200e7688` | `0x200fe2dc` | `0x16c54` | `0x0c08003c` | **`.data`** (reset handler's inline loop); load end = header `+0x0c` |
| zero | | `0x200fe2dc` | `0x2013a54c` | `0x3c270` | `0x0c099918` | **`.bss`** (crt0, ROM memset) |

`__init_array` `0x2c38e108..0x2c38e114`: `0x0c2b7565` (an atexit-style registration), `0x0c0998e5` (frame_dummy), `0x0c2a9e81`
(allocates a 0x9e0 buffer with newlib malloc `0x0c2ae4bc`). **Not run** by `apply_startup` [inference: none of them initialises data the
UI uses; the third would need newlib's own heap, which the emulator does not model].

## `apply_startup(emu)` (watch/emu_startup.py)

Parses the regions from the image (entry stub -> reset handler -> its callees two levels deep; crt0 separately), so another build of the
same toolchain layout yields its own table; it raises `StartupError` if the entry stub is not found. Copies read from the emulator's
**flash** (patches already written are copied, like the band does), writes only inside `0x20000000..0x20800000`, flushes Unicorn's
translation cache (code is copied into RAM) and stores the parse in `emu.startup`. Pure Python, no firmware code runs, so nothing is
added to `mmio_log` / `unmapped_fetch` / `calls`.

## Verification

Docker `fit3-home-control-watch-emulator:local` (unicorn 2.1.4, toolkit `/opt/fit3-toolkit`), `local/main.bin`, script kept outside the
repo (FwEmu.__init__ wrapped to call `apply_startup`, then the toolkit's `Probe` setup: lv_init, display). All **[fact]**:

- `local/main.bin` == MAIN component of `stock-aza3.bin` (fwx).
- Tile descriptor block `0x2c3b30d0..0x2c3b331c` == RAM `0x200fa3b4` (588 bytes); window records `0x2c3b4200` -> `0x200fb4e4` equal.
- lv_txt slots after start-up: `0x200fd858` = `0x0c289b41`, `0x200fd85c` = `0x0c289da5`, `0x200fd864` = `0x0c289ca9` (flash, Thumb).
  The **real** functions work: next on `"hé€x"` gives `68 e9 20ac 78`, get_length 4, prev from 7 gives `0x78`, i = 6. So
  `seed_text_functions` is no longer needed (it can stay; it just overrides the slots with Python).
- RAM vector table `0x200c0000` = `0x20140000, 0x0c08265d, ..`; RAM text `0x200c2980` non-zero.
- Stock tile `create(screen)` (descriptor index, 1.5 M instruction budget):

| index | create | no start-up | with `apply_startup` |
|---|---|---|---|
| 1 battery | `0x0c1e8691` | jump to 0 (lr `0x0c0cb5b3`) | timeout, spinning in `0x0c0cb59a` |
| 6 daily activity | `0x0c1fa9f1` | jump to 0 (lr `0x0c0cb5b3`) | timeout, same loop |
| 10 music | `0x0c1d5955` | jump to 0 (lr `0x0c140ea5`) | **returns** 1 (ROM calls `0x2c8b08`, `0x2d386c` answered 0) |
| 12 sleep | `0x0c1ae501` | jump to 0 (lr `0x0c0cb5b3`) | timeout, same loop |
| 20 world clock | `0x0c1ecbad` | jump to 0 (lr `0x0c140a21`) | **returns** an object; one PSRAM read `0x3c000000` from `0x0c142cfa` |

  The old jump to 0 at lr `0x0c0cb5b3` is `blx r3` through the OS-ops table at `0x200f7320` (`.data`, entry `+0x3c` = `0x0c0c5547`).
  With start-up that pointer is real; the wrapper ends in the ROM mutex create `0x2d404c`, which returns NULL in the emulator.
  **Correction (step 2, [fact]):** `0x0c0cb59a` is not a retry loop: it calls the ROM `panic("locker 0")` (`0x2c91c8`, no-return), which the
  old emulator answered with "return 0", so execution ran on past the assert. With the ROM models the panic raises `RomPanic` (see below).

## Findings beyond the brief

- **[fact] The loader's "free flash" is inside the `.data` load image.** `FREE_START..FREE_END` = `0x2c3a0524..0x2c3af920` (toolkit
  `build_package.py`, our `build_tile_package.py`) lies within `0x2c3a03a4..0x2c3b6ff8`, so at every boot the loader and icon bytes are
  copied to RAM `0x200e7808..0x200f6c04`. In stock that range is zero-initialised `.data` (62,462 zero bytes). **[inference]** literal
  words in `.text` point into it (e.g. `0x200ef240` from 4 functions, `0x200f4770` from 2, `0x200ebd38`, `0x200eeb00`), so real variables
  start with loader bytes instead of 0 on a patched band. The band runs, so the affected variables are either written before read or
  harmless so far; this is a latent risk, worth a targeted check of those readers. The old emulator hid it (RAM all zero).
- **[fact] `memset` is a ROM function** (`0x0c2bd8f8` veneer -> ROM `0x002c2b6c`, 619 callers per `functions.csv`; crt0 calls it with
  `(start, 0, len)`). 364 of 574 veneers of the form `push {r0}; ldr r0,=x; mov ip,r0; pop {r0}; bx ip` go to ROM (`< 0x01000000`).
  The emulator answers every ROM call with "return 0", so **every firmware `memset` is a no-op** in the emulator. Fetches at
  `0x2cca7c`, `0x2c2b6c`, `0x2d2ee4` are ROM calls (`0x2c2b6c` = memset, `0x2d2ee4` via
  `0x0c2bdc28` (callers pass `(2, size)`, [guess] a pool allocator), `0x2cca7c` via `0x0c2be038`/`0x0c0829c8` [unknown]), not
  "function pointers the model leaves 0".

## Wiring and ROM functions (fidelity step 2, 2026-12-01)

`Harness.run_startup(e)` (watch/emu_harness.py) now runs, by default, `apply_startup(e)` and then `emu_rom.install(e)` (watch/emu_rom.py), right
after FwEmu construction and before lv_init. `--no-startup` (every harness; `Harness(startup=False)`) reproduces the old emulator exactly (RAM
zero, every ROM call "return 0" through the lazy mapper, the old allow-lists); (capture.py's raw-Hub child process, which it was forwarded to, is gone since fidelity step 4).

`emu_rom` finds the 574 veneers (`push {r0}; ldr r0, =x; mov ip, r0; pop {r0}; bx ip`) in the image, maps the ROM code pages they name
(zero-filled, i.e. what the lazy mapper gives a data read) and puts one code hook over `0x0..0x00ffffff`: a call to a modelled address
runs Python (AAPCS: r0-r3, result in r0, `pc = lr`), any other call there returns 0 **and is counted** per target and caller
(`RomModel.unknown()`, `report()`; every harness prints the summary after its audit). No-return functions raise `RomPanic` (`panic="raise"`;
`panic="return"` restores the old behaviour for one emulator). Caller counts below are Ghidra's, both flash aliases summed.

| ROM | via veneer | callers | model | evidence |
|---|---|---|---|---|
| `0x2c2b6c` | `0x0c2bd8f8` | 3426 | `memset(d, c, n)` -> d | **[fact]** crt0 clears `.bss` with `(start, 0, end-start)`; sites `(buf, 0, 0x200)` |
| `0x2c2980` | `0x0c2be678`, `0x0c2bd9e8` | 912 + 48 | `memcpy(d, s, n)` -> d, done as memmove | **[fact]** sites `(dst, src, n)`, e.g. `(local, &rec, 0x15c)`; overlap-safe is **[inference]** a superset |
| `0x2d2ee4` | `0x0c2bdc28` | 663 | `heap_alloc(pool, size)` | **[fact]** lv_mem_alloc `0x2c14a7e4` = `mov r1,r0; movs r0,#3; b.w veneer`; most sites `(2, 0x200)` + NULL check |
| `0x2d3128` | `0x0c2be288` | (lv_mem_realloc) | `heap_realloc(pool, p, n)` | **[fact]** lv_mem_realloc `0x2c14a7ec` passes `(3, p, n)` |
| `0x2d3064` | `0x0c2bd578` | 495 | `heap_free(pool, p)` | **[fact]** lv_mem_free `0x2c14a7fe` passes `(3, p)` after `cbz` |
| `0x2d305c` | `0x0c2be5c8` | 9 | `malloc(size)` | **[inference]** `(size)` -> pointer, NULL-checked, then the panic below ("NULL != sensor_callback_list[index]") |
| `0x2c6428` | `0x0c2bdef8` | 3699 | `__stack_chk_fail` -> RomPanic | **[fact]** every site is `if (*guard != canary) f();` at a function exit, marked no-return |
| `0x2c91c8` | `0x0c2be2c8` | 1036 | `panic(fmt, ...)` -> RomPanic | **[fact]** 769 of 770 decompiled sites no-return; args `("%s %s, %d\n", expr, func, line)` or `("LVGL")` from LV_ASSERT_OBJ |
| `0x2c8b08` | `0x0c2be1b8` | 1948 | `trace_printf(id, fmt, ...)` -> 0, fmt logged | **[fact]** `(0x17d0, "[SERVICE_FLASH_IF]FLASH--Parameter error\r\n")`; result unused |
| `0x2cca7c` | `0x0c2be038` | 258 | tick counter, +1 per call | **[inference]** no args; `t0 = f(); .. if (0x13f < f() - t0)` timeouts, poll loops with a delay call inside |

Pool 3 (LVGL) is delegated to the harness's current lv_mem_* handler (since fidelity step 4 the LVGL `Heap` of `watch/emu_heap.py`), so both
paths share one heap. Other pools (2 = most firmware buffers) and `malloc` get a `Heap` at `0x20200000..0x20400000` (free RAM between
`.bss` end `0x2013a54c` and the LVGL heap `0x20400000`): first fit with coalescing free, blocks tagged with their pool, filled with the
poison byte; misuse raises `HeapError` in `watch/emu_heap.py`.

Identified but **not modelled** (answered 0, counted): the mutex functions `0x2d404c` / `0x2d40a0` / `0x2d40fc` (modelled in step 3, see
"RTOS primitives" below); `0x2c6be4` / `0x2c6b10` register write `(id)` / read `(id, &out)` of a peripheral **[inference]**; `0x2ccaa8`,
`0x2cca94`, `0x2d3cc0` delays `(100)`, `(0x10)`, `(500)` **[inference]**. The ROM 0x2c2c..0x2c3c area (1-13 callers each, `(dev, value)`)
looks like HAL register setters, not libc **[inference]**: strlen/strcmp/etc. are not ROM calls in this image (newlib in flash).

### Results (Docker, all 7 harnesses, pre-startup baseline + step 2)

- Unmapped accesses per harness: level 208 -> 1, probe 149 -> 1, sets 201 -> 1, todo 598 -> 1. The one left is the indev `READ 0x8`
  (`0x2c27d7a4`). **The font-cache poison read and every label-draw read derived from it are gone** (the cache field is now written by
  firmware code that ran as a no-op memset/memcpy before [inference]); the ROM fetches are modelled. Allow-lists cut to `BENIGN_PC =
  {0x2c27d7a4}`, `BENIGN_FETCH_FROM = {}`; the old ones stay as `*_NO_STARTUP`.
- ROM calls in a run: e.g. level 5751 modelled (memset 3464, heap_alloc/free 1142 each, tick 3), **0 unmodelled**; probe, sets, todo also 0.
- Screenshots: every app screen of level, probe, sets is byte-identical. **Changed and better**: all Hub screens (card backgrounds now drawn:
  rounded in the raw Hub lists, square under capture.py's workaround) and all To-do screens (list icons drawn instead of noise, rounded item
  card and checkbox circles drawn instead of the striped "rounded-card corruption"). Nothing got worse that I could see.
- capture.py, capture_mapprobe.py, capture_tile.py fail at the same stale checks as in the pre-startup baseline, after the same steps (tile: same 12 checks).
- `--no-startup`: all 7 runs reproduce the pre-startup baseline (same pass/fail lines and audit counts, byte-identical screenshots); two start-up runs are byte-identical to each other.
- Stock tile `create(screen)` (scratch check, 1.5 M instructions): with start-up + ROM, Battery, Daily activity, Sleep stop in
  `panic("locker 0")` and Music in `panic("_g_mutex_id 0")` (mutex create returns NULL); World clock returns its object. Without: all five
  jump to 0. Modelling the mutex primitives is step 3.

## RTOS primitives (fidelity step 3, 2026-12-01)

**[fact]** The ROM range `0x2d386c..0x2d4c10` is a CMSIS-RTOS2 API (argument shapes below match `cmsis_os2.h` exactly; the image tail names
`KERNEL=FREERTOS`, and the FreeRTOS list code with its `0x5a5a5a5a` integrity bytes is in flash: vListInitialise `0x0c0c6344`, vListInitialiseItem
`0x0c0c6362`, vListInsertEnd `0x0c0c6370`, which raises `panic("LIST")`). Flash code reaches it through the veneers and through the **OS-ops
table** `0x200f7320` (`.data`; entries `+0x00..+0x6c` are flash thunks at `0x0c0c550c..`, mostly a single `b.w veneer`). Call sites read with capstone (scratch script, both
veneer and thunk callers). Models in `watch/emu_rom.py` `RTOS`, single-threaded: one thread (the caller); every object is a real 0x50-byte block
of the ROM pool heap (unique, non-NULL); a wait that only another thread could end returns `osErrorResource` (timeout 0), raises `RomBlock`
(`osWaitForever`) or returns `osErrorTimeout` (finite timeout, what the band would return; logged as an anomaly). Wrong/unknown handles return
`osErrorParameter` and are logged (`RomModel.anomalies`, printed in `report()`).

| ROM | veneer | OS-ops | sites | model | evidence |
|---|---|---|---|---|---|
| `0x2d386c` | `0x0c2be2d8` | | 12 | osKernelGetState -> 2 (running) | **[fact]** no args; every site tests `== 2` before an RTOS call (FS lock `0x0c142a50`, else logs) |
| `0x2d3a06` | `0x0c2be378` | `+0x68` | 21 | osThreadGetId -> one fixed id | **[inference]** no args; `0x0c268e44` compares it with osMutexGetOwner |
| `0x2d404c` | `0x0c2be1f8` | `+0x3c` | 11 | osMutexNew(attr) -> handle; `attr_bits` bit 0 = recursive | **[fact]** `if (!*p) *p = f(attr)`; `0x0c297ff8` builds `{name, attr_bits, cb_mem, cb_size 0x50}`; NULL -> `panic("locker 0")` |
| `0x2d40a0` | `0x0c2bdb18` | `+0x44` | 102 | osMutexAcquire(m, timeout) -> 0, count+1 | **[fact]** `(m, 0xffffffff)` or `(m, 8000)`, released after |
| `0x2d40fc` | `0x0c2bd5c8` | `+0x48` | 133 | osMutexRelease(m) -> 0, count-1 (`osErrorResource` + anomaly when free) | **[fact]** `(m)` after an acquire of the same id |
| `0x2d4150` | `0x0c2bda98` | | 1 | osMutexGetOwner(m) -> thread id if held, else 0 | **[inference]** `0x0c268e4c`, right after osThreadGetId, results compared |
| `0x2d416c` | (none) | `+0x40` | 0 | osMutexDelete(h) -> 0, block freed | **[inference]** only the thunk between mutex-new and mutex-acquire |
| `0x2d41a8` | `0x0c2bd588` | | 14 | osSemaphoreNew(max, initial, attr) | **[fact]** `(0xffff, 0, 0)`, `(1, 1, 0)` |
| `0x2d4234` | `0x0c2bd648` | | 20 | osSemaphoreAcquire(s, timeout): count-1, or wait rule above | **[fact]** `(s, 0xffffffff)`, `(s, 5000)`, result tested |
| `0x2d42c4` | `0x0c2bd848` | `+0x58` | 24 | osSemaphoreRelease(s): count+1 up to max | **[fact]** `(s)` |
| `0x2d4344` | `0x0c2bd838` | | 2 | osSemaphoreGetCount(s) | **[inference]** `(s)` -> value |

Identified, **not modelled** (no stock tile reached them; answered 0 and counted as before): `0x2d3cc0` osDelay `(0x32)`, `(0x9c4)`, OS-ops `+0x00`
**[fact]**; `0x2d3cf0` osTimerNew `(func, type, arg, &attr)` **[fact]**; `0x2d3d94` osTimerStart `(t, 3000)`, `+0x30`; `0x2d3e24` osTimerStop `(t)`,
`+0x34`; `0x2d3ec0` osTimerIsRunning `+0x38` **[inference]**; `0x2d3af4` osThreadFlagsSet `(thread, 1)`, `(.., 0x400000)` **[inference]**;
`0x2d43a0` osMemoryPoolNew `(count, size, attr)` e.g. `(0x1e, 0x4b8, 0)`, `0x2d44c8` osMemoryPoolAlloc `(mp, timeout)` -> block, `0x2d4518`
osMemoryPoolFree `(mp, block)` **[inference]**: the pool and the message queue of one object sit at `+0x18` / `+0xc`; `0x2d462c`
osMessageQueuePut `(mq, &msg, prio 0, timeout)` `+0x60`, `0x2d46c8` osMessageQueueGet `(mq, &msg, NULL, timeout)` `+0x64` **[fact]**;
`0x2d38c4` (`+0x04`, no args, result stored: osKernelGetTickCount or osKernelLock **[guess]**). Other OS-ops entries: `+0x08`/`+0x0c` heap_alloc,
`+0x10` heap_free, `+0x14`/`+0x18` flash stubs `movs r0, #1; bx lr` ("RTOS present"), `+0x4c`/`+0x50`/`+0x54`/`+0x5c` to ROM `0x2d490c`,
`0x2d4368`, `0x2d491a`, `0x2d4a1a` (unknown). `0x2cb464` (1 call from `0x0c0c5e4c`) and `0x2d4904` (Blood oxygen) are still unknown.

Also changed: ROM memset/memcpy on memory the model does not have (Python writes never reach Unicorn's unmapped hook, so they faulted the
harness) now map the pages like the lazy mapper and log them in the audit with the ROM function as pc (Steps, Blood oxygen, Battery read PSRAM
`0x3ce7....` through memcpy from `0x0c0cb8d7` **[fact]**; PSRAM is zero after start-up, so a zero page is the right content).

### Stock tiles (`watch/capture_stock_tiles.py`, unmodified stock image)

New harness: for each tile id 0..0x14 a fresh emulator, start-up + ROM models, the firmware's **message-bus init `0x2c0cb5f8`** (for each topic:
osMutexNew + vListInitialise of its subscriber list; called once by the GUI thread's start-up at `0x2c14c21e` **[fact]**; `--no-bus-init` skips
it), the tile selected in the tile state, the window manager's create / enter / post-enter replayed through window `0x52` (as capture_tile.py),
then render with a bounded budget. It prints one OUTCOME line per tile, the ROM report and the unmapped accesses; `--trace N` prints the last
basic blocks of a stopped tile.

Results (Docker, `build/step3/stock/`, `build/step3/stock.log`), all **[fact]** unless marked. No tile stops at an RTOS primitive any more; 0
RomBlock, 0 RTOS anomalies except Blood oxygen's two acquires/releases of a NULL mutex (`0x0c0bf13a`, `0x0c0bf440`: a lock created elsewhere at boot).

| outcome | tiles | where it stops / what renders |
|---|---|---|
| created and rendered | Sleep 0x2, Cycle tracking 0x7, Blood oxygen 0xf, World Clock 0x12, Battery 0x14 | see below |
| `panic("kv_config_readMutex")` (`0x0c0ea3d8`) | Daily activity 0x0, Multi-workouts 0x1, Weather 0x3, Today's events 0x4, Heart rate 0x6, Alarm 0x8, Monthly calendar 0x9, Food 0xa, Health summary 0xb, Steps 0xc, Water 0xe, Stress 0x10, Weather Forecast 0x11, Timer 0x13 | **new gap: the KV config store is not initialised.** kv_config_read `0x0c0ea3c8(id, buf, size, index)` takes its lock (now works: OS-ops `+0x3c/+0x44`), then finds record `0x20108a90 + id` (`.bss`) with size 0 and no loader, and panics. The records are filled at boot by `0x0c0e9f18` (copies the flash record table `0x2c2d3d28`, called from `0x0c0ea26e`/`0x0c0ea2e8`), with files like `/nand/user/sport_screen.bin` behind them |
| fault in the toolkit's Python lv_txt `prev` (`0x20000740`) | Media Controller 0x5 | label text pointer `0x60d50c88` is wild (unmapped READ from `0x0c28d820`); source not traced **[unknown]**; also 6 osSemaphoreRelease on the NULL FS lock (`0x0c142a74`, logged by the firmware, harmless) |
| created, render does not finish | Together 0xd | lv_timer_handler does not return in 300 M instructions (pc `0x0c28aa2a`); with the bump heap it first ran the LVGL heap into the app heap, i.e. something allocates on every round **[inference]** |

Without the bus init, Daily activity, Sleep, Cycle tracking, Blood oxygen, Stress and Battery stop in `panic("LIST")`: vListInsertEnd `0x0c0c6370`
on a topic's subscriber list that only the bus init sets up (subscribe `0x0c0cb698`; topic record `0x0c0cb524(topic)`, 0x2c bytes, mutex `+8`,
list `+0xc`).

What the five rendered tiles show (screenshots looked at): **layout plausible, content wrong.** Every screen is white (the band's tiles are
black: the theme / screen style the GUI start-up applies is not set **[inference]**). Every text is "Invalid": the text lookup `0x0c2138cc(id)`
returns the string at `0x2c30cc58` when the id is beyond the loaded language table, i.e. the language pack is not loaded **[fact]**. Sleep: one
grey "Invalid" label; Cycle tracking and World Clock: blank (two "Invalid" labels exist; white text on white **[inference]**); Blood oxygen: a dark-grey pill button at the bottom with
"Invalid"; Battery: six grey ring outlines in a 2 x 3 grid, no icons or values (no device data). These are the first stock-tile baselines; they
are not yet faithful pictures of the band.

## Open questions

- [unknown] What ROM `software_init_hook` `0x002d3325` (crt0) and ROM `0x002c7f80` (system init) do; either could initialise more RAM
  (e.g. a ROM `.data`/`.bss` for ROM libc state). No ROM dump is available.
- [unknown] Whether `0x200cfd20..0x200da540` is code or data (it does not matter for the copy).
- [guess] RAM below `0x200c0000` (except stacks/heaps set up later by FreeRTOS/main) is not touched by the start-up.
