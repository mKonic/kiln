/* kiln_test.h from C: tests as an app has them, on a screen of its own. */
#include <kiln/kiln_m3.h>
#include <kiln/kiln_platform.h>
#include <kiln/kiln_player.h>
#include <kiln/kiln_test.h>

#include <stdio.h>
#include <string.h>

static char failure[4096];
static void remember_failure(void* user, const char* message) {
    (void)user;
    snprintf(failure, sizeof failure, "%s", message);
}

static void bump(void* user) { kiln_state_i64_set(user, kiln_state_i64_value(user) + 1); }
static void clear_count(void* user) { kiln_state_i64_set(user, 0); }
static void add(void* user) { (void)user; kiln_m3_text(KILN_HERE, "Add", NULL, NULL); }
static void set_checked(void* user, bool on) { kiln_state_i64_set(user, on ? 100 : 0); }
static void counter(void* user) {
    (void)user;
    kiln_state_i64* count = kiln_remember_state_i64(KILN_HERE, 0);
    char text[40];
    snprintf(text, sizeof text, "Pressed %lld", (long long)kiln_state_i64_value(count));
    kiln_m3_text(KILN_HERE, text, kiln_mod_test_tag(NULL, "count"), NULL);
    kiln_m3_button(KILN_HERE, (kiln_fn){ .call = bump, .user = count }, kiln_mod_test_tag(NULL, "button"), NULL, (kiln_fn){ .call = add });
    kiln_m3_switch(KILN_HERE, kiln_state_i64_value(count) >= 100, (kiln_fn_bool){ .call = set_checked, .user = count }, kiln_mod_test_tag(NULL, "switch"), NULL);
    if (kiln_state_i64_value(count) > 1) kiln_m3_button(KILN_HERE, (kiln_fn){ .call = clear_count, .user = count }, kiln_mod_test_tag(NULL, "clear"), NULL, (kiln_fn){ .call = add });
}
static void counter_screen(void* user) { kiln_column(KILN_HERE, NULL, NULL, (kiln_fn){ .call = counter, .user = user }); }

KILN_TEST(CTest_clicksAndReads) {
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_set_content(t, (kiln_fn){ .call = counter_screen });
    kiln_test_node *count = kiln_test_tag(t, "count"), *adds = kiln_test_text(t, "Add");
    KILN_CHECK(strcmp(kiln_test_node_content(count), "Pressed 0") == 0);
    KILN_CHECK(kiln_test_node_click(adds));
    KILN_CHECK(kiln_test_node_exists(kiln_test_text(t, "Pressed 1")));
    KILN_CHECK(!kiln_test_node_is_on(kiln_test_tag(t, "switch")));
    KILN_CHECK(kiln_test_node_click(kiln_test_tag(t, "switch")));
    KILN_CHECK(kiln_test_node_is_on(kiln_test_tag(t, "switch")));
    KILN_CHECK(kiln_test_node_is_shown(count) && kiln_test_node_is_enabled(kiln_test_tag(t, "button")));
    /* Two now have the text: neither is clicked, unless one is named. */
    kiln_test_set_on_failure(t, (kiln_fn_text){ .call = remember_failure });
    KILN_CHECK(kiln_test_node_count(adds) == 2);
    KILN_CHECK(!kiln_test_node_click(adds) && strstr(failure, "Add"));
    KILN_CHECK(kiln_test_node_click(kiln_test_node_at(adds, 1)));
    KILN_CHECK(kiln_test_node_count(adds) == 1);
    KILN_CHECK(kiln_test_node_count(kiln_test_node_inside(adds, kiln_test_tag(t, "button"))) == 1);
    KILN_CHECK(!kiln_test_node_exists(kiln_test_node_inside(adds, kiln_test_tag(t, "count"))));
    KILN_CHECK(kiln_test_node_content(kiln_test_text(t, "Nowhere")) == NULL);
    KILN_CHECK(!kiln_test_node_click(kiln_test_text(t, "Nowhere")));
    KILN_CHECK(strstr(kiln_test_tree(t), "Pressed 0"));
    const kiln_rect b = kiln_test_node_bounds(kiln_test_tag(t, "button"));
    KILN_CHECK(b.left == 0 && b.top > 0 && b.right > 40 && b.bottom - b.top >= 40);
    kiln_test_close(t);
}

typedef struct search { kiln_text_field_state* words; kiln_state_text* found; } search;
static void answered(void* user, kiln_http_response* r) {
    kiln_state_text_set(user, kiln_http_response_is_ok(r) ? kiln_http_response_body(r) : "No connection");
}
static void look(void* user, kiln_fn otherwise) {
    const search* s = user;
    if (otherwise.drop) otherwise.drop(otherwise.user);
    char url[200];
    snprintf(url, sizeof url, "https://example.com/find?q=%s", kiln_text_field_state_text(s->words));
    kiln_http_request r;
    kiln_http_request_init(&r);
    r.url = url;
    kiln_http_start(&r, (kiln_fn_http_response){ .call = answered, .user = s->found }, (kiln_fn_progress){ 0 });
}
static char read_late[20];
static void read_it(void* user) { (void)user; snprintf(read_late, sizeof read_late, "From a thread"); }
static void show_it(void* user) { kiln_state_text_set(user, read_late); }
static void row(void* user, int32_t index) {
    (void)user;
    char text[20];
    snprintf(text, sizeof text, "Row %d", index);
    kiln_m3_text(KILN_HERE, text, kiln_mod_height(NULL, 50), NULL);
}
static void rows(void* user, kiln_lazy* list) {
    (void)user;
    kiln_lazy_items(list, 200, (kiln_fn_item_key){ 0 }, (kiln_fn_int){ .call = row });
}
static search now;
static bool has_answer(void* user) { (void)user; return strcmp(kiln_state_text_value(now.found), "Nothing yet") != 0; }
static void search_parts(void* user) {
    (void)user;
    now = (search){ kiln_remember_text_field_state(KILN_HERE, ""), kiln_remember_state_text(KILN_HERE, "Nothing yet") };
    kiln_m3_text_field_options o;
    kiln_m3_text_field_options_init(&o);
    const kiln_ime_action search_key = KILN_IME_ACTION_SEARCH;
    kiln_keyboard_options keyboard;
    kiln_keyboard_options_init(&keyboard);
    keyboard.ime_action = &search_key;
    o.keyboard_options = &keyboard;
    o.on_keyboard_action = (kiln_fn_fn){ .call = look, .user = &now };
    kiln_m3_text_field(KILN_HERE, now.words, kiln_mod_test_tag(NULL, "words"), &o);
    kiln_m3_text(KILN_HERE, kiln_state_text_value(now.found), kiln_mod_test_tag(NULL, "found"), NULL);
    kiln_lazy_column(KILN_HERE, kiln_mod_test_tag(NULL, "rows"), NULL, NULL, (kiln_fn_lazy){ .call = rows });
}
static void search_screen(void* user) { kiln_column(KILN_HERE, NULL, NULL, (kiln_fn){ .call = search_parts, .user = user }); }

KILN_TEST(CTest_typesAndWaitsForTheWeb) {
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_answer(t, "https://example.com/find?q=tide*", 200, "Two shows", 9);
    kiln_test_set_content(t, (kiln_fn){ .call = search_screen });
    kiln_test_node *words = kiln_test_tag(t, "words"), *found = kiln_test_tag(t, "found");
    KILN_CHECK(kiln_test_node_type(words, "tid"));
    KILN_CHECK(kiln_test_node_is_focused(words));
    KILN_CHECK(kiln_test_node_type(words, "es"));
    KILN_CHECK(strcmp(kiln_test_node_content(words), "tides") == 0);
    KILN_CHECK(kiln_test_node_submit(words));
    KILN_CHECK(kiln_test_node_wait(kiln_test_text(t, "Two shows"), 5000));
    /* What has no answer has no connection either. */
    KILN_CHECK(kiln_test_node_set_text(words, "moon"));
    KILN_CHECK(kiln_test_node_submit(words));
    KILN_CHECK(kiln_test_node_wait_gone(kiln_test_text(t, "Two shows"), 5000));
    KILN_CHECK(strcmp(kiln_test_node_content(found), "No connection") == 0);
    kiln_state_text_set(now.found, "Nothing yet");
    kiln_background_start((kiln_fn){ .call = read_it }, (kiln_fn){ .call = show_it, .user = now.found });
    KILN_CHECK(kiln_test_wait_until(t, (kiln_fn_to_bool){ .call = has_answer }, 5000));
    KILN_CHECK(kiln_test_node_exists(kiln_test_text_part(t, "a thread")));
    kiln_test_close(t);
}

KILN_TEST(CTest_scrolls) {
    kiln_test_options o;
    kiln_test_options_init(&o);
    o.window = (kiln_dp_size){ 300, 400 };
    o.density = 2;
    kiln_test* t = kiln_test_open(&o);
    kiln_test_set_content(t, (kiln_fn){ .call = search_screen });
    kiln_test_node* list = kiln_test_tag(t, "rows");
    KILN_CHECK(kiln_test_node_bounds(list).bottom == 400);
    KILN_CHECK(kiln_test_node_exists(kiln_test_text(t, "Row 0")) && !kiln_test_node_exists(kiln_test_text(t, "Row 150")));
    KILN_CHECK(kiln_test_node_scroll_to_index(list, 150));
    KILN_CHECK(kiln_test_node_is_shown(kiln_test_text(t, "Row 150")) && !kiln_test_node_exists(kiln_test_text(t, "Row 0")));
    KILN_CHECK(kiln_test_node_swipe(list, 0, 150));
    KILN_CHECK(kiln_test_node_exists(kiln_test_text(t, "Row 147")));
    kiln_test_close(t);
}

static kiln_player* playing;
static void player_screen(void* user) {
    (void)user;
    playing = kiln_remember_player(KILN_HERE);
    kiln_player_state now;
    kiln_player_state_init(&now);
    kiln_player_status(playing, &now);
    char text[80];
    snprintf(text, sizeof text, "%d %d of %d%s", now.item_index, (int)now.position_ms / 1000, (int)now.duration_ms / 1000, now.is_playing ? "" : now.error_code ? " failed" : " stopped");
    kiln_m3_text(KILN_HERE, text, kiln_mod_test_tag(NULL, "now"), NULL);
}

KILN_TEST(CTest_playsByTheTestsClock) {
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_sound(t, "https://example.com/*", 60000);
    kiln_test_set_content(t, (kiln_fn){ .call = player_screen });
    kiln_test_node* now = kiln_test_tag(t, "now");
    kiln_test_tree(t);
    kiln_media_item items[2];
    kiln_media_item_init(&items[0]);
    kiln_media_item_init(&items[1]);
    items[0].uri = "https://example.com/one.mp3";
    items[1].uri = "https://example.com/two.mp3";
    kiln_player_set_items(playing, items, 2, 0, 30000);
    kiln_player_prepare(playing);
    kiln_player_play(playing);
    KILN_CHECK(kiln_test_advance(t, 10000));
    KILN_CHECK(strncmp(kiln_test_node_content(now), "0 40 of 60", 10) == 0 || strncmp(kiln_test_node_content(now), "0 39 of 60", 10) == 0);
    kiln_player_set_speed(playing, 2, 1);
    KILN_CHECK(kiln_test_advance(t, 9000));
    KILN_CHECK(strncmp(kiln_test_node_content(now), "0 5", 3) == 0);   /* twice as fast */
    KILN_CHECK(kiln_test_advance(t, 5000));     /* the first ends, the other goes on */
    KILN_CHECK(kiln_test_node_content(now)[0] == '1');
    kiln_player_pause(playing);
    KILN_CHECK(kiln_test_advance(t, 60000));
    KILN_CHECK(strstr(kiln_test_node_content(now), "stopped"));
    kiln_player_set_uri(playing, "https://elsewhere.example/a.mp3");
    KILN_CHECK(kiln_test_advance(t, 100));
    KILN_CHECK(strstr(kiln_test_node_content(now), "failed"));
    kiln_test_close(t);
}
