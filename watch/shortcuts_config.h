/* shortcuts_config.h: the one place for the Shortcuts app's configuration file (watch/shortcuts_app.c, docs/shortcuts-app.md). Read by the app and, by regex, by watch/shortcuts_cfg.py;
 * the companion app's BandInstall.encodeShortcutsCfg writes the same bytes.
 *
 * /user/shortcuts.cfg, 16 bytes:
 *     "SCT1" (4) | one byte per grid cell, 2 columns x 4 rows, left to right then top to bottom: slot 0..15 (/user/hub/aNN.f3x) or 0xff = empty (8) | CRC-32 (IEEE, as zlib.crc32) of the 12 bytes before it, little endian (4)
 * A missing, short, long, wrongly signed, wrongly summed or out-of-range file means: all eight cells empty. */
#ifndef SHORTCUTS_CONFIG_H
#define SHORTCUTS_CONFIG_H
#define SC_CFG_PATH "/user/shortcuts.cfg"
#define SC_CFG_MAGIC 0x31544353u                /* "SCT1" little endian */
#define SC_N 8                                  /* cells */
#define SC_CFG_BODY (4 + SC_N)                  /* bytes covered by the CRC */
#define SC_CFG_SIZE (SC_CFG_BODY + 4)           /* 16 */
#define SC_NONE 0xff                            /* empty cell */
#define SC_SLOTS 16                             /* slot bytes are 0..SC_SLOTS-1 */
#endif
