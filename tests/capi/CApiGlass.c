/* Glass and back handling written against kiln_glass.h, in C: CApiTests.cpp composes and checks it. */
#include <kiln/kiln_glass.h>

#include <stdio.h>

int capi_glass_tab;
int capi_glass_backs;
bool capi_glass_dark;
float capi_glass_edge;           /* the theme's look, read inside it */
int capi_glass_icons;            /* tab icons composed */

static void add_one(void* user) {
    kiln_state_i64* s = (kiln_state_i64*)user;
    kiln_state_i64_set(s, kiln_state_i64_value(s) + 1);
}
static void label(void* user) {
    char text[32];
    snprintf(text, sizeof text, "Pressed %lld", (long long)kiln_state_i64_value((kiln_state_i64*)user));
    kiln_glass_text(KILN_HERE, text, 16, false, NULL);
}
static void icon(void* user, kiln_color color) {
    (void)user;
    ++capi_glass_icons;
    kiln_box(KILN_HERE, kiln_mod_background(kiln_mod_size(NULL, 24, 24), color, NULL), NULL, KILN_FN(NULL, NULL));
}
static void select_tab(void* user, int32_t i) { (void)user; capi_glass_tab = i; }
static void back(void* user) { (void)user; ++capi_glass_backs; }

static void app(void* user) {
    kiln_glass_look look;
    kiln_glass_look_init(&look);
    kiln_glass_current_look(KILN_HERE, &look);
    capi_glass_edge = look.edge;
    capi_glass_dark = kiln_system_is_in_dark_theme();

    kiln_glass_button_options options;
    kiln_glass_button_options_init(&options);
    kiln_glass_button(KILN_HERE, KILN_FN(add_one, user), kiln_mod_test_tag(NULL, "glass-button"), &options, KILN_FN(label, user));

    kiln_glass_tab tabs[2];
    for (int i = 0; i < 2; ++i) {
        kiln_glass_tab_init(&tabs[i]);
        tabs[i].label = i ? "Second" : "First";
        tabs[i].icon.call = icon;
    }
    kiln_fn_int on_select = { select_tab, NULL, NULL };
    kiln_glass_tab_bar(KILN_HERE, 0, on_select, tabs, 2, kiln_mod_test_tag(NULL, "glass-tabs"), NULL);
    kiln_back_handler(KILN_HERE, kiln_state_i64_value((kiln_state_i64*)user) > 0, KILN_FN(back, NULL));
}
static void rows(void* user) { kiln_column(KILN_HERE, NULL, NULL, KILN_FN(app, user)); }

void capi_glass(void* user) {
    (void)user;
    kiln_glass_look look;
    kiln_glass_look_init(&look);
    look.edge = 21;
    kiln_opt_bool dark = { false, false };
    kiln_glass_theme(KILN_HERE, &look, dark, 0, KILN_FN(rows, kiln_remember_state_i64(KILN_HERE, 0)));
}
