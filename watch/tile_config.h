/* tile_config.h: the one place for the tile hosting configuration (docs/tiles-feasibility.md). Read by the C glue (tile_host.c), by the todo app (the marker) and, by regex, by
 * watch/build_tile_package.py, watch/tiles_cfg.py and watch/capture_tile.py: change a number here and nowhere else.
 *
 * Which installed .f3x slot (0..15) a patched stock tile hosts is NOT baked into the firmware: the glue reads /user/tiles.cfg every time it builds a tile:
 *     "TIL1" (4) | one byte per tile in the fixed order world clock, together, stress, steps, food: slot 0..15, 0xff = none, 0xfe = original (except world clock) | CRC-32 (IEEE, as zlib.crc32) of the 9 bytes before it, little endian (4)
 * 13 bytes exactly. A missing, short, long, wrongly signed, wrongly summed or out-of-range file means: every tile uses its default below. */
#ifndef TILE_CONFIG_H
#define TILE_CONFIG_H
#define TILE_CFG_PATH "/user/tiles.cfg"
#define TILE_CFG_MAGIC 0x314c4954u              /* "TIL1" little endian */
#define TILE_N 5                                /* world clock, together, stress, steps, food */
#define TILE_NONE 0xff                          /* no app assigned */
#define TILE_ORIGINAL 0xfe                      /* stock tile, only indices 1..4 */
/* Disabled until window-specific lifecycle routing is verified. Reordering the
 * selected list while windows overlap can otherwise dispatch leave to the wrong
 * live instance. The capability response must not advertise these bits. */
#ifndef TILE_ORIGINAL_SUPPORTED      /* the experimental package build passes -DTILE_ORIGINAL_SUPPORTED=1 (build_tile_package.py --original-tiles) */
#define TILE_ORIGINAL_SUPPORTED 0
#endif
#define TILE_DEF_WORLD 0                        /* default slot of the World Clock tile: /user/hub/a00.f3x, Home controls (docs/firmware-install-plan.md) */
#define TILE_DEF_TOGETHER 6                     /* default slot of the Together tile: /user/hub/a06.f3x, To-do (hub slot 6 on the band, docs/todo-sync.md) */
#define TILE_DEF_STRESS 0xff
#define TILE_DEF_STEPS 0xff
#define TILE_DEF_FOOD 0xff
#define TILE_HOST_MARK 0x454c4954u              /* "TILE": the glue stores it in the tile screen's user_data (+0x10) before create(); an app may read it to know it is not in the Hub's window (tile_app.h) */
#define TILE_TOP_PAD 20                         /* in a tile an app builds this many px down (tile_app.h, done by the app, not the glue): the carousel's page dots (firmware 0x2c227218, top-mid, y 2..13)
                                                   appear over the top of a tile right after a swipe. 8 px only just cleared them (emulator measurement, docs/tiles-feasibility.md "Page indicator"),
                                                   20 leaves a clear gap. The frame is SCREEN_H - TILE_TOP_PAD = 382 px tall: apps lay out their tile variant to end above that */
#endif
