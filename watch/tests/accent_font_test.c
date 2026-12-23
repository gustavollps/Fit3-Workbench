/* Host test of the accent fonts (watch/accent_font.h, docs/kbd-font.md): every pt-BR accent maps to a drawn glyph, no ASCII character maps at all (so LVGL goes to the fallback),
 * and accent_font_attach() sets the fallback and the merged line metrics. The host has 8-byte pointers, so the firmware-layout types of the generated headers are replaced here
 * (same field order, F3_FONT_TYPES defined first); the 32-byte layout itself is asserted when an app includes the headers for the band. */
#include <stdio.h>
#include <string.h>
typedef unsigned int u32; typedef unsigned short u16; typedef unsigned char u8; typedef int i32;
#define H static __attribute__((unused))
#define F3_FONT_TYPES
typedef struct { u32 bitmap_index, adv_w; u16 box_w, box_h; short ofs_x, ofs_y; } lv_font_fmt_txt_glyph_dsc_t;
typedef struct { u32 range_start; u16 range_length, glyph_id_start; const u16 *unicode_list; const void *glyph_id_ofs_list; u16 list_length; u8 type, pad; } lv_font_fmt_txt_cmap_t;
typedef struct { const u8 *glyph_bitmap; const lv_font_fmt_txt_glyph_dsc_t *glyph_dsc; const lv_font_fmt_txt_cmap_t *cmaps; const void *kern_dsc; u16 kern_scale, flags; void *cache; } lv_font_fmt_txt_dsc_t;
typedef struct { u32 get_glyph_dsc, get_glyph_bitmap; i32 line_height, base_line; u8 subpx; signed char underline_position; u8 underline_thickness, pad; const void *dsc, *fallback, *user_data; } lv_font_t;
#include "../accent_font.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* glyph id of `cp` as the firmware's cmap types 2 (FORMAT0_TINY) and 3 (SPARSE_TINY) resolve it (mkfont.py docstring), 0 = not in the font */
static unsigned gid(const lv_font_t *f, unsigned cp) {
    const lv_font_fmt_txt_dsc_t *d = (const lv_font_fmt_txt_dsc_t *)f->dsc; unsigned n = d->flags & 0x1ff, i, k;
    for (i = 0; i < n; i++) {
        const lv_font_fmt_txt_cmap_t *c = &d->cmaps[i];
        if (cp < c->range_start || cp - c->range_start > c->range_length) continue;
        if (c->type == 2) return c->glyph_id_start + (cp - c->range_start);
        if (c->type == 3) for (k = 0; k < c->list_length; k++) if (c->unicode_list[k] == cp - c->range_start) return c->glyph_id_start + k;
    }
    return 0;
}
static const unsigned ACC[] = { 0xe1, 0xe0, 0xe2, 0xe3, 0xe7, 0xe9, 0xea, 0xed, 0xf3, 0xf4, 0xf5, 0xfa, 0xc1, 0xc0, 0xc2, 0xc3, 0xc7, 0xc9, 0xca, 0xcd, 0xd3, 0xd4, 0xd5, 0xda };

static void check_font(const lv_font_t *f, unsigned px) {
    const lv_font_fmt_txt_dsc_t *d = (const lv_font_fmt_txt_dsc_t *)f->dsc; unsigned i, c, seen[32] = { 0 };
    CHECK(f->get_glyph_dsc == 0x2c288d71u && f->get_glyph_bitmap == 0x2c288b9du && f->fallback == 0 && d->cache == 0 && (d->flags >> 9 & 15) == 2);
    for (i = 0; i < sizeof ACC / sizeof ACC[0]; i++) {
        unsigned g = gid(f, ACC[i]);
        CHECK(g >= 1 && g <= 24);
        if (g >= 1 && g <= 24) {
            const lv_font_fmt_txt_glyph_dsc_t *gd = &d->glyph_dsc[g];
            CHECK(gd->box_w > 0 && gd->box_h > 0 && gd->adv_w > 0 && !seen[g]);
            CHECK(gd->box_h <= px + px / 2);                                     /* an accented capital is taller than px but not absurdly so */
            seen[g] = 1;
        }
    }
    for (c = 0x20; c < 0x7f; c++) CHECK(gid(f, c) == 0);                       /* ASCII must fall through to the slot font */
    CHECK(gid(f, 0xe4) == 0 && gid(f, 0xf1) == 0 && gid(f, 0xc8) == 0);         /* ä ñ È: not pt-BR, not here */
}

int main(void) {
    lv_font_t copy, slot; memset(&copy, 0xa5, sizeof copy); memset(&slot, 0, sizeof slot);
    check_font(&FONT_ACC24, 24); check_font(&FONT_ACC28, 28);
    slot.line_height = 25; slot.base_line = 6;                                 /* the band's FONT_ROBOTO_22_GBK_en.bin: ascent 19, descent 6 */
    CHECK(accent_font_attach(&copy, &FONT_ACC24, &slot) == &copy);
    CHECK(copy.fallback == &slot && copy.dsc == FONT_ACC24.dsc && copy.get_glyph_dsc == FONT_ACC24.get_glyph_dsc && copy.get_glyph_bitmap == FONT_ACC24.get_glyph_bitmap && copy.user_data == 0);
    CHECK(copy.base_line == (FONT_ACC24.base_line > 6 ? FONT_ACC24.base_line : 6));
    CHECK(copy.line_height - copy.base_line == FONT_ACC24.line_height - FONT_ACC24.base_line);   /* our ascent (accented capitals) is the larger one */
    slot.line_height = 60; slot.base_line = 10;                                /* a taller slot font wins both */
    accent_font_attach(&copy, &FONT_ACC28, &slot); CHECK(copy.line_height == 60 && copy.base_line == 10 && copy.fallback == &slot);
    accent_font_attach(&copy, &FONT_ACC28, 0); CHECK(copy.fallback == 0 && copy.line_height == FONT_ACC28.line_height && copy.base_line == FONT_ACC28.base_line);
    if (fails) { printf("accent_font_test: %d failures\n", fails); return 1; }
    printf("accent_font_test: ok\n");
    return 0;
}
