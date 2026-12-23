/* Tests of an app's screens, from C (Rust: the crate's `test` feature, `kiln::test`; C++ and kiln++:
 * kiln/test/ComposeUiTest.h). A test shows content in a window of its own, which nobody sees, finds
 * what is there as a screen reader does, acts on it and checks what comes of it:
 *
 *     KILN_TEST(counts_presses) {
 *         kiln_test* t = kiln_test_open(NULL);
 *         kiln_test_set_content(t, (kiln_fn){ .call = counter });
 *         kiln_test_node_click(kiln_test_text(t, "Add"));
 *         KILN_CHECK(kiln_test_node_exists(kiln_test_text(t, "Pressed 1 time")));
 *         kiln_test_close(t);
 *     }
 *
 * An app's tests are the C and C++ files in tests/, beside its CMakeLists.txt; `kiln test` runs them. Each call
 * first waits for the screen to settle: recomposition, layout and animations. What another thread
 * works on, a database or the network, is waited for with kiln_test_node_wait or kiln_test_wait_until. */
#ifndef KILN_TEST_H
#define KILN_TEST_H

#include <kiln/kiln_base.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kiln_test kiln_test;
/* What to look for: it is looked up again at each call. Lent until the test is closed. */
typedef struct kiln_test_node kiln_test_node;

typedef struct kiln_test_options {
    size_t size;
    kiln_dp_size window;    /* a phone's: 412 x 915 */
    float density;          /* pixels in a dp: 1 */
    float font_scale;       /* 1 */
} kiln_test_options;
KILN_API void kiln_test_options_init_sized(kiln_test_options* o, size_t size);
KILN_INLINE void kiln_test_options_init(kiln_test_options* o) { kiln_test_options_init_sized(o, sizeof(*o)); }

/* One test at a time, and all of it on one thread. options NULL: the defaults. On the desktop the app's folders
 * (kiln_files_dir ...) are empty ones, gone when it closes. */
KILN_API kiln_test* kiln_test_open(const kiln_test_options* options);
KILN_API void kiln_test_close(kiln_test* t);
/* Once for each test. */
KILN_API void kiln_test_set_content(kiln_test* t, kiln_fn content);
/* Told what went wrong, by each call that returns false. Without one it is printed and the running KILN_TEST fails. */
KILN_API void kiln_test_set_on_failure(kiln_test* t, kiln_fn_text on_failure);
/* What is on screen, as text, for a message or to look at. Lent until the next call. */
KILN_API const char* kiln_test_tree(kiln_test* t);

/* The app's web requests get this answer, and no request leaves the computer from the first of these on: others fail
 * as they do without a connection. An address that ends in * is for all that start so. status 0: this one fails too. */
KILN_API void kiln_test_answer(kiln_test* t, const char* address, int32_t status, const void* body, size_t size);

/* What the app's players play at this address (or all that start so, with * at the end): silence as long as this, by the
 * clock of the test. What has no sound here fails as without a connection. */
KILN_API void kiln_test_sound(kiln_test* t, const char* address, int64_t duration_ms);

/* The app lacks this permission until it asks for it; this is what the user answers. It holds all others. */
KILN_API void kiln_test_permission(kiln_test* t, const char* permission, bool granted);
/* What the user picks from now on, as addresses (file:///...): files, pictures, a folder, or where something is saved.
 * Until then, and with none, they go back without. */
KILN_API void kiln_test_picks(kiln_test* t, const char* const* uris, size_t count);

/* --- Time --- */
/* Animations run to their end by themselves, unless the clock is stopped; then only kiln_test_advance moves it. */
KILN_API void kiln_test_set_clock_stopped(kiln_test* t, bool stopped);
KILN_API bool kiln_test_advance(kiln_test* t, int64_t ms);
/* Real time, for what another thread does. */
KILN_API bool kiln_test_wait_until(kiln_test* t, kiln_fn_to_bool condition, int64_t timeout_ms);

/* --- Finding --- */
/* The text or label it has, all of it or a part. A button has the text inside it. */
KILN_API kiln_test_node* kiln_test_text(kiln_test* t, const char* text);
KILN_API kiln_test_node* kiln_test_text_part(kiln_test* t, const char* part);
KILN_API kiln_test_node* kiln_test_content_description(kiln_test* t, const char* description);
/* kiln_mod_test_tag. Also inside what is one to a screen reader, such as a button. */
KILN_API kiln_test_node* kiln_test_tag(kiln_test* t, const char* tag);
/* Of several, the one at index from the top; and only those inside another. */
KILN_API kiln_test_node* kiln_test_node_at(kiln_test_node* n, int32_t index);
KILN_API kiln_test_node* kiln_test_node_inside(kiln_test_node* n, kiln_test_node* outer);

/* --- Reading. Nothing fails here: what is not there has no text and is not enabled. --- */
KILN_API int32_t kiln_test_node_count(kiln_test_node* n);
KILN_API bool kiln_test_node_exists(kiln_test_node* n);
/* In the window, and not scrolled away. */
KILN_API bool kiln_test_node_is_shown(kiln_test_node* n);
KILN_API bool kiln_test_node_is_enabled(kiln_test_node* n);
KILN_API bool kiln_test_node_is_on(kiln_test_node* n);
KILN_API bool kiln_test_node_is_selected(kiln_test_node* n);
KILN_API bool kiln_test_node_is_focused(kiln_test_node* n);
/* Its texts, with ", " between them; what is typed, of a text field. NULL: not there. Lent until the next call. */
KILN_API const char* kiln_test_node_content(kiln_test_node* n);
/* In dp, from the window's corner. */
KILN_API kiln_rect kiln_test_node_bounds(kiln_test_node* n);

/* --- Acting. False when it cannot: it is not there, there are several, or it does not take that. --- */
KILN_API bool kiln_test_node_click(kiln_test_node* n);
KILN_API bool kiln_test_node_long_click(kiln_test_node* n);
/* A finger's way across it, in dp; what is beneath scrolls or is dragged. */
KILN_API bool kiln_test_node_swipe(kiln_test_node* n, float dx, float dy);
/* Scrolls what it is in until it shows. */
KILN_API bool kiln_test_node_scroll_to(kiln_test_node* n);
/* A lazy list or grid (the node itself), to an item that may not be there yet. */
KILN_API bool kiln_test_node_scroll_to_index(kiln_test_node* n, int32_t index);
/* Types at the cursor, or puts this in place of all there is. */
KILN_API bool kiln_test_node_type(kiln_test_node* n, const char* text);
KILN_API bool kiln_test_node_set_text(kiln_test_node* n, const char* text);
/* The keyboard's action key, which the field names with ime_action: Search, Done, ... */
KILN_API bool kiln_test_node_submit(kiln_test_node* n);
/* Presses a key and lets it go, for what has the focus: one of Android's AKEYCODE_* numbers, with the AMETA_* that are
 * held (Shift 0x1, Alt 0x2, Ctrl 0x1000). */
KILN_API bool kiln_test_node_press_key(kiln_test_node* n, int32_t key_code, uint32_t meta_state);
/* Turns a watch's dial, for what has the focus: how far that scrolls, in dp. */
KILN_API bool kiln_test_node_rotate(kiln_test_node* n, float dx, float dy);
/* Drops this text on it, or what is at this address (the other is NULL). */
KILN_API bool kiln_test_node_drop(kiln_test_node* n, const char* mime_type, const char* text, const char* uri);
/* A finger's way across a touch pad beside the screen, of this size and in its own pixels, for what has the focus. */
KILN_API bool kiln_test_swipe_pad(kiln_test* t, kiln_touch_pad_axis axis, kiln_int_size pad, kiln_offset from, kiln_offset to);
/* Until it is there, or no longer is: real time, up to timeout_ms. */
KILN_API bool kiln_test_node_wait(kiln_test_node* n, int64_t timeout_ms);
KILN_API bool kiln_test_node_wait_gone(kiln_test_node* n, int64_t timeout_ms);

/* --- The tests of a program that kiln_add_app or kiln_test_main makes --- */
KILN_API void kiln_test_add(const char* name, void (*run)(void));
KILN_API bool kiln_test_check(bool good, const char* what, const char* file, int32_t line);
#ifdef __cplusplus
}
#endif

#define KILN_TEST(name)                                                                         \
    static void name(void);                                                                     \
    __attribute__((constructor)) static void name##_add(void) { kiln_test_add(#name, name); }   \
    static void name(void)
#define KILN_CHECK(condition) kiln_test_check((condition), #condition, __FILE__, __LINE__)

#endif
