/* The generated base layer (kiln_base.h) from C: CApiTests.cpp composes and checks it. */
#include <kiln/kiln_base.h>

#include <stdio.h>
#include <string.h>

/* Read by the tests. */
char capi_base_log[512];
bool capi_base_popup;
int64_t capi_base_page = 1;
kiln_anchored_drag_state* capi_base_sheet;

static void note(const char* what) {
    const size_t n = strlen(capi_base_log);
    snprintf(capi_base_log + n, sizeof capi_base_log - n, "%s;", what);
}
static void tagged(const char* tag, kiln_modifier* m) { kiln_spacer(kiln_key_str(tag), kiln_mod_test_tag(m, tag)); }

static void three_boxes(void* user) {
    const char* const* tags = (const char* const*)user;
    for (int i = 0; i < 3; i++) tagged(tags[i], kiln_mod_size(NULL, 40, 10));
}
static void grid_config(void* user, kiln_grid_scope* s) {
    (void)user;
    kiln_grid_scope_column(s, 30);
    kiln_grid_scope_column_fr(s, 1);
    kiln_grid_scope_row(s, 20);
    kiln_grid_scope_gap(s, 5);
}
static void grid_cells(void* user) {
    (void)user;
    const kiln_alignment top_start = KILN_ALIGN_TOP_START;
    tagged("grid-a", kiln_mod_size(kiln_mod_grid_item(NULL, 1, 1, 1, 1, top_start), 10, 10));
    tagged("grid-b", kiln_mod_size(kiln_mod_grid_item(NULL, 1, 2, 1, 1, top_start), 10, 10));
}
static void popup_content(void* user) { (void)user; tagged("popup", kiln_mod_size(NULL, 30, 30)); }
static void page(void* user, kiln_key k) {
    (void)user;
    char tag[32];
    snprintf(tag, sizeof tag, "page %lld", (long long)kiln_key_to_int(k));
    tagged(tag, kiln_mod_size(NULL, 10, 10));
}
static void on_tap(void* user, kiln_offset at) {
    (void)user;
    char s[32];
    snprintf(s, sizeof s, "tap %.0f,%.0f", at.x, at.y);
    note(s);
}
static void on_long_press(void* user, kiln_offset at) { (void)user; (void)at; note("long press"); }
static bool may_go(void* user, int32_t to) {
    (void)user;
    return to != 2;
}
static bool on_drop(void* user, const kiln_drop_event* e) {
    (void)user;
    note(e->text);
    return true;
}

static void content(void* user) {
    (void)user;
    static const char* const flow_tags[] = { "flow-a", "flow-b", "flow-c" };
    const kiln_arrangement start = { .kind = KILN_ARRANGE_START };
    kiln_fn boxes = { three_boxes, (void*)flow_tags, NULL };
    kiln_flow_row(KILN_HERE, kiln_mod_width(NULL, 100), start, start, -1, boxes, NULL);   /* two fit */

    kiln_fn_grid_configuration_scope config = { grid_config, NULL, NULL };
    kiln_grid(KILN_HERE, config, kiln_mod_width(NULL, 100), KILN_FN(grid_cells, NULL));

    const kiln_color colors[] = { KILN_ARGB(0xffff0000), KILN_ARGB(0xff0000ff) };
    const kiln_offset from = { 0, 0 }, to = { 40, 0 };
    const kiln_brush* gradient = kiln_brush_linear_gradient(colors, 2, from, to, KILN_TILE_MODE_CLAMP, NULL, 0);
    kiln_modifier* m = kiln_mod_background_brush(kiln_mod_size(NULL, 40, 40), gradient, NULL, 1);

    kiln_tap_gestures taps;
    kiln_tap_gestures_init(&taps);
    taps.on_tap.call = on_tap;
    taps.on_long_press.call = on_long_press;
    m = kiln_mod_detect_taps(KILN_HERE, m, &taps);

    static const char* const takes[] = { "text/*" };
    kiln_drop_target target;
    kiln_drop_target_init(&target);
    target.mime_types = takes;
    target.mime_types_count = 1;
    target.on_drop.call = on_drop;
    tagged("target", kiln_mod_drops_into(KILN_HERE, m, &target));

    kiln_fn_key pages = { page, NULL, NULL };
    kiln_crossfade(KILN_HERE, kiln_key_int(capi_base_page), NULL, pages, NULL);

    const kiln_fn_int_to_bool confirm = { may_go, NULL, NULL };
    capi_base_sheet = kiln_remember_anchored_drag_state(KILN_HERE, 0, confirm);
    kiln_drag_anchor anchors[2];
    kiln_drag_anchor_init(&anchors[0]);
    kiln_drag_anchor_init(&anchors[1]);
    anchors[1].value = 1;
    anchors[1].position = 50;
    kiln_anchored_drag_state_set_anchors(capi_base_sheet, anchors, 2);
    tagged("sheet", kiln_mod_anchored_draggable(kiln_mod_size(NULL, 60, 60), capi_base_sheet, KILN_ORIENTATION_VERTICAL, NULL));

    if (capi_base_popup) {
        const kiln_alignment center = KILN_ALIGN_CENTER;
        const kiln_int_offset by = { 0, 0 };
        kiln_popup(KILN_HERE, center, by, KILN_FN(NULL, NULL), NULL, KILN_FN(popup_content, NULL));
    }
}
void capi_base(void* user) { kiln_column(KILN_HERE, NULL, NULL, KILN_FN(content, user)); }
