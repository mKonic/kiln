/* kiln_test.h from C: tests as an app has them, on a screen of its own. */
#include <kiln/kiln_adaptive.h>
#include <kiln/kiln_m3.h>
#include <kiln/kiln_platform.h>
#include <kiln/kiln_player.h>
#include <kiln/kiln_test.h>

#include <stdio.h>
#include <stdlib.h>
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

/* Words that appear before the one clicked: each does its own. */
static char went[64];
static kiln_state_i64* appears;
static void go_to(void* user) {
    snprintf(went + strlen(went), sizeof went - strlen(went), " %s", (const char*)user);
    if (strcmp(user, "go") == 0) kiln_state_i64_set(appears, !kiln_state_i64_value(appears));
}
static void appearing(void* user) {
    (void)user;
    appears = kiln_remember_state_i64(KILN_HERE, 0);
    if (kiln_state_i64_value(appears)) {
        kiln_m3_text(KILN_HERE, "First", kiln_mod_clickable(NULL, true, (kiln_fn){ .call = go_to, .user = "first" }), NULL);
        kiln_m3_text(KILN_HERE, "Second", kiln_mod_clickable(NULL, true, (kiln_fn){ .call = go_to, .user = "second" }), NULL);
    }
    kiln_m3_text(KILN_HERE, "Go", kiln_mod_clickable(NULL, true, (kiln_fn){ .call = go_to, .user = "go" }), NULL);
}
static void appearing_screen(void* user) { kiln_column(KILN_HERE, NULL, NULL, (kiln_fn){ .call = appearing, .user = user }); }

KILN_TEST(CTest_clicksStayWithTheirWords) {
    went[0] = 0;
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_set_content(t, (kiln_fn){ .call = appearing_screen });
    static const char* const order[] = { "Go", "First", "Second", "Go", "Go" };
    for (int i = 0; i < 5; ++i) KILN_CHECK(kiln_test_node_click(kiln_test_text(t, order[i])));
    KILN_CHECK(strcmp(went, " go first second go go") == 0);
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
    /* A play button: pauses, goes on, and starts again what has ended. */
    KILN_CHECK(!kiln_player_shows_play_button(playing));
    kiln_player_play_or_pause(playing);
    KILN_CHECK(kiln_player_shows_play_button(playing));
    kiln_player_play_or_pause(playing);
    KILN_CHECK(kiln_test_advance(t, 60000) && kiln_player_shows_play_button(playing));
    kiln_player_play_or_pause(playing);
    KILN_CHECK(kiln_test_advance(t, 5000) && !kiln_player_shows_play_button(playing));
    KILN_CHECK(strncmp(kiln_test_node_content(now), "1 ", 2) == 0 && atoi(kiln_test_node_content(now) + 2) < 15);
    kiln_player_play_or_pause(playing);
    KILN_CHECK(kiln_test_advance(t, 60000));
    KILN_CHECK(strstr(kiln_test_node_content(now), "stopped"));
    kiln_player_set_uri(playing, "https://elsewhere.example/a.mp3");
    KILN_CHECK(kiln_test_advance(t, 100));
    KILN_CHECK(strstr(kiln_test_node_content(now), "failed"));
    kiln_test_close(t);
}

static bool is_set(void* user) { return *(int32_t*)user != 0; }
static void saved(void* user, kiln_http_response* answer) { *(int32_t*)user = kiln_http_response_is_ok(answer) ? 1 : -1; }

KILN_TEST(CTest_downloadsIntoItsOwnFolder) {
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_answer(t, "https://example.com/a", 200, "sound", 5);
    char file[512], seen[8] = "";
    snprintf(file, sizeof file, "%s/a.mp3", kiln_files_dir());
    KILN_CHECK(strstr(file, "kiln-test-"));
    for (int resume = 0; resume < 2; ++resume) {
        int32_t done = 0;
        kiln_http_request r;
        kiln_http_request_init(&r);
        r.url = "https://example.com/a";
        r.file = file;
        r.resume = resume;
        kiln_http_start(&r, (kiln_fn_http_response){ .call = saved, .user = &done }, (kiln_fn_progress){ 0 });
        KILN_CHECK(kiln_test_wait_until(t, (kiln_fn_to_bool){ .call = is_set, .user = &done }, 5000));
        KILN_CHECK(done == 1);
        FILE* f = fopen(file, "rb");
        KILN_CHECK(f && fread(seen, 1, sizeof seen - 1, f) == 5 && strcmp(seen, "sound") == 0);
        if (f) fclose(f);
        remove(file);
    }
    kiln_test_close(t);
}

/* An engine of the app's own: sends back what it is sent, in two parts. */
static void own_engine(void* user, kiln_http_exchange* x) {
    ++*(int32_t*)user;
    if (!strcmp(kiln_http_exchange_url(x), "https://own/silent")) return;
    uint8_t body[64];
    const size_t size = kiln_http_exchange_body_bytes(x, body, sizeof body);
    char length[16];
    snprintf(length, sizeof length, "%zu", size);
    const bool missing = strstr(kiln_http_exchange_url(x), "missing");
    kiln_http_exchange_add_header(x, "Content-Length", length);
    kiln_http_exchange_respond(x, missing ? 404 : 200, missing ? "Not Found" : "OK");
    if (kiln_http_exchange_write_body(x, body, 1)) kiln_http_exchange_write_body(x, body + 1, size - 1);
}
static void engine_dropped(void* user) { *(int32_t*)user = -1; }
typedef struct { int32_t done, status; int64_t received, total; char pieces[64], body[64], problem[16]; } Got;
static void got_piece(void* user, kiln_http_piece* p) { strncat(((Got*)user)->pieces, kiln_http_piece_text(p), 32); }
static void got_progress(void* user, int64_t received, int64_t total) { ((Got*)user)->received = received; ((Got*)user)->total = total; }
static void got_all(void* user, kiln_http_response* r) {
    Got* g = user;
    g->status = kiln_http_response_status(r);
    snprintf(g->body, sizeof g->body, "%s", kiln_http_response_body(r));
    snprintf(g->problem, sizeof g->problem, "%s", kiln_http_response_problem(r));
    g->done = 1;
}
static bool wait_for(kiln_test* t, Got* g) { return kiln_test_wait_until(t, (kiln_fn_to_bool){ .call = is_set, .user = &g->done }, 5000); }

KILN_TEST(CTest_hasAWebEngineOfItsOwn) {
    kiln_test* t = kiln_test_open(NULL);
    int32_t calls = 0;
    kiln_http_set_engine((kiln_fn_http_exchange){ own_engine, &calls, engine_dropped });
    char up[512], down[512], seen[16] = "";
    snprintf(up, sizeof up, "%s/up", kiln_files_dir());
    snprintf(down, sizeof down, "%s/down", kiln_files_dir());
    FILE* f = fopen(up, "wb");
    fputs("a file", f);
    fclose(f);
    kiln_http_request r;
    kiln_http_request_init(&r);
    const kiln_fn_http_piece piece = { .call = got_piece };
    /* A file sent and one written, with how far it is. */
    Got file = { 0 }, streamed = { 0 }, missing = { 0 }, silent = { 0 };
    r.url = "https://own/file";
    r.method = "PUT";
    r.body_file = up;
    r.file = down;
    kiln_http_start(&r, (kiln_fn_http_response){ .call = got_all, .user = &file }, (kiln_fn_progress){ .call = got_progress, .user = &file });
    KILN_CHECK(wait_for(t, &file) && file.status == 200 && !*file.body && file.received == 6 && file.total == 6);
    f = fopen(down, "rb");
    KILN_CHECK(f && fread(seen, 1, sizeof seen - 1, f) == 6 && !strcmp(seen, "a file"));
    if (f) fclose(f);
    remove(up);
    remove(down);
    /* In pieces, but an answer that is not a good one has its body. */
    kiln_http_request_init(&r);
    r.method = "POST";
    r.body = "words";
    r.url = "https://own/";
    kiln_http_stream(&r, (kiln_fn_http_piece){ piece.call, &streamed, NULL }, (kiln_fn_http_response){ .call = got_all, .user = &streamed });
    KILN_CHECK(wait_for(t, &streamed) && !strcmp(streamed.pieces, "words") && !*streamed.body);
    r.url = "https://own/missing";
    kiln_http_stream(&r, (kiln_fn_http_piece){ piece.call, &missing, NULL }, (kiln_fn_http_response){ .call = got_all, .user = &missing });
    KILN_CHECK(wait_for(t, &missing) && missing.status == 404 && !*missing.pieces && !strcmp(missing.body, "words"));
    r.url = "https://own/silent";
    kiln_http_start(&r, (kiln_fn_http_response){ .call = got_all, .user = &silent }, (kiln_fn_progress){ 0 });
    KILN_CHECK(wait_for(t, &silent) && silent.status == 0 && !strcmp(silent.problem, "Io"));
    KILN_CHECK(calls == 4);
    kiln_http_set_engine((kiln_fn_http_exchange){ 0 });
    KILN_CHECK(kiln_test_wait_until(t, (kiln_fn_to_bool){ .call = is_set, .user = &calls }, 5000) && calls == -1);
    kiln_test_close(t);
}

static int asked;   /* 1: granted; 2: refused */
static void permitted(void* user, kiln_grants* grants) { (void)user; asked = kiln_grants_has_all(grants) ? 1 : 2; }
static void ask(void* launcher) {
    const char* camera = "android.permission.CAMERA";
    kiln_permission_launcher_ask(launcher, &camera, 1);
}
static void asking_screen(void* user) {
    (void)user;
    kiln_permission_launcher* launcher = kiln_remember_permission_launcher(KILN_HERE, (kiln_fn_grants){ .call = permitted });
    kiln_m3_text(KILN_HERE, "Ask", kiln_mod_clickable(NULL, true, (kiln_fn){ .call = ask, .user = launcher }), NULL);
}

KILN_TEST(CTest_asksForPermissions) {
    for (int answer = 0; answer < 3; ++answer) {
        kiln_test* t = kiln_test_open(NULL);
        if (answer) kiln_test_permission(t, "android.permission.CAMERA", answer == 1);
        KILN_CHECK(kiln_permission_is_granted("android.permission.CAMERA") == !answer);
        KILN_CHECK(kiln_permission_is_granted("android.permission.RECORD_AUDIO"));
        asked = 0;
        kiln_test_set_content(t, (kiln_fn){ .call = asking_screen });
        KILN_CHECK(kiln_test_node_click(kiln_test_text(t, "Ask")));
        kiln_test_tree(t);
        KILN_CHECK(asked == (answer == 2 ? 2 : 1));   /* held already, as on the desktop: an answer comes too */
        KILN_CHECK(kiln_permission_is_granted("android.permission.CAMERA") == (answer != 2));
        kiln_test_close(t);
    }
}

static char picked[200];
static void took(void* user, kiln_picked* p) {
    (void)user;
    snprintf(picked, sizeof picked, "%d %s", kiln_picked_count(p), kiln_picked_count(p) ? kiln_picked_at(p, 0) : "");
}
static void pick(void* picker) { const char* any = "*/*"; kiln_picker_open_document(picker, &any, 1, false); }
static void picking_screen(void* user) {
    (void)user;
    kiln_picker* picker = kiln_remember_picker(KILN_HERE, (kiln_fn_picked){ .call = took });
    kiln_m3_text(KILN_HERE, "Open", kiln_mod_clickable(NULL, true, (kiln_fn){ .call = pick, .user = picker }), NULL);
}

KILN_TEST(CTest_picksFiles) {
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_set_content(t, (kiln_fn){ .call = picking_screen });
    KILN_CHECK(kiln_test_node_click(kiln_test_text(t, "Open")));
    kiln_test_tree(t);
    KILN_CHECK(strcmp(picked, "0 ") == 0);
    const char* file = "file:///list.opml";
    kiln_test_picks(t, &file, 1);
    KILN_CHECK(kiln_test_node_click(kiln_test_text(t, "Open")));
    kiln_test_tree(t);
    KILN_CHECK(strcmp(picked, "1 file:///list.opml") == 0);
    kiln_test_close(t);
}

static int columns;
static void sizes_screen(void* user) {
    (void)user;
    kiln_adaptive_panes* panes = kiln_adaptive_remember_list_panes(KILN_HERE, NULL);
    columns = kiln_adaptive_panes_columns(panes);
    kiln_m3_text(KILN_HERE, "side", NULL, NULL);
}

KILN_TEST(CTest_layoutsKnowTheWindow) {
    for (int wide = 0; wide < 2; ++wide) {
        kiln_test_options o;
        kiln_test_options_init(&o);
        o.window.width = wide ? 1000 : 400;
        o.window.height = 800;
        kiln_test* t = kiln_test_open(&o);
        kiln_test_set_content(t, (kiln_fn){ .call = sizes_screen });
        KILN_CHECK(columns == 1 + wide);
        kiln_test_close(t);
    }
}

/* Content that asks what plays runs again when that changes, not with every step of the position. */
static int asked;
static void what_plays_screen(void* user) {
    (void)user;
    playing = kiln_remember_player(KILN_HERE);
    ++asked;
    const char* text = kiln_player_shows_play_button(playing) ? "play" : "pause";
    kiln_m3_text(KILN_HERE, kiln_player_item_count(playing) && kiln_player_item(playing) ? text : "nothing", kiln_mod_test_tag(NULL, "now"), NULL);
}

KILN_TEST(CTest_asksOnlyWhatPlays) {
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_sound(t, "https://example.com/*", 60000);
    kiln_test_set_content(t, (kiln_fn){ .call = what_plays_screen });
    kiln_test_node* now = kiln_test_tag(t, "now");
    KILN_CHECK(strcmp(kiln_test_node_content(now), "nothing") == 0);
    kiln_player_set_uri(playing, "https://example.com/one.mp3");
    kiln_player_prepare(playing);
    kiln_player_play(playing);
    KILN_CHECK(kiln_test_advance(t, 2000) && strcmp(kiln_test_node_content(now), "pause") == 0);
    asked = 0;
    KILN_CHECK(kiln_test_advance(t, 20000) && asked == 0);
    kiln_player_pause(playing);
    KILN_CHECK(kiln_test_advance(t, 100) && asked == 1 && strcmp(kiln_test_node_content(now), "play") == 0);
    kiln_test_close(t);
}

static void keep_one(void* user, kiln_settings_changes* c) {
    (void)user;
    kiln_settings_changes_set_i64(c, "n", kiln_settings_changes_i64(c, "n", 0) + 1);
}
static const char* more(void* user, const char* now) {
    (void)user;
    static char text[40];
    snprintf(text, sizeof text, "%.30s!", now);
    return text;
}
static void work_later(void* user, kiln_work_run* run) { (void)user; (void)run; }
static void keep_all(void* user) {
    (void)user;
    kiln_settings_edit(kiln_settings_open("kept"), (kiln_fn_settings_changes){ .call = keep_one }, (kiln_fn_bool){ 0 });
    kiln_text_file_edit(kiln_text_file_open("kept.txt", "note"), (kiln_fn_text_to_text){ .call = more }, (kiln_fn_bool){ 0 });
    kiln_secure_store_set_text(kiln_secure_store_open("kept"), "key", "value");
    kiln_work w;
    kiln_work_init(&w);
    w.worker = "ctest-later";
    w.initial_delay_ms = 3600000;
    kiln_work_start(&w, "kept", KILN_EXISTING_WORK_POLICY_KEEP);
    kiln_image_store pictures;
    kiln_image_store_init(&pictures);
    kiln_image_store_set_up("kept", &pictures);
}
static void kept_screen(void* user) {
    (void)user;
    char text[80];
    snprintf(text, sizeof text, "%d %s %s %s", (int)kiln_settings_i64(kiln_settings_open("kept"), "n", 0),
             kiln_text_file_content(kiln_text_file_open("kept.txt", "note")),
             kiln_secure_store_text(kiln_secure_store_open("kept"), "key") ? "locked" : "open", kiln_work_is_scheduled("kept") ? "busy" : "idle");
    kiln_m3_text(KILN_HERE, text, kiln_mod_test_tag(NULL, "kept"), NULL);
    kiln_m3_text(KILN_HERE, "Keep", kiln_mod_clickable(NULL, true, (kiln_fn){ .call = keep_all }), NULL);
}

/* What one test keeps by name, the next does not find. */
KILN_TEST(CTest_startsWithNothingKept) {
    kiln_work_register("ctest-later", (kiln_fn_work_run){ .call = work_later });
    for (int i = 0; i < 2; i++) {
        kiln_test* t = kiln_test_open(NULL);
        kiln_test_set_content(t, (kiln_fn){ .call = kept_screen });
        kiln_test_node* kept = kiln_test_tag(t, "kept");
        KILN_CHECK(strcmp(kiln_test_node_content(kept), "0 note open idle") == 0);
        kiln_image_store pictures;
        kiln_image_store_init(&pictures);
        KILN_CHECK(kiln_image_store_set_up("early", &pictures));
        KILN_CHECK(kiln_test_node_click(kiln_test_text(t, "Keep")));
        KILN_CHECK(kiln_test_node_wait(kiln_test_text_part(t, "1 note!"), 5000));
        KILN_CHECK(kiln_work_is_scheduled("kept"));
        KILN_CHECK(!kiln_image_store_set_up("kept", &pictures));
        kiln_test_close(t);
    }
}

/* Dialogs and sheets are in the test's window: found, read and pressed as the rest. */
static void show_one(void* open) { kiln_state_i64_set(open, 1); }
static void hide_one(void* open) { kiln_state_i64_set(open, 0); }
static void done_button(void* open) {
    kiln_m3_text(KILN_HERE, "Done", kiln_mod_clickable(kiln_mod_size(NULL, 100, 50), true, (kiln_fn){ .call = hide_one, .user = open }), NULL);
}
static int dialog_kind;
static void dialog_screen(void* user) {
    (void)user;
    kiln_state_i64* open = kiln_remember_state_i64(KILN_HERE, 0);
    kiln_m3_text(KILN_HERE, "Open", kiln_mod_clickable(NULL, true, (kiln_fn){ .call = show_one, .user = open }), NULL);
    if (!kiln_state_i64_value(open)) return;
    const kiln_fn close = { .call = hide_one, .user = open }, done = { .call = done_button, .user = open };
    if (dialog_kind == 0) kiln_dialog(KILN_HERE, close, NULL, done);
    else if (dialog_kind == 1) kiln_m3_alert_dialog(KILN_HERE, close, done, NULL, NULL);
    else if (dialog_kind == 2) kiln_m3_date_picker_dialog(KILN_HERE, close, done, NULL, NULL, (kiln_fn){ 0 });
    else kiln_m3_modal_bottom_sheet(KILN_HERE, close, NULL, NULL, done);
}

KILN_TEST(CTest_showsDialogs) {
    for (dialog_kind = 0; dialog_kind < 4; dialog_kind++) {
        kiln_test* t = kiln_test_open(NULL);
        kiln_test_set_content(t, (kiln_fn){ .call = dialog_screen });
        for (int i = 0; i < 2; i++) {
            KILN_CHECK(kiln_test_node_click(kiln_test_text(t, "Open")));
            KILN_CHECK(kiln_test_node_is_shown(kiln_test_text(t, "Done")));
            KILN_CHECK(kiln_test_node_click(kiln_test_text(t, "Done")));
            KILN_CHECK(!kiln_test_node_exists(kiln_test_text(t, "Done")));
        }
        kiln_test_close(t);
    }
}

/* A view model with saved texts, in content without navigation. */
static int64_t make_model(void* user, kiln_saved_texts* texts) {
    (void)user;
    kiln_saved_texts_set(texts, "id", "set");
    const char* id = kiln_saved_texts_find(texts, "id");
    return id && !strcmp(id, "set") ? 42 : 0;
}
static void model_screen(void* user) {
    (void)user;
    const int64_t model = kiln_remember_view_model(KILN_HERE, "model", (kiln_fn_saved_texts_to_i64){ .call = make_model }, (kiln_fn_i64){ 0 });
    kiln_m3_text(KILN_HERE, model == 42 ? "Made" : "Missing", NULL, NULL);
}

KILN_TEST(CTest_keepsViewModels) {
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_set_content(t, (kiln_fn){ .call = model_screen });
    KILN_CHECK(kiln_test_node_is_shown(kiln_test_text(t, "Made")));
    kiln_test_close(t);
}

/* Content's own clipboard answers for all: what is copied, whether there is something to paste, and what. */
static char own_clip[32];
static bool own_clip_used;
static void own_copy(void* user, const char* text) { (void)user; own_clip_used = true; snprintf(own_clip, sizeof own_clip, "%s", text); }
static const char* own_paste(void* user) { (void)user; return own_clip_used ? own_clip : NULL; }
static kiln_screen* clip_screen;
static void clip_content(void* user) { (void)user; clip_screen = kiln_remember_screen(KILN_HERE); }
static void clip_root(void* user) {
    (void)user;
    kiln_with_clipboard_by(KILN_HERE, (kiln_fn_text){ .call = own_copy }, (kiln_fn_to_opt_text){ .call = own_paste }, (kiln_fn){ .call = clip_content });
}

KILN_TEST(CTest_asksTheContentsClipboard) {
    own_clip_used = false;
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_set_content(t, (kiln_fn){ .call = clip_root });
    KILN_CHECK(!kiln_screen_can_paste(clip_screen));
    kiln_screen_copy(clip_screen, "mine", NULL);
    KILN_CHECK(kiln_screen_can_paste(clip_screen));
    KILN_CHECK(!strcmp(kiln_clip_text(kiln_screen_paste(clip_screen)), "mine"));
    kiln_test_close(t);
}

typedef struct heard { kiln_state_text *key, *dial, *dropped, *pad; } heard;
static heard hears;
static kiln_focus_requester* hears_focus;
static bool on_key(void* user, const kiln_key_event* e) {
    (void)user;
    if (e->type != KILN_KEY_EVENT_TYPE_KEY_DOWN || e->key_code != 31) return false;   /* C */
    kiln_state_text_set(hears.key, e->meta_state & 0x1000 ? "copy" : "c");
    return true;
}
static bool on_dial(void* user, const kiln_rotary_scroll_event* e) {
    (void)user;
    char text[40];
    snprintf(text, sizeof text, "%.0f", (double)e->vertical_scroll_pixels);
    kiln_state_text_set(hears.dial, text);
    return true;
}
static bool before_keyboard(void* user, const kiln_key_event* e) {
    (void)user;
    if (e->key_code != 4) return false;   /* Back */
    kiln_state_text_set(hears.key, "before the keyboard");
    return true;
}
static void on_receive(void* user, kiln_received_content* c) {
    (void)user;
    const char* text = kiln_received_content_text(c, 0);
    const char* uri = kiln_received_content_uri(c, 0);
    kiln_state_text_set(hears.dropped, !kiln_received_content_has(c, text ? "text/plain" : "image/*") ? "of no type" : text ? text : uri ? uri : "?");
    kiln_received_content_take(c, 0);
}
static bool on_pad(void* user, kiln_indirect_pointer_event_type type, const kiln_pointer_sample_list* pad) {
    (void)user; (void)type;
    if (pad->count && pad->items[0].pad_axis == KILN_TOUCH_PAD_AXIS_Y && pad->items[0].position.y > 200) kiln_state_text_set(hears.pad, "down");
    return true;
}
static void hearing(void* user) {
    (void)user;
    hears = (heard){ kiln_remember_state_text(KILN_HERE, "-"), kiln_remember_state_text(KILN_HERE, "-"),
                     kiln_remember_state_text(KILN_HERE, "-"), kiln_remember_state_text(KILN_HERE, "-") };
    hears_focus = kiln_remember_focus_requester(KILN_HERE);
    kiln_content_receiving receiving;
    kiln_content_receiving_init(&receiving);
    receiving.on_receive = (kiln_fn_received_content){ .call = on_receive };
    kiln_modifier* m = kiln_mod_test_tag(kiln_mod_size(NULL, 100, 100), "ears");
    m = kiln_mod_focus_requester(m, hears_focus);
    m = kiln_mod_on_indirect_pointer_events(m, (kiln_fn_indirect_pointer_event){ .call = on_pad });
    m = kiln_mod_on_key_event(m, (kiln_fn_key_event_to_bool){ .call = on_key }, (kiln_fn_key_event_to_bool){ 0 });
    m = kiln_mod_on_intercept_key_before_soft_keyboard(m, (kiln_fn_key_event_to_bool){ .call = before_keyboard }, (kiln_fn_key_event_to_bool){ 0 });
    m = kiln_mod_on_rotary_scroll_event(m, (kiln_fn_rotary_scroll_event_to_bool){ .call = on_dial }, (kiln_fn_rotary_scroll_event_to_bool){ 0 });
    m = kiln_mod_receive_content(m, &receiving);
    kiln_spacer(KILN_HERE, kiln_mod_focusable(m, true));
}

KILN_TEST(CTest_keysDialsDropsAndPads) {
    kiln_test_options o;
    kiln_test_options_init(&o);
    o.density = 2;
    kiln_test* t = kiln_test_open(&o);
    kiln_test_set_content(t, (kiln_fn){ .call = hearing });
    kiln_test_node* ears = kiln_test_tag(t, "ears");
    kiln_test_set_on_failure(t, (kiln_fn_text){ .call = remember_failure });
    KILN_CHECK(!kiln_test_node_rotate(ears, 0, 30) && strstr(failure, "focus"));
    kiln_test_set_on_failure(t, (kiln_fn_text){ 0 });
    kiln_focus_requester_request(hears_focus);
    KILN_CHECK(kiln_test_node_press_key(ears, 31, 0));
    KILN_CHECK(strcmp(kiln_state_text_value(hears.key), "c") == 0);
    KILN_CHECK(kiln_test_node_press_key(ears, 31, 0x1000));
    KILN_CHECK(strcmp(kiln_state_text_value(hears.key), "copy") == 0);
    KILN_CHECK(kiln_test_node_press_key(ears, 4, 0));
    KILN_CHECK(strcmp(kiln_state_text_value(hears.key), "before the keyboard") == 0);
    KILN_CHECK(kiln_test_node_rotate(ears, 0, 30));
    KILN_CHECK(strcmp(kiln_state_text_value(hears.dial), "60") == 0);
    KILN_CHECK(kiln_test_node_drop(ears, "text/plain", "words", NULL));
    KILN_CHECK(strcmp(kiln_state_text_value(hears.dropped), "words") == 0);
    KILN_CHECK(kiln_test_node_drop(ears, "image/png", NULL, "content://picture"));
    KILN_CHECK(strcmp(kiln_state_text_value(hears.dropped), "content://picture") == 0);
    KILN_CHECK(kiln_test_swipe_pad(t, KILN_TOUCH_PAD_AXIS_Y, (kiln_int_size){ 400, 250 }, (kiln_offset){ 100, 40 }, (kiln_offset){ 100, 220 }));
    KILN_CHECK(strcmp(kiln_state_text_value(hears.pad), "down") == 0);
    kiln_test_close(t);
}

static int64_t wait_ms;
static void ask_outside(void* user) {
    (void)user;
    wait_ms = kiln_recommended_timeout_ms(4000, true, true, true);
    kiln_report_drawn();
    kiln_m3_color_scheme colors;
    kiln_m3_color_scheme_init(&colors);
    kiln_m3_material_theme_color_scheme(KILN_HERE, &colors);
    kiln_state_i64* count = kiln_remember_state_i64(KILN_HERE, 5);
    kiln_state_i64_set(count, kiln_state_i64_value(count) + 1);
    kiln_m3_text(KILN_HERE, "Nowhere", NULL, NULL);
    ++*(int*)user;
}
static void asks_outside(void* user) { kiln_m3_button(KILN_HERE, (kiln_fn){ .call = ask_outside, .user = user }, NULL, NULL, (kiln_fn){ .call = add }); }

/* What is for content only says so in a click, and nothing falls over. */
KILN_TEST(CTest_contentCallsInAClickAreRefused) {
    int clicks = 0;
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_set_content(t, (kiln_fn){ .call = asks_outside, .user = &clicks });
    KILN_CHECK(kiln_test_node_click(kiln_test_text(t, "Add")));
    KILN_CHECK(clicks == 1 && wait_ms == 0);
    KILN_CHECK(!kiln_test_node_exists(kiln_test_text(t, "Nowhere")));
    kiln_test_close(t);
}
