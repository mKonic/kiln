#include "counter.h"

#include <kiln/kiln_m3.h>

#include <stdio.h>

/* What the screen remembers. */
typedef struct State {
    kiln_state_i64* count;
    kiln_state_i64* by_ten;
} State;

static State state;

static void add(void* user) {
    (void)user;
    kiln_state_i64_set(state.count, kiln_state_i64_value(state.count) + (kiln_state_i64_value(state.by_ten) ? 10 : 1));
}
static void set_by_ten(void* user, bool on) { (void)user; kiln_state_i64_set(state.by_ten, on); }

static void text(void* user) { kiln_m3_text(KILN_HERE, user, NULL, NULL); }
static void top_bar(void* user) {
    (void)user;
    kiln_m3_top_app_bar(KILN_HERE, KILN_FN(text, "{{label}}"), NULL, NULL);
}

static void column(void* user) {
    (void)user;
    char pressed[64];
    snprintf(pressed, sizeof pressed, "Pressed %lld times", (long long)kiln_state_i64_value(state.count));
    kiln_m3_text(KILN_HERE, pressed, NULL, NULL);
    kiln_m3_text(KILN_HERE, "Count by ten", NULL, NULL);
    kiln_fn_bool change = { .call = set_by_ten };
    kiln_m3_switch(KILN_HERE, kiln_state_i64_value(state.by_ten) != 0, change, NULL, NULL);
    kiln_m3_button(KILN_HERE, KILN_FN(add, NULL), NULL, NULL, KILN_FN(text, "Add"));
}

static void body(void* user, kiln_padding padding) {
    (void)user;
    kiln_modifier* m = kiln_mod_padding(kiln_mod_fill_max_size(NULL, 1), padding.start, padding.top, padding.end, padding.bottom);
    kiln_column_options options;
    kiln_column_options_init(&options);
    options.vertical_arrangement.kind = KILN_ARRANGE_SPACED_BY;
    options.vertical_arrangement.spacing = 16;
    kiln_column(KILN_HERE, kiln_mod_padding_all(m, 16), &options, KILN_FN(column, NULL));
}

void counter(void* user) {
    (void)user;
    state.count = kiln_remember_state_i64(KILN_HERE, 0);
    state.by_ten = kiln_remember_state_i64(KILN_HERE, 0);
    kiln_m3_scaffold_options options;
    kiln_m3_scaffold_options_init(&options);
    options.top_bar = KILN_FN(top_bar, NULL);
    kiln_m3_fn_padding_values content = { .call = body };
    kiln_m3_scaffold(KILN_HERE, NULL, &options, content);
}
