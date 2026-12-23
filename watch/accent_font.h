/* accent_font.h: the reply keyboard's accent fonts (docs/kbd-font.md). Include after ui.h; it includes the generated accent_font_24.h / accent_font_28.h (unused fonts are dropped by
 * --gc-sections). Freestanding: no .data/.bss, no libc.
 *
 * FONT_ACC24 / FONT_ACC28 hold only áàâãçéêíóôõú ÁÀÂÃÇÉÊÍÓÔÕÚ and are `static const` in the app image, while the band's slot font (FT_SMALL, FT_BTN: a pointer the firmware fills
 * at boot) is known only at run time. So the app keeps a writable 32-byte lv_font_t of its own (put it in the app's state block: the labels must not outlive it, and they cannot
 * outlive the app's code block that holds the glyphs either) and calls accent_font_attach() once in create, before any label uses it:
 *
 *     accent_font_attach(&st->acc24, &FONT_ACC24, FT_SMALL);   mk_text(root, ..., &st->acc24, ...)
 *
 * LVGL (lv_font_get_glyph_dsc) asks the label's font first and walks lv_font_t.fallback (+0x18) when a glyph is missing: accented letters come from our font, everything else from
 * the slot font. The copy takes the larger ascent (line_height - base_line) and the larger descent (base_line) of the two, so neither font's glyphs leave the line box and a line
 * is never shorter than with the slot font alone. A null slot leaves fallback 0: ASCII then draws as LVGL's placeholder boxes. */
#ifndef ACCENT_FONT_H
#define ACCENT_FONT_H
#include "accent_font_24.h"
#include "accent_font_28.h"

H const lv_font_t *accent_font_attach(lv_font_t *copy, const lv_font_t *accents, const void *slot) {
    const lv_font_t *s = (const lv_font_t *)slot;
    i32 asc = accents->line_height - accents->base_line, desc = accents->base_line;
    if (s) {
        if (s->line_height - s->base_line > asc) asc = s->line_height - s->base_line;
        if (s->base_line > desc) desc = s->base_line;
    }
    copy->get_glyph_dsc = accents->get_glyph_dsc; copy->get_glyph_bitmap = accents->get_glyph_bitmap;     /* field by field: a struct copy may become a memcpy call */
    copy->line_height = asc + desc; copy->base_line = desc;
    copy->subpx = accents->subpx; copy->underline_position = accents->underline_position; copy->underline_thickness = accents->underline_thickness; copy->pad = 0;
    copy->dsc = accents->dsc; copy->fallback = slot; copy->user_data = 0;
    return copy;
}
#endif
