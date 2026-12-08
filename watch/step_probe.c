/* Read-only diagnostic for comparing the stock step count to the band UI.
 * The unlocked observation is not a validated synchronization strategy. */
#include "ui.h"
#include "tile_app.h"
#include "step_observe.h"

typedef struct {
    lv_obj_t *line[4];
    char text[4][TXT_MAX];
    lv_timer_t *timer;
    u32 initial, have_initial;
} StepProbe;

static void step_tick(lv_timer_t *timer) {
    StepProbe *p = (StepProbe *)timer_user_data(timer);
    u32 count = 0; int status = step_observe(&count);
    char b[TXT_MAX], *q;
    if (status != STEP_OK) {
        set_txt(p->line[0], p->text[0], status == STEP_UNSUPPORTED ? "Firmware unsupported" : status == STEP_NO_RECORD ? "Step record unavailable" : "Sample changed, retrying");
        set_txt(p->line[1], p->text[1], "Count: --");
        set_txt(p->line[2], p->text[2], "Change: --");
        return;
    }
    if (!p->have_initial) { p->initial = count; p->have_initial = 1; }
    if (count < p->initial) p->initial = count; /* daily counter reset */
    set_txt(p->line[0], p->text[0], "Unlocked sample");
    q = put(b, "Count: "); putn(q, count, 1); set_txt(p->line[1], p->text[1], b);
    q = put(b, "Change: "); putn(q, count - p->initial, 1); set_txt(p->line[2], p->text[2], b);
}
static void *step_create(lv_obj_t *root) {
    StepProbe *p = (StepProbe *)app_malloc(sizeof(*p));
    if (!p) return 0;
    fill8(p, 0, sizeof(*p)); root = tile_root(root);
    mk_text(root, 0, 10, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Step probe");
    p->line[0] = mk_text(root, 4, 65, 248, FT_SMALL, C_A, ALIGN_CENTER, "Checking");
    p->line[1] = mk_text(root, 4, 115, 248, FT_SMALL, C_WHITE, ALIGN_CENTER, "Count: --");
    p->line[2] = mk_text(root, 4, 160, 248, FT_SMALL, C_WHITE, ALIGN_CENTER, "Change: --");
    mk_text(root, 4, 235, 248, FT_SMALL, C_WHITE, ALIGN_CENTER, "Compare with band steps");
    p->timer = lv_timer_create(step_tick, 1000, p);
    if (p->timer) step_tick(p->timer);
    return p;
}
static int step_back(void *state) { (void)state; return 0; }
static void step_destroy(void *state) {
    StepProbe *p = (StepProbe *)state;
    if (!p) return;
    if (p->timer) lv_timer_del(p->timer);
    app_free(p);
}
APP_EXPORT(step_probe, "Step probe", 0, step_create, step_back, step_destroy)
