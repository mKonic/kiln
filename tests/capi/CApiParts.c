/* Navigation, the database, paging, constraint layouts and view models from C: CApiPartsTests.cpp
 * composes and checks them. */
#include <kiln/kiln_constraint.h>
#include <kiln/kiln_db.h>
#include <kiln/kiln_nav.h>
#include <kiln/kiln_paging.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char parts_log[1024];
static void note(const char* what) {
    const size_t n = strlen(parts_log);
    snprintf(parts_log + n, sizeof parts_log - n, "%s;", what);
}
static void tagged(const char* tag, kiln_modifier* m) { kiln_spacer(kiln_key_str(tag), kiln_mod_test_tag(m, tag)); }

/* --- Navigation and a view model --- */
kiln_nav_controller* parts_nav;

static int64_t make_model(void* user, kiln_saved_texts* saved) {
    (void)user;
    note(kiln_saved_texts_get(saved, "draft") ? "restored" : "made");
    kiln_saved_texts_set(saved, "draft", "x");
    return 7;
}
static void clear_model(void* user, int64_t model) { (void)user; note(model == 7 ? "cleared" : "?"); }
static void home(void* user, kiln_nav_entry* e) {
    (void)user;
    const char* result = kiln_nav_entry_result(e, "picked");
    char tag[64];
    snprintf(tag, sizeof tag, "home %s", result ? result : "-");
    tagged(tag, kiln_mod_size(NULL, 10, 10));
}
static void note_screen(void* user, kiln_nav_entry* e) {
    (void)user;
    kiln_fn_saved_texts_to_long make = { make_model, NULL, NULL };
    kiln_fn_long clear = { clear_model, NULL, NULL };
    const int64_t model = kiln_remember_view_model(KILN_HERE, "note", make, clear);
    char tag[64];
    snprintf(tag, sizeof tag, "note %lld %s %lld", (long long)kiln_nav_entry_get_long(e, "id", -1), kiln_nav_entry_get_text(e, "tab", "?"), (long long)model);
    tagged(tag, kiln_mod_size(NULL, 10, 10));
}
static void destinations(void* user, kiln_nav_graph* g) {
    (void)user;
    kiln_nav_fn_entry h = { home, NULL, NULL }, n = { note_screen, NULL, NULL };
    kiln_nav_graph_composable(g, "home", h, NULL);
    kiln_nav_argument args[2];
    kiln_nav_argument_init(&args[0]);
    kiln_nav_argument_init(&args[1]);
    args[0].name = "id";
    args[0].type = KILN_NAV_TYPE_LONG;
    args[1].name = "tab";
    args[1].default_value = "text";
    kiln_nav_destination_options o;
    kiln_nav_destination_options_init(&o);
    o.arguments = args;
    o.arguments_count = 2;
    const char* links[] = { "https://example.com/note/{id}" };
    o.deep_links = links;
    o.deep_links_count = 1;
    kiln_nav_graph_composable(g, "note/{id}?tab={tab}", n, &o);
}
void parts_navigation(void* user) {
    (void)user;
    parts_nav = kiln_nav_remember_controller(KILN_HERE);
    kiln_nav_fn_graph d = { destinations, NULL, NULL };
    kiln_nav_host(KILN_HERE, parts_nav, "home", d, NULL, NULL);
}

/* --- The database --- */
kiln_db_database* parts_db;
static int live_works;
static void works_drop(void* user) { (void)user; __atomic_sub_fetch(&live_works, 1, __ATOMIC_SEQ_CST); }
int parts_live_works(void) { return __atomic_load_n(&live_works, __ATOMIC_SEQ_CST); }
static kiln_db_fn_connection work(void (*f)(void*, kiln_db_connection*), void* user) {
    kiln_db_fn_connection w = { f, user, works_drop };
    __atomic_add_fetch(&live_works, 1, __ATOMIC_SEQ_CST);
    return w;
}
static void create(void* user, kiln_db_connection* c) { (void)user; kiln_db_connection_execute(c, "CREATE TABLE note (id INTEGER PRIMARY KEY, title TEXT NOT NULL)"); }
static void insert(void* user, kiln_db_connection* c) {
    kiln_db_statement* s = kiln_db_connection_prepare(c, "INSERT INTO note (title) VALUES (?)");
    kiln_db_statement_bind_text(s, 1, (const char*)user);
    kiln_db_statement_step(s);
}
static void insert_and_fail(void* user, kiln_db_connection* c) {
    insert(user, c);
    kiln_db_connection_execute(c, "INSERT INTO nowhere VALUES (1)");
}
static char titles[256];
static void read_titles(void* user, kiln_db_connection* c) {
    (void)user;
    titles[0] = 0;
    kiln_db_statement* s = kiln_db_connection_prepare(c, "SELECT title FROM note ORDER BY id");
    while (kiln_db_statement_step(s)) {
        strncat(titles, kiln_db_statement_get_text(s, 0), sizeof titles - strlen(titles) - 2);
        strcat(titles, ",");
    }
}
static void wrote(void* user, const char* error) { (void)user; note(*error ? "failed" : "wrote"); }
static void show_titles(void* user, const char* error) { (void)user; note(*error ? error : titles); }
void parts_open_database(void) {
    kiln_db_options o;
    kiln_db_options_init(&o);
    o.on_create = work(create, NULL);
    parts_db = kiln_db_open(&o);
}
void parts_insert(const char* title, bool fail) {
    kiln_fn_str done = { wrote, NULL, NULL };
    kiln_db_database_write(parts_db, work(fail ? insert_and_fail : insert, (void*)title), done);
}
void parts_observe(void* user) {
    (void)user;
    static const char* const tables[] = { "note" };
    kiln_fn_str show = { show_titles, NULL, NULL };
    kiln_db_observe(KILN_HERE, parts_db, tables, 1, kiln_key_int(0), work(read_titles, NULL), show);
}

/* --- Paging --- */
kiln_paging_items* parts_items;
int parts_live_items;
static void drop_item(void* user) { (void)user; parts_live_items--; }
static void load(void* user, kiln_paging_load* l) {
    (void)user;
    const char* key = kiln_paging_load_key(l);
    const int page = key ? atoi(key) : 0;
    if (page == 2) { note("page 2 failed once"); kiln_paging_load_fail(l, "no network"); return; }
    for (int i = 0; i < 10; i++) {
        kiln_fn drop = { drop_item, NULL, NULL };
        parts_live_items++;
        kiln_paging_load_add(l, page * 10 + i + 1, drop);
    }
    char next[16];
    snprintf(next, sizeof next, "%d", page + 1);
    kiln_paging_load_finish(l, NULL, next, -1, -1);
}
static kiln_key row_key(void* user, int32_t i) { (void)user; return kiln_key_int(kiln_paging_items_peek(parts_items, i)); }
static void row(void* user, int32_t i) {
    (void)user;
    char tag[32];
    snprintf(tag, sizeof tag, "row %lld", (long long)kiln_paging_items_get(parts_items, i));
    tagged(tag, kiln_mod_size(NULL, 100, 40));
}
static void rows(void* user, kiln_lazy_scope* s) {
    (void)user;
    kiln_fn_item_key keys = { row_key, NULL, NULL };
    kiln_fn_int content = { row, NULL, NULL };
    kiln_lazy_items(s, kiln_paging_items_count(parts_items), content, keys);
}
kiln_lazy_list_state* parts_list;
void parts_paging(void* user) {
    (void)user;
    kiln_paging_config c;
    kiln_paging_config_init(&c);
    c.page_size = 10;
    c.initial_load_size = 10;
    kiln_paging_fn_load l = { load, NULL, NULL };
    parts_items = kiln_paging_remember_items(KILN_HERE, &c, l, NULL, kiln_key_int(0));
    parts_list = kiln_remember_lazy_list_state(KILN_HERE, 0, 0);
    kiln_fn_lazy content = { rows, NULL, NULL };
    kiln_lazy_column(KILN_HERE, kiln_mod_size(NULL, 100, 200), parts_list, NULL, content);
}

/* --- Constraint layout --- */
static void item_a(void* user, kiln_constraint_item* i) {
    (void)user;
    kiln_constraint_item_link(i, KILN_CONSTRAINT_EDGE_START, "margin", KILN_CONSTRAINT_EDGE_START, 0, 0);
    kiln_constraint_item_link(i, KILN_CONSTRAINT_EDGE_TOP, "parent", KILN_CONSTRAINT_EDGE_TOP, 10, 0);
}
static void item_b(void* user, kiln_constraint_item* i) {
    (void)user;
    kiln_constraint_item_link(i, KILN_CONSTRAINT_EDGE_START, "side", KILN_CONSTRAINT_EDGE_END, 5, 0);
    kiln_constraint_item_link(i, KILN_CONSTRAINT_EDGE_TOP, "a", KILN_CONSTRAINT_EDGE_BOTTOM, 0, 0);
    kiln_constraint_item_link(i, KILN_CONSTRAINT_EDGE_END, "parent", KILN_CONSTRAINT_EDGE_END, 0, 0);
    kiln_constraint_size fill;
    kiln_constraint_size_init(&fill);
    fill.kind = KILN_CONSTRAINT_SIZE_KIND_FILL_TO_CONSTRAINTS;
    kiln_constraint_item_width(i, &fill);
}
static void describe(void* user, kiln_constraint_scope* c) {
    (void)user;
    kiln_constraint_scope_guideline(c, "margin", KILN_CONSTRAINT_EDGE_START, 20);
    kiln_constraint_fn_item a = { item_a, NULL, NULL }, b = { item_b, NULL, NULL };
    kiln_constraint_scope_constrain(c, "a", a);
    static const char* const both[] = { "a" };
    kiln_constraint_scope_barrier(c, "side", KILN_CONSTRAINT_EDGE_END, both, 1, 0);
    kiln_constraint_scope_constrain(c, "b", b);
}
static void constrained(void* user) {
    (void)user;
    tagged("ca", kiln_mod_size(kiln_mod_layout_id(NULL, "a"), 40, 30));
    tagged("cb", kiln_mod_height(kiln_mod_layout_id(NULL, "b"), 10));
}
void parts_constraint(void* user) {
    (void)user;
    kiln_constraint_fn_scope d = { describe, NULL, NULL };
    kiln_constraint_set* set = kiln_constraint_remember_set(KILN_HERE, d, kiln_key_int(0));
    kiln_constraint_layout(KILN_HERE, set, kiln_mod_size(NULL, 200, 200), KILN_FN(constrained, NULL), NULL);
}
