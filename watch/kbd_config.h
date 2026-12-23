/* kbd_config.h: the one place for the reply keyboard selection (watch/reply_host.c). Read by the C glue and by the host test (watch/tests/reply_test.c); the companion writes the file.
 *
 * Which installed .f3x slot opens from the "Write reply" row of the stock Reply page is NOT baked into the firmware: the glue reads /user/kbd.cfg every time the row is tapped:
 *     "KBD1" (4) | slot 0..15 (1) | 3 zero bytes | the `crc` field of that slot's F3xHeader when it was selected, little endian (4) | CRC-32 (IEEE, as zlib.crc32) of the 12 bytes before it, little endian (4)
 * 16 bytes exactly. A missing, short, long, wrongly signed, wrongly summed or out-of-range file means: no keyboard ("No keyboard selected"), nothing is loaded. When the header CRC no
 * longer matches the slot's current header (the slot was overwritten or emptied after the selection), nothing is loaded either ("Keyboard changed"). The glue reads 17 bytes at most. */
#ifndef KBD_CONFIG_H
#define KBD_CONFIG_H
#define KBD_CFG_PATH "/user/kbd.cfg"
#define KBD_CFG_MAGIC 0x3144424bu               /* "KBD1" little endian */
#define KBD_CFG_SIZE 16
#define KBD_SLOTS 16                            /* /user/hub/a00.f3x .. a15.f3x (F3X_SLOTS) */

static __attribute__((unused)) unsigned kbd_le32(const unsigned char *b) { return b[0] | b[1] << 8 | b[2] << 16 | (unsigned)b[3] << 24; }
/* `b` holds the `n` bytes read from the file and `crc12` the CRC-32 of its first 12 bytes (the caller computes it: the loader has the Hub's crc32_update).
 * Returns the slot 0..15 and the stored header CRC in *hcrc, or -1 when the file is not a valid selection. */
static __attribute__((unused)) int kbd_cfg_parse(const unsigned char *b, unsigned n, unsigned crc12, unsigned *hcrc) {
    if (n != KBD_CFG_SIZE || kbd_le32(b) != KBD_CFG_MAGIC || b[4] >= KBD_SLOTS || (b[5] | b[6] | b[7]) || kbd_le32(b + 12) != crc12) return -1;
    *hcrc = kbd_le32(b + 8);
    return b[4];
}
#endif
