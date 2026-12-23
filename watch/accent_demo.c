/* Accent demo (emulator-only test app, not in watch/build.py or the bundle): the accent fonts of watch/accent_font.h attached to the slot fonts, next to the slot font alone.
 * Built and shown by watch/capture_accent_font.py (docs/kbd-font.md). No file is read or written. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "accent_font.h"

#define DEMO "n\xc3\xa3o voc\xc3\xaa cora\xc3\xa7\xc3\xa3o \xc3\x89"        /* "não você coração É" */
#define ASCII "nao voce coracao E"                                          /* the same letters without accents: drawn by the slot font either way */
typedef struct { lv_font_t acc24, acc28; } AccentDemo;

static void *ad_create(lv_obj_t *root) {
    AccentDemo *p = (AccentDemo *)app_malloc(sizeof(AccentDemo));
    if (!p) return 0;
    fill8(p, 0, sizeof(AccentDemo));
    accent_font_attach(&p->acc24, &FONT_ACC24, FT_SMALL);
    accent_font_attach(&p->acc28, &FONT_ACC28, FT_BTN);
    mk_text(root, 0, 4, 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "slot font only");
    mk_text(root, 0, 30, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, DEMO);
    mk_text(root, 0, 66, 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "+ accents 24");
    mk_text(root, 0, 92, 256, &p->acc24, C_WHITE, ALIGN_CENTER, DEMO);
    mk_text(root, 0, 128, 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "+ accents 28");
    mk_text(root, 0, 154, 256, &p->acc28, C_WHITE, ALIGN_CENTER, DEMO);
    mk_text(root, 0, 196, 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "ASCII: slot / fallback");
    mk_text(root, 0, 222, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, ASCII);
    mk_text(root, 0, 256, 256, &p->acc24, C_WHITE, ALIGN_CENTER, ASCII);
    mk_text(root, 0, 300, 256, &p->acc24, C_A, ALIGN_CENTER, "\xc3\x81\xc3\x80\xc3\x82\xc3\x83\xc3\x87\xc3\x89\xc3\x8a\xc3\x8d\xc3\x93\xc3\x94\xc3\x95\xc3\x9a");
    mk_text(root, 0, 340, 256, &p->acc24, C_A, ALIGN_CENTER, "\xc3\xa1\xc3\xa0\xc3\xa2\xc3\xa3\xc3\xa7\xc3\xa9\xc3\xaa\xc3\xad\xc3\xb3\xc3\xb4\xc3\xb5\xc3\xba");
    return p;
}
static int ad_back(void *state) { (void)state; return 0; }
static void ad_destroy(void *state) { if (state) app_free(state); }
APP_EXPORT(accent_demo, "Accent demo", 0, ad_create, ad_back, ad_destroy)
