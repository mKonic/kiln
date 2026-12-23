/* kiln C ABI: the app entry point, composition (keys, state, effects), modifiers, shapes, text
 * styles and foundation's layouts, text, images, lazy lists and pagers. Material 3 is in
 * kiln_m3.h. The rules:
 *
 * - No C++ types or exceptions cross this boundary. A call that fails logs and does nothing.
 * - Composable calls (layouts, components, remember, effects) are valid only inside a content
 *   callback, on the main thread. Each takes a kiln_key first: KILN_HERE, or a key of your own in
 *   loops. The call gets its own keyed group, so a call under a condition never takes another
 *   call's remembered state.
 *   So are the calls that ask where the content is or how it looks: kiln_current_*, kiln_window_size,
 *   kiln_window_is_focused, kiln_system_is_*, kiln_preview_is_active, kiln_report_drawn*,
 *   kiln_recommended_timeout_ms, kiln_m3_material_theme_* and the colours, shapes and text styles
 *   of kiln_m3.h. For a click or a timer, ask in the content and let the callback keep the answer.
 *   Outside content they log "called outside content" and give zeros or NULL.
 * - Structs passed in start with `size_t size`. Options structs have `<name>_init(&o)`, which sets
 *   `size` and kiln's defaults; a zeroed struct is not valid. `_init` gives `_init_sized` the size the
 *   struct has in the program that is compiled, so a newer library writes no more than that. A NULL options pointer means the
 *   defaults.
 * - Callbacks are kiln_fn* structs { call, user, drop }. kiln owns them from the call that takes
 *   them and calls drop(user) once, when it no longer needs the callback. call == NULL: absent.
 * - Strings are UTF-8 and copied.
 * - What a call gives is lent: modifiers, shapes, text styles, animation specs, images, text and
 *   strings live until the callback of the app's that is running returns; made in content, until that
 *   content has run again or gone, so content inside it can use them.
 *   kiln_mod_clip(m, kiln_shape_rounded(8)) needs nothing more. `_keep` makes one that stays, and
 *   `_free` gives that back. On a thread of your own, or in a long loop, put the calls between
 *   kiln_pool_begin and kiln_pool_end.
 * - What `_new` makes is the app's until its `_free`; what `_open` opens stays open for good or
 *   until its `_close`. What kiln_remember_* gives lives as long as its call stays in the content. */
#ifndef KILN_H
#define KILN_H

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define KILN_API __declspec(dllexport)
#else
#define KILN_API __attribute__((visibility("default")))
#endif

/* A struct literal in C and C++. */
#ifdef __cplusplus
#define KILN_LITERAL_(T) T
#else
#define KILN_LITERAL_(T) (T)
#endif

/* A function in a header, compiled into the program that includes it. */
#ifdef __cplusplus
#define KILN_INLINE inline
#else
#define KILN_INLINE static inline
#endif

#define KILN_ABI_VERSION 1
/* The ABI version this library implements; a newer header against an older library fails here. */
KILN_API int kiln_abi_version(void);

/* ---------------------------------------------------------------------------------------------
 * App and frame (M0 immediate drawing; still the way to draw without a composition)
 * ------------------------------------------------------------------------------------------- */

typedef struct kiln_app kiln_app;            /* owned by kiln for the life of the process */
typedef struct kiln_frame kiln_frame;        /* valid only inside on_frame */
typedef struct kiln_paragraph kiln_paragraph; /* owned by the caller: kiln_paragraph_free */

typedef struct kiln_app_callbacks {
    size_t size;      /* sizeof(kiln_app_callbacks) */
    void* user;
    /* Called once per frame while the app is visible and a frame was requested.
     * time_seconds is the vsync time of the frame. */
    void (*on_frame)(void* user, kiln_frame* frame, double time_seconds);
} kiln_app_callbacks;

/* The app's entry point, provided by the app's shared library and called once on the main
 * thread before the first frame. */
void kiln_main(kiln_app* app);

KILN_API void kiln_app_set_callbacks(kiln_app* app, const kiln_app_callbacks* callbacks);
KILN_API void kiln_app_request_frame(kiln_app* app);
/* Pixels per dp, and the font scale the user chose (sp = dp * font_scale, nonlinear above 1.3
 * on Android 14+: use kiln_paragraph_new's size in sp rather than multiplying yourself). */
KILN_API float kiln_app_density(const kiln_app* app);
KILN_API float kiln_app_font_scale(const kiln_app* app);

/* Frame drawing. Coordinates are framebuffer pixels, +y down; colours are 0xAARRGGBB. */
KILN_API void kiln_frame_size(const kiln_frame* frame, float* width, float* height);
KILN_API void kiln_frame_clear(kiln_frame* frame, uint32_t argb);
KILN_API void kiln_frame_fill_rect(kiln_frame* frame, float x, float y, float w, float h,
                                   uint32_t argb, float corner_radius);
KILN_API void kiln_frame_draw_paragraph(kiln_frame* frame, const kiln_paragraph* paragraph,
                                        float x, float y, uint32_t argb);

/* Text. Lays out UTF-8 text at size_sp wrapped to width_px with the platform's line breaker. */
KILN_API kiln_paragraph* kiln_paragraph_new(kiln_app* app, const char* utf8, float size_sp,
                                          float width_px);
KILN_API float kiln_paragraph_width(const kiln_paragraph* paragraph);
KILN_API float kiln_paragraph_height(const kiln_paragraph* paragraph);
KILN_API int kiln_paragraph_line_count(const kiln_paragraph* paragraph);
KILN_API void kiln_paragraph_free(kiln_paragraph* paragraph);

/* ---------------------------------------------------------------------------------------------
 * Values
 * ------------------------------------------------------------------------------------------- */

/* Colours: 0 is unspecified (the component's default), KILN_ARGB(0xAARRGGBB) otherwise. */
typedef uint64_t kiln_color;
#define KILN_COLOR_UNSPECIFIED ((kiln_color)0)
#define KILN_ARGB(argb) ((kiln_color)(0x100000000ull | (uint32_t)(argb)))

/* Dp and sp are floats; NaN where Compose has Dp.Unspecified / TextUnit.Unspecified. */
#define KILN_DP_UNSPECIFIED ((float)NAN)
#define KILN_SP_UNSPECIFIED ((float)NAN)

typedef struct kiln_opt_bool { bool set; bool value; } kiln_opt_bool;
typedef struct kiln_opt_int { bool set; int32_t value; } kiln_opt_int;
typedef struct kiln_opt_float { bool set; float value; } kiln_opt_float;
typedef struct kiln_opt_i64 { bool set; int64_t value; } kiln_opt_i64;
typedef struct kiln_opt_f64 { bool set; double value; } kiln_opt_f64;

/* Alignment in a box: biases from -1 (start / top) to 1 (end / bottom). absolute: from the left to the
 * right, whichever way the text runs. */
typedef struct kiln_alignment { float horizontal, vertical; bool absolute; } kiln_alignment;
#define KILN_ALIGN_ABSOLUTE(horizontal, vertical) (KILN_LITERAL_(kiln_alignment){ (horizontal), (vertical), true })
#define KILN_ALIGN_TOP_START (KILN_LITERAL_(kiln_alignment){ -1, -1, false })
#define KILN_ALIGN_TOP_CENTER (KILN_LITERAL_(kiln_alignment){ 0, -1, false })
#define KILN_ALIGN_TOP_END (KILN_LITERAL_(kiln_alignment){ 1, -1, false })
#define KILN_ALIGN_CENTER_START (KILN_LITERAL_(kiln_alignment){ -1, 0, false })
#define KILN_ALIGN_CENTER (KILN_LITERAL_(kiln_alignment){ 0, 0, false })
#define KILN_ALIGN_CENTER_END (KILN_LITERAL_(kiln_alignment){ 1, 0, false })
#define KILN_ALIGN_BOTTOM_START (KILN_LITERAL_(kiln_alignment){ -1, 1, false })
#define KILN_ALIGN_BOTTOM_CENTER (KILN_LITERAL_(kiln_alignment){ 0, 1, false })
#define KILN_ALIGN_BOTTOM_END (KILN_LITERAL_(kiln_alignment){ 1, 1, false })
/* One-axis alignment (a Row's vertical, a Column's horizontal): a bias from -1 to 1. */
#define KILN_ALIGN_START (-1.0f)
#define KILN_ALIGN_MIDDLE 0.0f
#define KILN_ALIGN_END 1.0f

typedef enum kiln_arrangement_kind {
    KILN_ARRANGE_START, KILN_ARRANGE_END, KILN_ARRANGE_CENTER, KILN_ARRANGE_SPACE_EVENLY,
    KILN_ARRANGE_SPACE_BETWEEN, KILN_ARRANGE_SPACE_AROUND,
    KILN_ARRANGE_SPACED_BY,       /* `spacing` dp between children, then `align_bias` */
    KILN_ARRANGE_AUTO             /* the layout's default (lazy grids: top/start, bottom/end when
                                     reversed); elsewhere start */
} kiln_arrangement_kind;
struct kiln_arrangement_rule;   /* named here first: older Clangs lose the const below in bindings otherwise */
typedef struct kiln_arrangement {
    kiln_arrangement_kind kind;
    float spacing;       /* KILN_ARRANGE_SPACED_BY */
    float align_bias;    /* KILN_ARRANGE_SPACED_BY: where leftover space goes; NaN: start */
    bool absolute;       /* from the left to the right, whichever way the text runs */
    const struct kiln_arrangement_rule* rule;   /* one of your own (kiln_arrangement_by) instead of `kind` */
} kiln_arrangement;
/* Places children of these sizes in `total`, px: writes each one's start to `positions`. rtl: for a row, whether
 * the text runs from the right. */
typedef struct kiln_fn_arrange {
    void (*call)(void* user, int32_t total, const int32_t* sizes, int32_t count, bool rtl, int32_t* positions);
    void* user; void (*drop)(void* user);
} kiln_fn_arrange;
/* An arrangement of your own; spacing: dp the layout keeps between children besides. Valid until the content
 * callback returns. */
KILN_API kiln_arrangement kiln_arrangement_by(float spacing, kiln_fn_arrange place);

typedef struct kiln_padding { float start, top, end, bottom; } kiln_padding;
typedef struct kiln_border_stroke { float width; kiln_color color; } kiln_border_stroke;
typedef struct kiln_dp_size { float width, height; } kiln_dp_size;
typedef struct kiln_dp_offset { float x, y; } kiln_dp_offset;
typedef struct kiln_int_size { int32_t width, height; } kiln_int_size;
typedef struct kiln_int_offset { int32_t x, y; } kiln_int_offset;
typedef struct kiln_rect { float left, top, right, bottom; } kiln_rect;
/* Of a text, in UTF-16 units; a selection dragged backwards has its start after its end. */
typedef struct kiln_text_range { int32_t start, end; } kiln_text_range;
typedef struct kiln_offset { float x, y; } kiln_offset;   /* px */
typedef struct kiln_size { float width, height; } kiln_size;   /* px */
/* A corner's size: dp + px + percent of the shape's smaller side. */
typedef struct kiln_corner_size { float dp, px, percent; } kiln_corner_size;
typedef enum kiln_text_unit_type { KILN_TEXT_UNIT_UNSPECIFIED, KILN_TEXT_UNIT_SP, KILN_TEXT_UNIT_EM } kiln_text_unit_type;
typedef struct kiln_text_unit { float value; kiln_text_unit_type type; } kiln_text_unit;

/* ---------------------------------------------------------------------------------------------
 * Callbacks
 * ------------------------------------------------------------------------------------------- */

typedef struct kiln_fn { void (*call)(void* user); void* user; void (*drop)(void* user); } kiln_fn;
typedef struct kiln_fn_bool { void (*call)(void* user, bool value); void* user; void (*drop)(void* user); } kiln_fn_bool;
typedef struct kiln_fn_int { void (*call)(void* user, int32_t value); void* user; void (*drop)(void* user); } kiln_fn_int;
typedef struct kiln_fn_float { void (*call)(void* user, float value); void* user; void (*drop)(void* user); } kiln_fn_float;
typedef struct kiln_fn_size { void (*call)(void* user, kiln_int_size size); void* user; void (*drop)(void* user); } kiln_fn_size;
typedef struct kiln_fn_text { void (*call)(void* user, const char* utf8); void* user; void (*drop)(void* user); } kiln_fn_text;

/* A callback made of a function and a pointer only (no drop). */
#define KILN_FN(fn, user) (KILN_LITERAL_(kiln_fn){ (fn), (user), NULL })

/* ---------------------------------------------------------------------------------------------
 * Keys
 * ------------------------------------------------------------------------------------------- */

/* Where a composable call is, or an explicit identity. */
typedef struct kiln_key { uint64_t value; bool explicit_key; } kiln_key;

static inline uint64_t kiln_key_hash_text(const char* s) {
    uint64_t h = 0xcbf29ce484222325ull;   /* FNV-1a */
    while (s && *s) { h ^= (unsigned char)*s++; h *= 0x100000001b3ull; }
    return h;
}
/* The call site: file, line and column (0 where the language has none). Hot reload takes the parts
 * apart again, so other languages must make their keys the same way. */
static inline kiln_key kiln_key_at(const char* file, uint32_t line, uint32_t column) {
    kiln_key k = { (kiln_key_hash_text(file) ^ ((uint64_t)line << 20) ^ ((uint64_t)column << 1)) | 1u, false };
    return k;
}
static inline kiln_key kiln_key_i64(int64_t v) {
    kiln_key k = { (uint64_t)v * 0x9E3779B97F4A7C15ull + 1, true };
    return k;
}
static inline kiln_key kiln_key_text(const char* s) { kiln_key k = { kiln_key_hash_text(s) | 1u, true }; return k; }
/* The number a kiln_key_i64 key was made of: what crossfade's and animated_content's callbacks show. */
static inline int64_t kiln_key_to_i64(kiln_key k) { return (int64_t)((k.value - 1) * 0xF1DE83E19937733Dull); }
/* The key of a call at this line. Two calls on one line need kiln_key_i64 or kiln_key_text. */
#define KILN_HERE kiln_key_at(__FILE__, __LINE__, 0)

/* ---------------------------------------------------------------------------------------------
 * Content
 * ------------------------------------------------------------------------------------------- */

/* The app's declarative content, composed into the window. Replaces earlier content. */
/* Callbacks that several headers have, named by what they get. */
typedef struct kiln_fn_text_bool { void (*call)(void* user, const char* a0, bool a1); void* user; void (*drop)(void* user); } kiln_fn_text_bool;
typedef struct kiln_fn_int_text { void (*call)(void* user, int32_t a0, const char* a1); void* user; void (*drop)(void* user); } kiln_fn_int_text;
KILN_API void kiln_app_set_content(kiln_app* app, kiln_fn content);

/* A keyed group around content (Compose's key(k) { }): calls inside get their own identity. */
KILN_API void kiln_group(kiln_key key, kiln_fn content);

/* ---------------------------------------------------------------------------------------------
 * State. Reading a state inside content subscribes the calling group: setting it recomposes
 * what read it. Setting is allowed from any callback on the main thread.
 * ------------------------------------------------------------------------------------------- */

typedef struct kiln_state_i64 kiln_state_i64;
typedef struct kiln_state_f64 kiln_state_f64;
typedef struct kiln_state_text kiln_state_text;

/* remember { mutableStateOf(initial) }. The *_saveable forms survive the activity being
 * recreated (rememberSaveable). */
KILN_API kiln_state_i64* kiln_remember_state_i64(kiln_key key, int64_t initial);
KILN_API kiln_state_f64* kiln_remember_state_f64(kiln_key key, double initial);
KILN_API kiln_state_text* kiln_remember_state_text(kiln_key key, const char* initial);
KILN_API kiln_state_i64* kiln_remember_saveable_i64(kiln_key key, int64_t initial);
KILN_API kiln_state_f64* kiln_remember_saveable_f64(kiln_key key, double initial);
KILN_API kiln_state_text* kiln_remember_saveable_text(kiln_key key, const char* initial);

/* A state kept outside content, for the whole app or an object of yours: free it when nothing shows
 * it any more. Content that reads one runs again when it changes. */
KILN_API kiln_state_i64* kiln_state_i64_new(int64_t initial);
KILN_API void kiln_state_i64_free(kiln_state_i64* state);
KILN_API kiln_state_f64* kiln_state_f64_new(double initial);
KILN_API void kiln_state_f64_free(kiln_state_f64* state);
KILN_API kiln_state_text* kiln_state_text_new(const char* initial);
KILN_API void kiln_state_text_free(kiln_state_text* state);

KILN_API int64_t kiln_state_i64_value(const kiln_state_i64* state);
KILN_API void kiln_state_i64_set(kiln_state_i64* state, int64_t value);
KILN_API double kiln_state_f64_value(const kiln_state_f64* state);
KILN_API void kiln_state_f64_set(kiln_state_f64* state, double value);
KILN_API const char* kiln_state_text_value(const kiln_state_text* state);
KILN_API void kiln_state_text_set(kiln_state_text* state, const char* value);

/* remember(keys) { init() }: a value of your own, made on first composition (and again when
 * `keys` change), dropped with drop(value) when the call leaves or the keys change. Not
 * observable; keep observable values in states. */
typedef struct kiln_remember_init {
    void* (*call)(void* user);
    void* user;
    void (*drop_value)(void* value);
} kiln_remember_init;
KILN_API void* kiln_remember(kiln_key key, const uint64_t* keys, size_t key_count, kiln_remember_init init);

/* A value of your own for all the content inside, such as the app's theme (a CompositionLocal). Make
 * the local once, as the app starts. Content that asks for its value runs again when it is another:
 * equals(a, b) says whether two are the same (NULL: only when they are the same pointer), and
 * drop(value), which may be NULL, frees one that is no longer used.
 * kiln_local_current returns NULL where no value was given. */
typedef struct kiln_local kiln_local;
typedef struct kiln_local_value {
    void* value;
    bool (*equals)(const void* a, const void* b);
    void (*drop)(void* value);
} kiln_local_value;
KILN_API kiln_local* kiln_local_new(void);
KILN_API void kiln_with_local(kiln_key key, kiln_local* local, kiln_local_value value, kiln_fn content);
KILN_API void* kiln_local_current(const kiln_local* local);

/* An interaction source (pressed, hovered, focused, dragged), for components that take one. */
typedef struct kiln_interaction_source kiln_interaction_source;
KILN_API kiln_interaction_source* kiln_remember_interaction_source(kiln_key key);
KILN_API bool kiln_interaction_source_is_pressed(const kiln_interaction_source* source);   /* observes */
KILN_API bool kiln_interaction_source_is_hovered(const kiln_interaction_source* source);
KILN_API bool kiln_interaction_source_is_focused(const kiln_interaction_source* source);
KILN_API bool kiln_interaction_source_is_dragged(const kiln_interaction_source* source);

/* ---------------------------------------------------------------------------------------------
 * Effects
 * ------------------------------------------------------------------------------------------- */

/* SideEffect: runs after every successful composition of this call. */
KILN_API void kiln_side_effect(kiln_key key, kiln_fn effect);

/* DisposableEffect(keys): effect runs when the call enters (and when keys change); the
 * kiln_fn it returns runs when the call leaves (or before the effect runs again). */
typedef struct kiln_fn_effect { kiln_fn (*call)(void* user); void* user; void (*drop)(void* user); } kiln_fn_effect;
KILN_API void kiln_disposable_effect(kiln_key key, const uint64_t* keys, size_t key_count, kiln_fn_effect effect);

/* BackHandler: on_back runs for the back gesture, button or key while enabled, instead of what is
 * outside this call. The last composed enabled handler wins. */
KILN_API void kiln_back_handler(kiln_key key, bool enabled, kiln_fn on_back);

/* LaunchedEffect(keys): an asynchronous task tied to the call, cancelled when the call leaves
 * or keys change. `start` runs first; a step continues the task by asking for its next step
 * with kiln_task_delay / kiln_task_next_frame before it returns. The task ends after a step
 * that asks for none. A cancelled task's pending steps are dropped without being called. */
typedef struct kiln_task kiln_task;
typedef struct kiln_fn_task { void (*call)(void* user, kiln_task* task); void* user; void (*drop)(void* user); } kiln_fn_task;
typedef struct kiln_fn_task_frame { void (*call)(void* user, kiln_task* task, int64_t frame_time_ns); void* user; void (*drop)(void* user); } kiln_fn_task_frame;
KILN_API void kiln_launched_effect(kiln_key key, const uint64_t* keys, size_t key_count, kiln_fn_task start);
KILN_API void kiln_task_delay(kiln_task* task, int64_t ms, kiln_fn_task next);
KILN_API void kiln_task_next_frame(kiln_task* task, kiln_fn_task_frame next);

/* Equal or higher priority replaces a running mutation; a lower priority does not start. */
typedef enum kiln_mutate_priority {
    KILN_MUTATE_PRIORITY_DEFAULT = 0,
    KILN_MUTATE_PRIORITY_USER_INPUT = 1,
    KILN_MUTATE_PRIORITY_PREVENT_USER_INPUT = 2,
} kiln_mutate_priority;
/* Only during a step of a scoped scroll or drag task, respectively. Outside the matching
 * scope these are no-ops. Scroll returns the distance actually consumed, in pixels. */
KILN_API float kiln_task_scroll_by(kiln_task* task, float pixels);
KILN_API void kiln_task_drag_by(kiln_task* task, float pixels);

/* What kiln lends between these two is given back at the second, not when the callback returns.
 * They nest, and both belong on one thread. Text from kiln on a thread of your own, outside a pool,
 * lasts until the next text there; other things until the thread ends. */
KILN_API void kiln_pool_begin(void);
KILN_API void kiln_pool_end(void);

/* ---------------------------------------------------------------------------------------------
 * Shapes, text styles, animation specs, images
 * ------------------------------------------------------------------------------------------- */

typedef struct kiln_shape kiln_shape;
KILN_API kiln_shape* kiln_shape_rectangle(void);
KILN_API kiln_shape* kiln_shape_circle(void);
KILN_API kiln_shape* kiln_shape_rounded(float radius_dp);
KILN_API kiln_shape* kiln_shape_rounded_percent(float percent);
KILN_API kiln_shape* kiln_shape_rounded_corners(float top_start, float top_end, float bottom_end, float bottom_start);
KILN_API kiln_shape* kiln_shape_cut(float size_dp);
KILN_API kiln_shape* kiln_shape_cut_corners(float top_start, float top_end, float bottom_end, float bottom_start);
/* The same with corners that stay where they are when the text runs right to left. */
KILN_API kiln_shape* kiln_shape_rounded_absolute(float top_left, float top_right, float bottom_right, float bottom_left);
KILN_API kiln_shape* kiln_shape_cut_absolute(float top_left, float top_right, float bottom_right, float bottom_left);
KILN_API kiln_shape* kiln_shape_keep(const kiln_shape* shape);
KILN_API void kiln_shape_free(kiln_shape* shape);

typedef enum kiln_text_align {
    KILN_TEXT_ALIGN_UNSPECIFIED, KILN_TEXT_ALIGN_LEFT, KILN_TEXT_ALIGN_RIGHT, KILN_TEXT_ALIGN_CENTER,
    KILN_TEXT_ALIGN_JUSTIFY, KILN_TEXT_ALIGN_START, KILN_TEXT_ALIGN_END
} kiln_text_align;
typedef enum kiln_text_overflow {
    KILN_TEXT_OVERFLOW_CLIP, KILN_TEXT_OVERFLOW_ELLIPSIS, KILN_TEXT_OVERFLOW_VISIBLE,
    KILN_TEXT_OVERFLOW_START_ELLIPSIS, KILN_TEXT_OVERFLOW_MIDDLE_ELLIPSIS
} kiln_text_overflow;
typedef enum kiln_text_decoration {
    KILN_TEXT_DECORATION_UNSET, KILN_TEXT_DECORATION_NONE, KILN_TEXT_DECORATION_UNDERLINE,
    KILN_TEXT_DECORATION_LINE_THROUGH, KILN_TEXT_DECORATION_BOTH
} kiln_text_decoration;

typedef struct kiln_text_style kiln_text_style;
typedef struct kiln_text_style_options {
    size_t size;
    kiln_color color;
    float font_size_sp;          /* NaN: unset */
    int32_t font_weight;         /* 1..1000; 0: unset */
    kiln_opt_bool italic;
    float letter_spacing_sp;     /* NaN: unset */
    float line_height_sp;        /* NaN: unset */
    kiln_text_align text_align;
    kiln_text_decoration decoration;
    kiln_color background;
    /* What is not set above comes from here: a style of the theme's, or one made of a
     * kiln_text_style_details (kiln_base.h: fonts, gradients, shadows ...). The new style keeps nothing of it but its values. */
    const kiln_text_style* base;
} kiln_text_style_options;
KILN_API void kiln_text_style_options_init_sized(kiln_text_style_options* s, size_t size);
KILN_INLINE void kiln_text_style_options_init(kiln_text_style_options* s) { kiln_text_style_options_init_sized(s, sizeof(*s)); }
KILN_API kiln_text_style* kiln_text_style_of(const kiln_text_style_options* options);
/* base.merge(other): other's set fields win. */
KILN_API kiln_text_style* kiln_text_style_merge(const kiln_text_style* base, const kiln_text_style* other);
KILN_API kiln_text_style* kiln_text_style_keep(const kiln_text_style* style);
KILN_API void kiln_text_style_free(kiln_text_style* style);

typedef enum kiln_easing {
    KILN_EASING_FAST_OUT_SLOW_IN, KILN_EASING_LINEAR_OUT_SLOW_IN, KILN_EASING_FAST_OUT_LINEAR_IN,
    KILN_EASING_LINEAR
} kiln_easing;
typedef struct kiln_anim_spec kiln_anim_spec;
/* spring(dampingRatio, stiffness): NaN takes Compose's default (no bounce, medium stiffness). */
KILN_API kiln_anim_spec* kiln_anim_spring(float damping_ratio, float stiffness);
KILN_API kiln_anim_spec* kiln_anim_tween(int32_t duration_ms, int32_t delay_ms, kiln_easing easing);
KILN_API kiln_anim_spec* kiln_anim_spec_keep(const kiln_anim_spec* spec);
KILN_API void kiln_anim_spec_free(kiln_anim_spec* spec);

typedef struct kiln_image_bitmap kiln_image_bitmap;
/* PNG / JPEG / WebP bytes, or an app asset (assets/ in the APK, next to the binary on the
 * host). NULL when it cannot be decoded. */
KILN_API kiln_image_bitmap* kiln_image_bitmap_decode(const uint8_t* bytes, size_t length);
KILN_API kiln_image_bitmap* kiln_image_bitmap_from_asset(const char* path);
/* Unpremultiplied 0xAARRGGBB pixels, row by row. */
KILN_API kiln_image_bitmap* kiln_image_bitmap_from_pixels(int32_t width, int32_t height, const uint32_t* argb);
KILN_API int32_t kiln_image_bitmap_width(const kiln_image_bitmap* bitmap);
KILN_API int32_t kiln_image_bitmap_height(const kiln_image_bitmap* bitmap);
KILN_API kiln_image_bitmap* kiln_image_bitmap_keep(const kiln_image_bitmap* bitmap);
KILN_API void kiln_image_bitmap_free(kiln_image_bitmap* bitmap);

/* Rounded polygons (MaterialShapes' shapes): as a shape to clip or fill with. */
typedef struct kiln_rounded_polygon kiln_rounded_polygon;
KILN_API kiln_shape* kiln_shape_polygon(const kiln_rounded_polygon* polygon, int32_t start_angle_degrees);
KILN_API kiln_rounded_polygon* kiln_rounded_polygon_keep(const kiln_rounded_polygon* polygon);
KILN_API void kiln_rounded_polygon_free(kiln_rounded_polygon* polygon);

/* Window insets: the system's (by type) or fixed ones, combined per side. */
typedef enum kiln_window_insets_type {
    KILN_INSETS_NONE, KILN_INSETS_SYSTEM_BARS, KILN_INSETS_STATUS_BARS, KILN_INSETS_NAVIGATION_BARS,
    KILN_INSETS_CAPTION_BAR, KILN_INSETS_IME, KILN_INSETS_DISPLAY_CUTOUT, KILN_INSETS_SAFE_DRAWING,
    KILN_INSETS_SAFE_GESTURES, KILN_INSETS_SAFE_CONTENT, KILN_INSETS_SYSTEM_GESTURES,
    KILN_INSETS_MANDATORY_SYSTEM_GESTURES, KILN_INSETS_TAPPABLE_ELEMENT, KILN_INSETS_WATERFALL
} kiln_window_insets_type;
/* Sides for kiln_window_insets_only (WindowInsetsSides). */
#define KILN_SIDES_START 0x09u
#define KILN_SIDES_END 0x06u
#define KILN_SIDES_TOP 0x10u
#define KILN_SIDES_BOTTOM 0x20u
#define KILN_SIDES_LEFT 0x0Au
#define KILN_SIDES_RIGHT 0x05u
#define KILN_SIDES_HORIZONTAL (KILN_SIDES_LEFT | KILN_SIDES_RIGHT)
#define KILN_SIDES_VERTICAL (KILN_SIDES_TOP | KILN_SIDES_BOTTOM)
typedef struct kiln_window_insets kiln_window_insets;
KILN_API kiln_window_insets* kiln_window_insets_of(kiln_window_insets_type type);
KILN_API kiln_window_insets* kiln_window_insets_fixed(float left, float top, float right, float bottom);
KILN_API kiln_window_insets* kiln_window_insets_union(const kiln_window_insets* a, const kiln_window_insets* b);
KILN_API kiln_window_insets* kiln_window_insets_add(const kiln_window_insets* a, const kiln_window_insets* b);
KILN_API kiln_window_insets* kiln_window_insets_exclude(const kiln_window_insets* a, const kiln_window_insets* b);
KILN_API kiln_window_insets* kiln_window_insets_only(const kiln_window_insets* insets, uint32_t sides);
KILN_API kiln_window_insets* kiln_window_insets_keep(const kiln_window_insets* insets);
KILN_API void kiln_window_insets_free(kiln_window_insets* insets);

/* Vector images (icons): SVG path data in a viewport, filled black. Icons tint them. */
typedef struct kiln_image_vector kiln_image_vector;
KILN_API kiln_image_vector* kiln_image_vector_from_paths(float default_width_dp, float default_height_dp,
                                                         float viewport_width, float viewport_height,
                                                         const char* const* path_data, size_t path_count, bool auto_mirror);
/* An SVG document, as a design tool exports it. NULL, with the reason logged, for what kiln cannot
 * draw: text, pictures, masks, filters and patterns. */
KILN_API kiln_image_vector* kiln_image_vector_from_svg(const char* svg, bool auto_mirror);
/* An icon of kiln_icons.h (KILN_ICON_SEARCH), of the app's icons/ folder (R_icon_logo, kiln_res_c.h)
 * or any SVG document. It lasts as long as the app and is not released. */
KILN_API const kiln_image_vector* kiln_icon_vector(const char* icon);
KILN_API kiln_image_vector* kiln_image_vector_keep(const kiln_image_vector* vector);
KILN_API void kiln_image_vector_free(kiln_image_vector* vector);

/* Intents: the activity's launch intent (a deep link, a share) and the ones it receives while
 * running. An intent is valid during the call or callback that gives it. Strings are NULL when
 * absent. */
typedef struct kiln_intent kiln_intent;
typedef struct kiln_fn_intent { void (*call)(void* user, const kiln_intent* intent); void* user; void (*drop)(void* user); } kiln_fn_intent;
KILN_API const kiln_intent* kiln_activity_intent(void);   /* NULL off Android */
KILN_API const char* kiln_intent_action(const kiln_intent* intent);
KILN_API const char* kiln_intent_data(const kiln_intent* intent);
KILN_API const char* kiln_intent_mime_type(const kiln_intent* intent);
KILN_API int32_t kiln_intent_flags(const kiln_intent* intent);
/* A string (or URI, such as EXTRA_STREAM) extra. */
KILN_API const char* kiln_intent_extra_text(const kiln_intent* intent, const char* name);
KILN_API bool kiln_intent_has_extra(const kiln_intent* intent, const char* name);
/* A number, or a flag as 0 or 1; `fallback` when it is neither. */
KILN_API int64_t kiln_intent_extra_i64(const kiln_intent* intent, const char* name, int64_t fallback);
/* A list of strings or URIs: up to `capacity` of them into `items`; how many there are comes back. */
KILN_API size_t kiln_intent_extra_texts(const kiln_intent* intent, const char* name, const char** items, size_t capacity);
KILN_API size_t kiln_intent_clip_uri_count(const kiln_intent* intent);
KILN_API const char* kiln_intent_clip_uri_at(const kiln_intent* intent, size_t index);
/* OnNewIntent: on_new_intent gets each intent the activity receives while this is composed. */
KILN_API void kiln_on_new_intent(kiln_key key, kiln_fn_intent on_new_intent);

/* Content from pickers, shares and other apps: content:// URIs (file paths and file:// URIs
 * too, and on the desktop). Safe from any thread, so large reads can run off the main thread. */
/* openFileDescriptor: a descriptor the caller closes (close(2)); mode "r", "w", "wt", "wa",
 * "rw". -1 when the URI cannot be opened. */
KILN_API int kiln_content_open_fd(const char* uri, const char* mode);
/* OpenableColumns' display name and size (-1 unknown) and getType; NULL when unknown. */
KILN_API const char* kiln_content_display_name(const char* uri);
KILN_API int64_t kiln_content_size(const char* uri);
KILN_API const char* kiln_content_type(const char* uri);
/* The whole content (kiln_content_free), or NULL. */
KILN_API uint8_t* kiln_content_read(const char* uri, size_t* length);
KILN_API void kiln_content_free(uint8_t* bytes);
/* Writes all of bytes (mode "wt" replaces, "wa" appends). */
KILN_API bool kiln_content_write(const char* uri, const uint8_t* bytes, size_t length, const char* mode);
/* takePersistableUriPermission / releasePersistableUriPermission. */
KILN_API bool kiln_content_take_persistable(const char* uri, bool read, bool write);
KILN_API bool kiln_content_release_persistable(const char* uri, bool read, bool write);

/* The app's private directories (Context.getFilesDir, getCacheDir, getNoBackupFilesDir; on the
 * desktop under $XDG_DATA_HOME and $XDG_CACHE_HOME), created on first use. No trailing slash. */
KILN_API const char* kiln_files_dir(void);
KILN_API const char* kiln_cache_dir(void);
KILN_API const char* kiln_no_backup_files_dir(void);
/* Context.getDatabasePath(name): where a database file goes (its directory exists). SQLite is
 * built with kiln: link kiln_sqlite (the AAR's kiln_sqlite3 module) and include sqlite3.h. */
KILN_API const char* kiln_database_path(const char* name);

/* Opening links. False when nothing could be shown. kiln_permission_should_explain: the user turned
 * the permission down before (Activity.shouldShowRequestPermissionRationale). */
KILN_API bool kiln_uri_open(const char* uri);
/* A content:// URI for a file in the app's folders, to share (FileProvider.getUriForFile);
 * display_name may be NULL. NULL for a file outside them. Valid until the next call. */
KILN_API const char* kiln_file_uri(const char* path, const char* display_name);
/* The app's own language (AppCompatDelegate.setApplicationLocales): comma-separated BCP 47 tags,
 * most preferred first; "" or NULL follows the system again. The get is valid until the next call. */
KILN_API void kiln_application_set_locales(const char* language_tags);
KILN_API const char* kiln_application_locales(void);
/* The app's own light / dark choice (AppCompatDelegate.setDefaultNightMode), not stored: set it
 * as the app starts. */
typedef enum kiln_night_mode {
    KILN_NIGHT_MODE_FOLLOW_SYSTEM = -1,
    KILN_NIGHT_MODE_AUTO_TIME = 0,      /* dark from sunset to sunrise */
    KILN_NIGHT_MODE_NO = 1,
    KILN_NIGHT_MODE_YES = 2,
    KILN_NIGHT_MODE_AUTO_BATTERY = 3,   /* dark while battery saver is on */
} kiln_night_mode;
KILN_API void kiln_application_set_night_mode(kiln_night_mode mode);
KILN_API kiln_night_mode kiln_application_night_mode(void);
/* isSystemInDarkTheme: whether the app shows in dark colours now; content that asks runs again
 * when it changes. */
KILN_API bool kiln_system_is_in_dark_theme(void);
KILN_API bool kiln_permission_should_explain(const char* permission);
/* ContextCompat.checkSelfPermission: whether the app holds the permission now. */
KILN_API bool kiln_permission_is_granted(const char* permission);

/* Alarms at a wall-clock time (alarm::Schedule, AlarmManager): the handler registered under the
 * alarm's name runs on the main thread when it goes off, in a process started for it if the app
 * was not running, so register handlers as the library loads (as workers). Scheduling a name
 * again replaces its alarm. Exact kinds need android.permission.SCHEDULE_EXACT_ALARM (see
 * kiln_alarm_can_schedule_exact); alarms are set again after a reboot with
 * android.permission.RECEIVE_BOOT_COMPLETED. kiln_alarm_schedule: false when refused. */
typedef enum kiln_alarm_kind {
    KILN_ALARM_EXACT_WHILE_IDLE, KILN_ALARM_EXACT, KILN_ALARM_ALARM_CLOCK,
    KILN_ALARM_INEXACT, KILN_ALARM_INEXACT_WHILE_IDLE, KILN_ALARM_WINDOW,
} kiln_alarm_kind;
typedef struct kiln_alarm {
    const char* name;
    int64_t trigger_at_ms;             /* ms since the epoch (UTC) */
    kiln_alarm_kind kind;
    int64_t window_length_ms;          /* KILN_ALARM_WINDOW */
    const char* payload;               /* may be NULL */
    const char* show_uri;              /* KILN_ALARM_ALARM_CLOCK: opened from the status bar; may be NULL */
} kiln_alarm;
typedef struct kiln_fn_alarm { void (*call)(void* user, const char* name, const char* payload, int64_t trigger_at_ms); void* user; void (*drop)(void* user); } kiln_fn_alarm;
KILN_API void kiln_alarm_register_handler(const char* name, kiln_fn_alarm handler);
KILN_API bool kiln_alarm_schedule(const kiln_alarm* alarm);
KILN_API void kiln_alarm_cancel(const char* name);
KILN_API bool kiln_alarm_is_pending(const char* name);
KILN_API bool kiln_alarm_can_schedule_exact(void);
KILN_API void kiln_alarm_open_exact_settings(void);

/* Vibration patterns (VibrationEffect; needs android.permission.VIBRATE). */
KILN_API bool kiln_vibration_start_waveform(const int64_t* timings_ms, const int32_t* amplitudes, size_t count, int32_t repeat);
KILN_API bool kiln_vibration_start_predefined(int32_t effect);
KILN_API void kiln_vibration_cancel(void);

/* The launch splash screen (kiln.toml's [splash]) stays until the first frame is on
 * screen, and while this is set (core-splashscreen's setKeepOnScreenCondition). */
KILN_API void kiln_splash_screen_keep(bool keep);

/* Runs fn once on the main thread, soon and in the order given; from any thread. It is how a camera
 * frame, a sound or work of the app's own sets a state. A remembered state goes away with its
 * content: use one of kiln_state_*_new where fn may run after that. */
KILN_API void kiln_post(kiln_fn fn);
/* Runs `work` on one of kiln's background threads, as for reading a file or a long text, then `done` on
 * the main thread. Call it from the main thread. The number is for kiln_background_stop: `done` does not
 * run any more, as when the content whose states it sets goes; `work` that has started still ends.
 * `done` is dropped on the main thread, `work` on either. */
KILN_API int64_t kiln_background_start(kiln_fn work, kiln_fn done);
KILN_API void kiln_background_stop(int64_t id);
/* A task of the app's own, from outside content or to outlive it: like kiln_launched_effect's, it goes on
 * for as long as each step asks for a next one, also with no screen up. The number is for kiln_task_stop,
 * which ends it, also from a step. On the main thread. */
KILN_API int64_t kiln_task_start(kiln_fn_task start);
KILN_API void kiln_task_stop(int64_t id);

/* Logging: logcat on Android (android.util.Log priorities: 2 verbose, 3 debug, 4 info, 5 warn,
 * 6 error; below info only for tags enabled with setprop log.tag.<tag>), stderr elsewhere. */
typedef enum kiln_log_level { KILN_LOG_VERBOSE = 2, KILN_LOG_DEBUG, KILN_LOG_INFO, KILN_LOG_WARN, KILN_LOG_ERROR } kiln_log_level;
KILN_API void kiln_log(kiln_log_level level, const char* tag, const char* message);
KILN_API bool kiln_log_is_enabled(kiln_log_level level, const char* tag);

/* System trace sections (Perfetto, systrace; ATrace on Android): begin and end nest on one
 * thread; a counter plots a value. Cheap when no trace is being recorded. */
KILN_API void kiln_trace_begin(const char* name);
KILN_API void kiln_trace_end(void);
KILN_API void kiln_trace_counter(const char* name, int64_t value);
/* Whether a trace is being recorded. */
KILN_API bool kiln_trace_is_enabled(void);
/* A section that may end on another thread; the cookie tells those of one name apart. */
KILN_API void kiln_trace_async_begin(const char* name, int32_t cookie);
KILN_API void kiln_trace_async_end(const char* name, int32_t cookie);

/* The orientation the app asks for (ActivityInfo.SCREEN_ORIENTATION_*). */
KILN_API void kiln_window_set_orientation(int32_t orientation);

/* App resources (the app's Android res/ folder) by name: on Android the app's
 * Resources, on the desktop the tables built from the same folder. Read inside content they
 * follow the configuration (locale, night mode). Strings are valid until the next call on this
 * thread that returns a string; NULL / false when the app has no such resource. */
typedef enum kiln_format_arg_kind { KILN_FORMAT_TEXT, KILN_FORMAT_INT, KILN_FORMAT_F64 } kiln_format_arg_kind;
typedef struct kiln_format_arg { kiln_format_arg_kind kind; const char* s; int64_t i; double d; } kiln_format_arg;
#define KILN_FORMAT_S(x) (KILN_LITERAL_(kiln_format_arg){ KILN_FORMAT_TEXT, (x), 0, 0 })
#define KILN_FORMAT_I(x) (KILN_LITERAL_(kiln_format_arg){ KILN_FORMAT_INT, NULL, (int64_t)(x), 0 })
#define KILN_FORMAT_D(x) (KILN_LITERAL_(kiln_format_arg){ KILN_FORMAT_F64, NULL, 0, (double)(x) })
/* stringResource(id, args): String.format(locale, ...) with the args (count 0: as written). */
KILN_API const char* kiln_string_resource(const char* name, const kiln_format_arg* args, size_t count);
/* pluralStringResource(id, quantity, args). */
KILN_API const char* kiln_plural_string_resource(const char* name, int32_t quantity, const kiln_format_arg* args, size_t count);
/* String.format in a language (NULL or empty: the user's), with its digits and separators:
 * "%s has %,d notes", "%2$s". Never NULL. */
KILN_API const char* kiln_text_format(const char* pattern, const kiln_format_arg* args, size_t count, const char* language);
/* An item of a string array (NULL past its end). */
KILN_API const char* kiln_string_array_resource_at(const char* name, size_t index);
KILN_API size_t kiln_string_array_resource_count(const char* name);
/* An item of an integer array (0 past its end). */
KILN_API int32_t kiln_int_array_resource_at(const char* name, size_t index);
KILN_API size_t kiln_int_array_resource_count(const char* name);
KILN_API bool kiln_color_resource(const char* name, kiln_color* out);
KILN_API bool kiln_dimension_resource(const char* name, float* out_dp);
KILN_API bool kiln_int_resource(const char* name, int32_t* out);
KILN_API bool kiln_bool_resource(const char* name, bool* out);
/* A drawable: vector drawables as images, bitmaps decoded. */
KILN_API kiln_image_vector* kiln_vector_resource(const char* name);
KILN_API kiln_image_bitmap* kiln_image_resource(const char* name);

/* ---------------------------------------------------------------------------------------------
 * Modifiers. Each call returns `m` followed by one element; m == NULL starts an empty chain.
 * ------------------------------------------------------------------------------------------- */

typedef struct kiln_modifier kiln_modifier;
typedef struct kiln_scroll_state kiln_scroll_state;

KILN_API kiln_modifier* kiln_mod_then(kiln_modifier* m, const kiln_modifier* other);
/* Size */
KILN_API kiln_modifier* kiln_mod_padding(kiln_modifier* m, float start, float top, float end, float bottom);
KILN_API kiln_modifier* kiln_mod_padding_all(kiln_modifier* m, float all);
KILN_API kiln_modifier* kiln_mod_padding_hv(kiln_modifier* m, float horizontal, float vertical);
KILN_API kiln_modifier* kiln_mod_size(kiln_modifier* m, float width, float height);
KILN_API kiln_modifier* kiln_mod_width(kiln_modifier* m, float width);
KILN_API kiln_modifier* kiln_mod_height(kiln_modifier* m, float height);
KILN_API kiln_modifier* kiln_mod_size_in(kiln_modifier* m, float min_width, float min_height, float max_width, float max_height);
KILN_API kiln_modifier* kiln_mod_required_size(kiln_modifier* m, float width, float height);
KILN_API kiln_modifier* kiln_mod_default_min_size(kiln_modifier* m, float min_width, float min_height);
KILN_API kiln_modifier* kiln_mod_fill_max_width(kiln_modifier* m, float fraction);
KILN_API kiln_modifier* kiln_mod_fill_max_height(kiln_modifier* m, float fraction);
KILN_API kiln_modifier* kiln_mod_fill_max_size(kiln_modifier* m, float fraction);
KILN_API kiln_modifier* kiln_mod_wrap_content_size(kiln_modifier* m, kiln_alignment align);
KILN_API kiln_modifier* kiln_mod_aspect_ratio(kiln_modifier* m, float ratio);
KILN_API kiln_modifier* kiln_mod_offset(kiln_modifier* m, float x, float y);
/* Parent data: weight in a Row / Column, alignment in a Box, Row (vertical bias) or Column
 * (horizontal bias), matchParentSize in a Box. */
KILN_API kiln_modifier* kiln_mod_weight(kiln_modifier* m, float weight, bool fill);
KILN_API kiln_modifier* kiln_mod_align_in_box(kiln_modifier* m, kiln_alignment align);
KILN_API kiln_modifier* kiln_mod_align_in_row(kiln_modifier* m, float vertical_bias);
KILN_API kiln_modifier* kiln_mod_align_in_column(kiln_modifier* m, float horizontal_bias);
KILN_API kiln_modifier* kiln_mod_match_parent_size(kiln_modifier* m);
/* Alignment lines: a layout's lines by address (kiln_first_baseline, a component's lines such
 * as kiln_m3_minimum_interactive_top_alignment_line). Static; never freed. */
typedef struct kiln_alignment_line kiln_alignment_line;
KILN_API const kiln_alignment_line* kiln_first_baseline(void);
KILN_API const kiln_alignment_line* kiln_last_baseline(void);
/* A line of your own, the same one for the same name: a height in the element (horizontal), or a distance
 * from its left. A layout around several that have it takes the last (or, without `last`, the first). */
KILN_API const kiln_alignment_line* kiln_alignment_line_named(const char* name, bool horizontal, bool last);
/* alignBy: a Row / Column child aligns on the line with its siblings that use the same line. */
KILN_API kiln_modifier* kiln_mod_align_by(kiln_modifier* m, const kiln_alignment_line* line);
/* paddingFrom: space so the line sits `before` from the top (start) and `after` from the bottom
 * (end); KILN_DP_UNSPECIFIED for either leaves that side alone. */
KILN_API kiln_modifier* kiln_mod_padding_from(kiln_modifier* m, const kiln_alignment_line* line, float before, float after);
/* Layout coordinates: where an element sits, in px. Valid until the callback that gave them
 * returns (as Compose's, a view read when asked). */
typedef struct kiln_layout_coordinates kiln_layout_coordinates;
typedef struct kiln_fn_layout_coordinates { void (*call)(void* user, const kiln_layout_coordinates* coordinates); void* user; void (*drop)(void* user); } kiln_fn_layout_coordinates;
KILN_API bool kiln_layout_coordinates_is_attached(const kiln_layout_coordinates* c);
KILN_API kiln_int_size kiln_layout_coordinates_size(const kiln_layout_coordinates* c);
KILN_API kiln_offset kiln_layout_coordinates_position_in_root(const kiln_layout_coordinates* c);
KILN_API kiln_rect kiln_layout_coordinates_bounds_in_root(const kiln_layout_coordinates* c);
KILN_API kiln_offset kiln_layout_coordinates_position_in_window(const kiln_layout_coordinates* c);
KILN_API kiln_rect kiln_layout_coordinates_bounds_in_window(const kiln_layout_coordinates* c);
KILN_API kiln_offset kiln_layout_coordinates_position_in_parent(const kiln_layout_coordinates* c);
KILN_API kiln_rect kiln_layout_coordinates_bounds_in_parent(const kiln_layout_coordinates* c);
/* localPositionOf / localBoundingBoxOf: `source`'s point / bounds in c's space. */
KILN_API kiln_offset kiln_layout_coordinates_local_position_of(const kiln_layout_coordinates* c, const kiln_layout_coordinates* source,
                                                               kiln_offset relative_to_source);
KILN_API kiln_rect kiln_layout_coordinates_local_bounding_box_of(const kiln_layout_coordinates* c, const kiln_layout_coordinates* source);
/* onGloballyPositioned (after any move in the window) / onPlaced (when placed in its parent). */
KILN_API kiln_modifier* kiln_mod_on_globally_positioned(kiln_modifier* m, kiln_fn_layout_coordinates on_positioned);
KILN_API kiln_modifier* kiln_mod_on_placed(kiln_modifier* m, kiln_fn_layout_coordinates on_placed);
/* onSizeChanged: px. */
KILN_API kiln_modifier* kiln_mod_on_size_changed(kiln_modifier* m, kiln_fn_size on_size_changed);
/* Window insets */
KILN_API kiln_modifier* kiln_mod_safe_drawing_padding(kiln_modifier* m);
KILN_API kiln_modifier* kiln_mod_system_bars_padding(kiln_modifier* m);
KILN_API kiln_modifier* kiln_mod_ime_padding(kiln_modifier* m);
KILN_API kiln_modifier* kiln_mod_window_insets_padding(kiln_modifier* m, const kiln_window_insets* insets);
/* Drawing. shape NULL: a rectangle. */
KILN_API kiln_modifier* kiln_mod_background(kiln_modifier* m, kiln_color color, const kiln_shape* shape);
KILN_API kiln_modifier* kiln_mod_border(kiln_modifier* m, float width, kiln_color color, const kiln_shape* shape);
KILN_API kiln_modifier* kiln_mod_clip(kiln_modifier* m, const kiln_shape* shape);
KILN_API kiln_modifier* kiln_mod_alpha(kiln_modifier* m, float alpha);
KILN_API kiln_modifier* kiln_mod_rotate(kiln_modifier* m, float degrees);
KILN_API kiln_modifier* kiln_mod_scale(kiln_modifier* m, float scale_x, float scale_y);
KILN_API kiln_modifier* kiln_mod_shadow(kiln_modifier* m, float elevation, const kiln_shape* shape);
KILN_API kiln_modifier* kiln_mod_z_index(kiln_modifier* m, float z_index);
/* Input */
KILN_API kiln_modifier* kiln_mod_clickable(kiln_modifier* m, bool enabled, kiln_fn on_click);
/* Focus. A focus requester moves focus to the focusable after kiln_mod_focus_requester in its
 * chain (or inside it); remembered at the call. */
typedef struct kiln_focus_requester kiln_focus_requester;
KILN_API kiln_focus_requester* kiln_remember_focus_requester(kiln_key key);
KILN_API bool kiln_focus_requester_request(kiln_focus_requester* requester);   /* false: nothing focusable */
KILN_API kiln_modifier* kiln_mod_focus_requester(kiln_modifier* m, kiln_focus_requester* requester);
KILN_API kiln_modifier* kiln_mod_focusable(kiln_modifier* m, bool enabled);
/* on_change gets whether the first focus target after it is focused. */
KILN_API kiln_modifier* kiln_mod_on_focus_changed(kiln_modifier* m, kiln_fn_bool on_change);
/* LocalFocusManager.clearFocus: valid inside content. In a click or another handler: kiln_screen_clear_focus. */
KILN_API void kiln_focus_clear(bool force);
/* Nested scrolling: a connection (a top app bar's scroll behaviour gives one) sees the scrolls of
 * the content below the modified element. */
typedef struct kiln_nested_scroll_connection kiln_nested_scroll_connection;
KILN_API kiln_modifier* kiln_mod_nested_scroll_connection(kiln_modifier* m, const kiln_nested_scroll_connection* connection);
/* rememberNestedScrollInteropConnection: passes the nested scroll of the content below on to the
 * host view's nested-scrolling parents (a CoordinatorLayout's app bar), in View pixels. Without
 * such a parent it consumes nothing. Valid until the content callback returns. */
KILN_API kiln_nested_scroll_connection* kiln_remember_nested_scroll_interop_connection(kiln_key key);
KILN_API kiln_modifier* kiln_mod_vertical_scroll(kiln_modifier* m, kiln_scroll_state* state, bool enabled);
KILN_API kiln_modifier* kiln_mod_horizontal_scroll(kiln_modifier* m, kiln_scroll_state* state, bool enabled);
/* Semantics */
KILN_API kiln_modifier* kiln_mod_test_tag(kiln_modifier* m, const char* tag);
KILN_API kiln_modifier* kiln_mod_content_description(kiln_modifier* m, const char* description);

/* ---------------------------------------------------------------------------------------------
 * Drawing (DrawScope). Coordinates are px in the element's own space, +y down. A draw scope is
 * valid during the callback that gets it.
 * ------------------------------------------------------------------------------------------- */

typedef struct kiln_draw kiln_draw;
typedef struct kiln_fn_draw { void (*call)(void* user, kiln_draw* scope); void* user; void (*drop)(void* user); } kiln_fn_draw;

typedef enum kiln_stroke_cap { KILN_STROKE_CAP_BUTT, KILN_STROKE_CAP_ROUND, KILN_STROKE_CAP_SQUARE } kiln_stroke_cap;
typedef enum kiln_stroke_join { KILN_STROKE_JOIN_MITER, KILN_STROKE_JOIN_ROUND, KILN_STROKE_JOIN_BEVEL } kiln_stroke_join;
/* Stroke(width, miter, cap, join); a NULL style fills. */
typedef struct kiln_draw_style { float width; float miter; kiln_stroke_cap cap; kiln_stroke_join join; } kiln_draw_style;
#define KILN_STROKE(w) (KILN_LITERAL_(kiln_draw_style){ (w), 4.0f, KILN_STROKE_CAP_BUTT, KILN_STROKE_JOIN_MITER })

/* A path, built by the caller (kiln_path_free). */
typedef struct kiln_path kiln_path;
KILN_API kiln_path* kiln_path_new(void);
KILN_API void kiln_path_free(kiln_path* path);
KILN_API void kiln_path_move_to(kiln_path* path, float x, float y);
KILN_API void kiln_path_line_to(kiln_path* path, float x, float y);
KILN_API void kiln_path_quadratic_to(kiln_path* path, float x1, float y1, float x2, float y2);
KILN_API void kiln_path_cubic_to(kiln_path* path, float x1, float y1, float x2, float y2, float x3, float y3);
/* Degrees clockwise from 3 o'clock. */
KILN_API void kiln_path_arc_to(kiln_path* path, kiln_rect oval, float start_angle, float sweep_angle, bool force_move_to);
KILN_API void kiln_path_add_rect(kiln_path* path, kiln_rect rect);
KILN_API void kiln_path_add_oval(kiln_path* path, kiln_rect oval);
KILN_API void kiln_path_add_round_rect(kiln_path* path, kiln_rect rect, float radius);
/* A radius across and one down for each corner. */
KILN_API void kiln_path_add_round_rect_corners(kiln_path* path, kiln_rect rect, kiln_offset top_left, kiln_offset top_right,
                                               kiln_offset bottom_right, kiln_offset bottom_left);
/* A part of its own, joined to nothing. */
KILN_API void kiln_path_add_arc(kiln_path* path, kiln_rect oval, float start_angle, float sweep_angle);
KILN_API void kiln_path_add_path(kiln_path* path, const kiln_path* other, kiln_offset offset);
/* weight 1: a parabola, less: an ellipse, more: a hyperbola. */
KILN_API void kiln_path_conic_to(kiln_path* path, float x1, float y1, float x2, float y2, float weight);
/* From where the path is now. */
KILN_API void kiln_path_relative_move_to(kiln_path* path, float dx, float dy);
KILN_API void kiln_path_relative_line_to(kiln_path* path, float dx, float dy);
KILN_API void kiln_path_relative_quadratic_to(kiln_path* path, float dx1, float dy1, float dx2, float dy2);
KILN_API void kiln_path_relative_cubic_to(kiln_path* path, float dx1, float dy1, float dx2, float dy2, float dx3, float dy3);
KILN_API void kiln_path_close(kiln_path* path);
KILN_API void kiln_path_reset(kiln_path* path);
KILN_API kiln_path* kiln_path_new_copy(const kiln_path* path);
/* The path becomes what the other is, its fill too. */
KILN_API void kiln_path_assign(kiln_path* path, const kiln_path* other);
/* A shape of your own: `build` adds its outline to the empty path, for an element of this size (px). */
typedef struct kiln_fn_shape_path { void (*call)(void* user, kiln_path* path, kiln_size size, bool rtl); void* user; void (*drop)(void* user); } kiln_fn_shape_path;
KILN_API kiln_shape* kiln_shape_path(kiln_fn_shape_path build);
/* The `d` of an SVG path: "M10 10h80v80z". */
KILN_API kiln_path* kiln_path_new_from_svg(const char* data);
/* What counts as inside where the path crosses itself. */
typedef enum kiln_path_fill { KILN_PATH_FILL_NON_ZERO = 0, KILN_PATH_FILL_EVEN_ODD = 1 } kiln_path_fill;
KILN_API void kiln_path_set_fill(kiln_path* path, kiln_path_fill fill);
KILN_API void kiln_path_translate(kiln_path* path, float dx, float dy);
/* x' = a x + c y + e, y' = b x + d y + f. */
KILN_API void kiln_path_transform(kiln_path* path, float a, float b, float c, float d, float e, float f);
/* The path becomes what the two make together; false: it could not be done, and nothing changed. */
typedef enum kiln_path_operation {
    KILN_PATH_OPERATION_DIFFERENCE = 0, KILN_PATH_OPERATION_INTERSECT = 1, KILN_PATH_OPERATION_UNION = 2,
    KILN_PATH_OPERATION_XOR = 3, KILN_PATH_OPERATION_REVERSE_DIFFERENCE = 4,
} kiln_path_operation;
KILN_API bool kiln_path_combine(kiln_path* path, const kiln_path* other, kiln_path_operation operation);
KILN_API bool kiln_path_is_empty(const kiln_path* path);
KILN_API bool kiln_path_is_convex(const kiln_path* path);
/* Around all its points, those that only bend it included. */
KILN_API kiln_rect kiln_path_bounds(const kiln_path* path);

/* Places along a path, by how far along (px). It measures one part (contour) of the path at a time,
 * the first one at first. Of the path as it was. */
typedef struct kiln_path_measure kiln_path_measure;
KILN_API kiln_path_measure* kiln_path_measure_new(const kiln_path* path, bool force_closed);
KILN_API void kiln_path_measure_free(kiln_path_measure* measure);
KILN_API bool kiln_path_measure_next_contour(kiln_path_measure* measure);   /* false: that was the last */
KILN_API float kiln_path_measure_length(const kiln_path_measure* measure);
KILN_API bool kiln_path_measure_is_closed(const kiln_path_measure* measure);
KILN_API kiln_offset kiln_path_measure_position(const kiln_path_measure* measure, float distance);
KILN_API kiln_offset kiln_path_measure_tangent(const kiln_path_measure* measure, float distance);   /* the way it goes there, 1 long */
/* Adds the part between two distances to another path; false: there is none. */
KILN_API bool kiln_path_measure_segment(const kiln_path_measure* measure, float start, float stop, kiln_path* into, bool start_with_move_to);

KILN_API kiln_size kiln_draw_size(const kiln_draw* scope);
KILN_API float kiln_draw_density(const kiln_draw* scope);   /* px per dp */
KILN_API bool kiln_draw_is_rtl(const kiln_draw* scope);
KILN_API void kiln_draw_rect(kiln_draw* scope, kiln_color color, kiln_offset top_left, kiln_size size, const kiln_draw_style* style);
KILN_API void kiln_draw_round_rect(kiln_draw* scope, kiln_color color, kiln_offset top_left, kiln_size size, float corner_radius,
                                   const kiln_draw_style* style);
/* radius < 0: half the smaller side. */
KILN_API void kiln_draw_circle(kiln_draw* scope, kiln_color color, kiln_offset center, float radius, const kiln_draw_style* style);
KILN_API void kiln_draw_oval(kiln_draw* scope, kiln_color color, kiln_offset top_left, kiln_size size, const kiln_draw_style* style);
KILN_API void kiln_draw_arc(kiln_draw* scope, kiln_color color, float start_angle, float sweep_angle, bool use_center,
                            kiln_offset top_left, kiln_size size, const kiln_draw_style* style);
KILN_API void kiln_draw_line(kiln_draw* scope, kiln_color color, kiln_offset start, kiln_offset end, float stroke_width,
                             kiln_stroke_cap cap);
KILN_API void kiln_draw_path(kiln_draw* scope, const kiln_path* path, kiln_color color, const kiln_draw_style* style);
KILN_API void kiln_draw_image(kiln_draw* scope, const kiln_image_bitmap* image, kiln_offset top_left, float alpha);
/* Transform and clip until the matching restore. */
KILN_API void kiln_draw_save(kiln_draw* scope);
KILN_API void kiln_draw_restore(kiln_draw* scope);
KILN_API void kiln_draw_translate(kiln_draw* scope, float dx, float dy);
KILN_API void kiln_draw_rotate(kiln_draw* scope, float degrees, kiln_offset pivot);
KILN_API void kiln_draw_scale(kiln_draw* scope, float sx, float sy, kiln_offset pivot);
KILN_API void kiln_draw_clip_rect(kiln_draw* scope, kiln_rect rect, float corner_radius);
KILN_API void kiln_draw_clip_path(kiln_draw* scope, const kiln_path* path);
KILN_API void kiln_draw_multiply_alpha(kiln_draw* scope, float alpha);
/* drawWithContent's scope: draws what the modifier wraps (nothing in other scopes). */
KILN_API void kiln_draw_content(kiln_draw* scope);

/* drawBehind: under the content. drawWithContent: on_draw draws the content itself
 * (kiln_draw_content), anything before or after it. Canvas: a box that only draws. */
KILN_API kiln_modifier* kiln_mod_draw_behind(kiln_modifier* m, kiln_fn_draw on_draw);
KILN_API kiln_modifier* kiln_mod_draw_with_content(kiln_modifier* m, kiln_fn_draw on_draw);
KILN_API void kiln_canvas(kiln_key key, const kiln_modifier* modifier, kiln_fn_draw on_draw);

/* ---------------------------------------------------------------------------------------------
 * Layouts
 * ------------------------------------------------------------------------------------------- */

/* Custom layouts (Layout, Modifier.layout). Sizes and positions are px; a max of INT32_MAX is
 * unbounded. The scopes, measurables and placeables are valid during the callback that gets
 * them (a placeable also in the place callback of the same measure). */
typedef struct kiln_int_constraints { int32_t min_width, max_width, min_height, max_height; } kiln_int_constraints;
typedef struct kiln_measure kiln_measure;
typedef struct kiln_measurable kiln_measurable;
typedef struct kiln_placeable kiln_placeable;
typedef struct kiln_placement kiln_placement;
typedef struct kiln_measure_result kiln_measure_result;   /* from kiln_measure_layout, returned to kiln */
typedef struct kiln_fn_place { void (*call)(void* user, kiln_placement* scope); void* user; void (*drop)(void* user); } kiln_fn_place;
typedef struct kiln_fn_measure {
    kiln_measure_result* (*call)(void* user, kiln_measure* scope, kiln_measurable* const* measurables, size_t count,
                                 kiln_int_constraints constraints);
    void* user; void (*drop)(void* user);
} kiln_fn_measure;
typedef struct kiln_fn_layout_modifier {
    kiln_measure_result* (*call)(void* user, kiln_measure* scope, kiln_measurable* measurable, kiln_int_constraints constraints);
    void* user; void (*drop)(void* user);
} kiln_fn_layout_modifier;
KILN_API float kiln_measure_density(const kiln_measure* scope);   /* px per dp */
KILN_API bool kiln_measure_is_rtl(const kiln_measure* scope);
/* layout(width, height) { place }: the result to return from the measure callback. */
KILN_API kiln_measure_result* kiln_measure_layout(kiln_measure* scope, int32_t width, int32_t height, kiln_fn_place place);
/* The layout says where a line is in it, or where a ruler is for all inside it, px. Give back the result. */
KILN_API kiln_measure_result* kiln_measure_result_set_line(kiln_measure_result* result, const kiln_alignment_line* line, int32_t position);
typedef struct kiln_ruler kiln_ruler;
KILN_API kiln_measure_result* kiln_measure_result_set_ruler(kiln_measure_result* result, const kiln_ruler* ruler, float position);
/* This measure finds out where all will be; the one after it moves there (kiln_lookahead_layout). */
KILN_API bool kiln_measure_is_looking_ahead(const kiln_measure* scope);
/* Each measurable is measured at most once per measure. */
KILN_API kiln_placeable* kiln_measurable_measure(kiln_measurable* measurable, kiln_int_constraints constraints);
KILN_API int32_t kiln_measurable_min_intrinsic_width(kiln_measurable* measurable, int32_t height);
KILN_API int32_t kiln_measurable_max_intrinsic_width(kiln_measurable* measurable, int32_t height);
KILN_API int32_t kiln_measurable_min_intrinsic_height(kiln_measurable* measurable, int32_t width);
KILN_API int32_t kiln_measurable_max_intrinsic_height(kiln_measurable* measurable, int32_t width);
KILN_API const char* kiln_measurable_layout_id(const kiln_measurable* measurable);   /* kiln_mod_layout_id's, or NULL */
KILN_API float kiln_measurable_layout_float(const kiln_measurable* measurable, const char* name, float fallback);   /* kiln_mod_layout_float's */
KILN_API int32_t kiln_placeable_width(const kiln_placeable* placeable);
KILN_API int32_t kiln_placeable_height(const kiln_placeable* placeable);
/* The line's position from the top-left, or INT32_MIN when the placeable has none. */
KILN_API int32_t kiln_placeable_line(kiln_placeable* placeable, const kiln_alignment_line* line);
KILN_API void kiln_place(kiln_placement* scope, kiln_placeable* placeable, int32_t x, int32_t y);
/* placeRelative: x mirrored in RTL. */
KILN_API void kiln_place_relative(kiln_placement* scope, kiln_placeable* placeable, int32_t x, int32_t y);
/* z: over those with a lower one, whatever their order (0). */
KILN_API void kiln_place_at(kiln_placement* scope, kiln_placeable* placeable, int32_t x, int32_t y, float z);
/* What `place` places is scrolled there: elements that animate their place do not follow it. */
KILN_API void kiln_placement_scrolled(kiln_placement* scope, kiln_fn place);
/* The layout that is placing, or NULL when it is not known yet. Reading it places again when it moves. */
KILN_API const kiln_layout_coordinates* kiln_placement_coordinates(kiln_placement* scope);
/* Rulers: lines a layout gives to everything inside it, however deep, read while placing. A ruler of your
 * own is the same one for the same name; a vertical one is a distance from the left. Never freed. */
KILN_API const kiln_ruler* kiln_ruler_named(const char* name, bool vertical);
/* One edge of the system's insets: side KILN_SIDES_LEFT, _TOP, _RIGHT or _BOTTOM. NULL for KILN_INSETS_NONE. */
KILN_API const kiln_ruler* kiln_window_insets_ruler(kiln_window_insets_type type, uint32_t side);
KILN_API float kiln_placement_ruler(kiln_placement* scope, const kiln_ruler* ruler, float fallback);
/* fitInside: the element takes the room between four rulers (where it has bounded room, else it is centred on
 * it). fitOutside: the room between its bounds and the first of them that leaves some. */
KILN_API kiln_modifier* kiln_mod_fit_inside(kiln_modifier* m, const kiln_ruler* left, const kiln_ruler* top, const kiln_ruler* right, const kiln_ruler* bottom);
KILN_API kiln_modifier* kiln_mod_fit_outside(kiln_modifier* m, const kiln_ruler* left, const kiln_ruler* top, const kiln_ruler* right, const kiln_ruler* bottom);
/* Layout: content's children measured and placed by `measure`. */
KILN_API void kiln_layout(kiln_key key, const kiln_modifier* modifier, kiln_fn_measure measure, kiln_fn content);
KILN_API kiln_modifier* kiln_mod_layout(kiln_modifier* m, kiln_fn_layout_modifier measure);
KILN_API kiln_modifier* kiln_mod_layout_id(kiln_modifier* m, const char* id);

typedef struct kiln_box_options {
    size_t size;
    kiln_alignment content_alignment;   /* top start */
    bool propagate_min_constraints;     /* false */
} kiln_box_options;
KILN_API void kiln_box_options_init_sized(kiln_box_options* s, size_t size);
KILN_INLINE void kiln_box_options_init(kiln_box_options* s) { kiln_box_options_init_sized(s, sizeof(*s)); }
KILN_API void kiln_box(kiln_key key, const kiln_modifier* modifier, const kiln_box_options* options, kiln_fn content);

typedef struct kiln_row_options {
    size_t size;
    kiln_arrangement horizontal_arrangement;   /* start */
    float vertical_alignment;                  /* KILN_ALIGN_START (top) */
} kiln_row_options;
KILN_API void kiln_row_options_init_sized(kiln_row_options* s, size_t size);
KILN_INLINE void kiln_row_options_init(kiln_row_options* s) { kiln_row_options_init_sized(s, sizeof(*s)); }
KILN_API void kiln_row(kiln_key key, const kiln_modifier* modifier, const kiln_row_options* options, kiln_fn content);

typedef struct kiln_column_options {
    size_t size;
    kiln_arrangement vertical_arrangement;     /* top */
    float horizontal_alignment;                /* KILN_ALIGN_START */
} kiln_column_options;
KILN_API void kiln_column_options_init_sized(kiln_column_options* s, size_t size);
KILN_INLINE void kiln_column_options_init(kiln_column_options* s) { kiln_column_options_init_sized(s, sizeof(*s)); }
KILN_API void kiln_column(kiln_key key, const kiln_modifier* modifier, const kiln_column_options* options, kiln_fn content);

KILN_API void kiln_spacer(kiln_key key, const kiln_modifier* modifier);

/* AndroidView: an Android View (a WebView, a map, a RecyclerView) inside kiln content. It is a
 * real View of the window, so touches, focus, the keyboard and accessibility work as for any
 * View, and one that scrolls takes part in nested scrolling with kiln's scrollables around it.
 * The callbacks get the JNIEnv* and jobjects as void*. On a host without Views the element is
 * empty. */
/* factory(env, context): a local reference to a new View for the window's Context. It can run
 * outside a Java call, where FindClass only finds platform classes: load the app's own classes
 * (androidx, a map SDK) with context.getClassLoader().loadClass(name). */
typedef struct kiln_fn_view_factory { void* (*call)(void* user, void* env, void* context); void* user; void (*drop)(void* user); } kiln_fn_view_factory;
typedef struct kiln_fn_view { void (*call)(void* user, void* env, void* view); void* user; void (*drop)(void* user); } kiln_fn_view;
typedef struct kiln_android_view_options {
    kiln_fn_view update;       /* after the View is made and after each recomposition */
    kiln_fn_view on_reset;     /* set: the View is kept with a reused lazy item and reset here */
    kiln_fn_view on_release;   /* the View leaves for good */
    bool ignores_touches;      /* it is only looked at: touches go to what is behind it */
} kiln_android_view_options;
KILN_API void kiln_android_view(kiln_key key, const kiln_modifier* modifier, kiln_fn_view_factory factory, const kiln_android_view_options* options);
/* The same for a View class with a (Context) constructor, such as "android.webkit.WebView". */
KILN_API void kiln_android_view_class(kiln_key key, const kiln_modifier* modifier, const char* class_name, const kiln_android_view_options* options);

/* BoxWithConstraints: content gets the incoming constraints in dp (max may be INFINITY). */
typedef struct kiln_constraints { float min_width, max_width, min_height, max_height; } kiln_constraints;
typedef struct kiln_fn_constraints { void (*call)(void* user, const kiln_constraints* constraints); void* user; void (*drop)(void* user); } kiln_fn_constraints;
KILN_API void kiln_box_with_constraints(kiln_key key, const kiln_modifier* modifier, const kiln_box_options* options,
                                        kiln_fn_constraints content);

/* ---------------------------------------------------------------------------------------------
 * Text and images
 * ------------------------------------------------------------------------------------------- */

/* A text layout (onTextLayout). Offsets are UTF-16 code units (as Compose's), positions px in
 * the text's space. Valid during the callback that gives it; retain it to keep it longer. */
typedef struct kiln_text_layout_result kiln_text_layout_result;
typedef struct kiln_fn_text_layout { void (*call)(void* user, const kiln_text_layout_result* layout); void* user; void (*drop)(void* user); } kiln_fn_text_layout;
KILN_API kiln_text_layout_result* kiln_text_layout_result_keep(const kiln_text_layout_result* layout);
KILN_API void kiln_text_layout_result_free(kiln_text_layout_result* layout);
KILN_API kiln_int_size kiln_text_layout_result_size(const kiln_text_layout_result* layout);
KILN_API float kiln_text_layout_result_first_baseline(const kiln_text_layout_result* layout);
KILN_API float kiln_text_layout_result_last_baseline(const kiln_text_layout_result* layout);
KILN_API bool kiln_text_layout_result_did_overflow_width(const kiln_text_layout_result* layout);
KILN_API bool kiln_text_layout_result_did_overflow_height(const kiln_text_layout_result* layout);
KILN_API bool kiln_text_layout_result_has_visual_overflow(const kiln_text_layout_result* layout);
KILN_API int32_t kiln_text_layout_result_line_count(const kiln_text_layout_result* layout);
KILN_API int32_t kiln_text_layout_result_line_start(const kiln_text_layout_result* layout, int32_t line);
/* visible_end: without trailing whitespace. */
KILN_API int32_t kiln_text_layout_result_line_end(const kiln_text_layout_result* layout, int32_t line, bool visible_end);
KILN_API bool kiln_text_layout_result_is_line_ellipsized(const kiln_text_layout_result* layout, int32_t line);
KILN_API float kiln_text_layout_result_line_top(const kiln_text_layout_result* layout, int32_t line);
KILN_API float kiln_text_layout_result_line_bottom(const kiln_text_layout_result* layout, int32_t line);
KILN_API float kiln_text_layout_result_line_baseline(const kiln_text_layout_result* layout, int32_t line);
KILN_API float kiln_text_layout_result_line_left(const kiln_text_layout_result* layout, int32_t line);
KILN_API float kiln_text_layout_result_line_right(const kiln_text_layout_result* layout, int32_t line);
KILN_API int32_t kiln_text_layout_result_line_for_offset(const kiln_text_layout_result* layout, int32_t offset);
KILN_API int32_t kiln_text_layout_result_line_for_y(const kiln_text_layout_result* layout, float y);
KILN_API float kiln_text_layout_result_horizontal_position(const kiln_text_layout_result* layout, int32_t offset, bool use_primary_direction);
KILN_API int32_t kiln_text_layout_result_offset_for_position(const kiln_text_layout_result* layout, kiln_offset position);
/* The character's box / the cursor before it (a zero-width rect). */
KILN_API kiln_rect kiln_text_layout_result_bounding_box(const kiln_text_layout_result* layout, int32_t offset);
KILN_API kiln_rect kiln_text_layout_result_cursor_rect(const kiln_text_layout_result* layout, int32_t offset);

/* Inline content: a composable in the text in place of a range appended with
 * kiln_text_builder_append_inline_content(id). `content` gets the alternate text. The placeholder
 * is width x height (sp or em), aligned to the line by vertical_align. */
typedef enum kiln_placeholder_vertical_align {
    KILN_PLACEHOLDER_ABOVE_BASELINE = 1, KILN_PLACEHOLDER_TOP, KILN_PLACEHOLDER_BOTTOM, KILN_PLACEHOLDER_CENTER,
    KILN_PLACEHOLDER_TEXT_TOP, KILN_PLACEHOLDER_TEXT_BOTTOM, KILN_PLACEHOLDER_TEXT_CENTER
} kiln_placeholder_vertical_align;
typedef struct kiln_inline_content {
    const char* id;
    kiln_text_unit width, height;
    kiln_placeholder_vertical_align vertical_align;
    kiln_fn_text content;
} kiln_inline_content;

/* Text with styled ranges and links (AnnotatedString), made with a builder. A style pushed
 * applies to the text appended until its pop; text styles contribute their span part (colour,
 * size, weight, decoration, ...). */
typedef struct kiln_annotated_string kiln_annotated_string;   /* refcounted */
typedef struct kiln_text_builder kiln_text_builder;           /* owned by the caller */
KILN_API kiln_text_builder* kiln_text_builder_new(void);
KILN_API void kiln_text_builder_append(kiln_text_builder* b, const char* utf8);
KILN_API void kiln_text_builder_push_style(kiln_text_builder* b, const kiln_text_style* style);
/* A link: opened by the platform, or `on_click` (called with the url) handles it. */
KILN_API void kiln_text_builder_push_link_url(kiln_text_builder* b, const char* url, kiln_fn_text on_click);
/* A clickable range: on_click gets the tag. */
KILN_API void kiln_text_builder_push_link_clickable(kiln_text_builder* b, const char* tag, kiln_fn_text on_click);
/* A paragraph of its own: the style's alignment, line height, indent ... */
KILN_API void kiln_text_builder_push_paragraph(kiln_text_builder* b, const kiln_text_style* style);
/* An item of a list, indented behind a dot. Within another item: further in. */
KILN_API void kiln_text_builder_push_bullet(kiln_text_builder* b);
/* A note for the app to find again: kiln_annotated_string_annotation. */
KILN_API void kiln_text_builder_push_annotation(kiln_text_builder* b, const char* tag, const char* value);
/* Closes the last one opened. */
KILN_API void kiln_text_builder_pop(kiln_text_builder* b);
KILN_API void kiln_text_builder_append_annotated(kiln_text_builder* b, const kiln_annotated_string* text);
/* appendInlineContent: alternate_text (NULL: U+FFFD) stands for the inline content with this id
 * (kiln_basic_text_options.inline_content). */
KILN_API void kiln_text_builder_append_inline_content(kiln_text_builder* b, const char* id, const char* alternate_text);
KILN_API kiln_annotated_string* kiln_text_builder_build(const kiln_text_builder* b);
KILN_API void kiln_text_builder_free(kiln_text_builder* b);
KILN_API kiln_annotated_string* kiln_annotated_string_keep(const kiln_annotated_string* s);
KILN_API void kiln_annotated_string_free(kiln_annotated_string* s);
/* HTML as Android reads it: b, i, u, s, big, small, sup, sub, tt, font, span and p styles, h1..h6, a,
 * br, ul, li, annotation. link_style NULL: links look like the text around them. on_link: in place of
 * opening the address. */
/* The text in other letters, in a language (NULL or empty: the user's); its styles go with them. */
typedef enum kiln_case_change { KILN_CASE_UPPER, KILN_CASE_LOWER, KILN_CASE_CAPITALIZE, KILN_CASE_DECAPITALIZE } kiln_case_change;
KILN_API kiln_annotated_string* kiln_annotated_string_change_case(const kiln_annotated_string* s, kiln_case_change change, const char* language);
KILN_API kiln_annotated_string* kiln_annotated_string_from_html(const char* html, const kiln_text_style* link_style, kiln_fn_text on_link);
KILN_API const char* kiln_annotated_string_text(const kiln_annotated_string* s);
KILN_API int32_t kiln_annotated_string_length(const kiln_annotated_string* s);   /* UTF-16 units */
/* The value of the annotation with this tag at a place in the text; NULL: there is none. */
KILN_API const char* kiln_annotated_string_annotation(const kiln_annotated_string* s, const char* tag, int32_t offset);

typedef enum kiln_content_scale {
    KILN_CONTENT_SCALE_FIT, KILN_CONTENT_SCALE_CROP, KILN_CONTENT_SCALE_FILL_HEIGHT,
    KILN_CONTENT_SCALE_FILL_WIDTH, KILN_CONTENT_SCALE_INSIDE, KILN_CONTENT_SCALE_NONE,
    KILN_CONTENT_SCALE_FILL_BOUNDS
} kiln_content_scale;
typedef struct kiln_image_options {
    size_t size;
    kiln_alignment alignment;          /* center */
    kiln_content_scale content_scale;  /* fit */
    float alpha;                       /* 1 */
} kiln_image_options;
KILN_API void kiln_image_options_init_sized(kiln_image_options* s, size_t size);
KILN_INLINE void kiln_image_options_init(kiln_image_options* s) { kiln_image_options_init_sized(s, sizeof(*s)); }
/* content_description NULL: decorative. */
KILN_API void kiln_image(kiln_key key, const kiln_image_bitmap* bitmap, const char* content_description,
                         const kiln_modifier* modifier, const kiln_image_options* options);

/* An icon, as kiln_icon_vector takes it, 24 dp unless the modifier sizes it. KILN_COLOR_UNSPECIFIED:
 * in its own colours. kiln_m3_icon takes the theme's instead. */
KILN_API void kiln_icon(kiln_key key, const char* icon, const char* content_description,
                        const kiln_modifier* modifier, kiln_color tint);

/* AsyncImage: an image loaded in the background (an https:// URL, content:// or file:// URI,
 * path, asset:///path or data: URI) at the size its layout gives it, through the memory and
 * disk caches. on_state is told 0 (loading), 1 (loaded) or 2 (failed). */
typedef struct kiln_async_image_options {
    size_t size;
    kiln_alignment alignment;          /* center */
    kiln_content_scale content_scale;  /* fit */
    float alpha;                       /* 1 */
    kiln_color placeholder_color;      /* drawn while loading; unspecified: nothing */
    kiln_color error_color;            /* drawn on failure; unspecified: nothing */
    const kiln_image_bitmap* placeholder;   /* instead of the colour */
    const kiln_image_bitmap* error;
    kiln_fn_int on_state;
    int32_t crossfade_ms;          /* a load not from memory fades in from the placeholder; 0: none */
    bool circle_crop;                  /* CircleCropTransformation */
    float corner_radius;               /* RoundedCornersTransformation, px; 0: none */
} kiln_async_image_options;
KILN_API void kiln_async_image_options_init_sized(kiln_async_image_options* s, size_t size);
KILN_INLINE void kiln_async_image_options_init(kiln_async_image_options* s) { kiln_async_image_options_init_sized(s, sizeof(*s)); }
KILN_API void kiln_async_image(kiln_key key, const char* model, const char* content_description,
                               const kiln_modifier* modifier, const kiln_async_image_options* options);

/* The text of a field, remembered at the call. */
typedef struct kiln_text_field_state kiln_text_field_state;
KILN_API kiln_text_field_state* kiln_remember_text_field_state(kiln_key key, const char* initial);
KILN_API const char* kiln_text_field_state_text(const kiln_text_field_state* state);   /* observes */
KILN_API void kiln_text_field_state_set_text(kiln_text_field_state* state, const char* text);
/* The field itself is in kiln_base.h, with the rest on editing text. */

/* ---------------------------------------------------------------------------------------------
 * Scrolling, lazy lists, pagers
 * ------------------------------------------------------------------------------------------- */

KILN_API kiln_scroll_state* kiln_remember_scroll_state(kiln_key key, int32_t initial);
KILN_API int32_t kiln_scroll_state_value(const kiln_scroll_state* state);       /* px; observes */
/* Any scrollable's state, for components that follow one (a top app bar's scroll behaviour). */
typedef struct kiln_scrollable_state kiln_scrollable_state;
KILN_API kiln_scrollable_state* kiln_scroll_state_scrollable(kiln_scroll_state* state);
/* What a scrollbar draws of a scrollable (scrollIndicatorState): NULL when the scrollable has
 * none. Valid while the state is. */
typedef struct kiln_scroll_indicator_state kiln_scroll_indicator_state;
KILN_API const kiln_scroll_indicator_state* kiln_scrollable_state_scroll_indicator(const kiln_scrollable_state* state);
/* px along the scroll axis, INT32_MAX while unknown; observe. */
KILN_API int32_t kiln_scroll_indicator_state_scroll_offset(const kiln_scroll_indicator_state* state);
KILN_API int32_t kiln_scroll_indicator_state_content_size(const kiln_scroll_indicator_state* state);
KILN_API int32_t kiln_scroll_indicator_state_viewport_size(const kiln_scroll_indicator_state* state);
KILN_API int32_t kiln_scroll_state_max_value(const kiln_scroll_state* state);   /* px; observes */
/* Suspending calls: `done` (optional) runs when the scroll finishes or is cancelled. */
KILN_API void kiln_scroll_state_animate_to(kiln_scroll_state* state, int32_t value, kiln_fn done);
KILN_API void kiln_scroll_state_scroll_to(kiln_scroll_state* state, int32_t value, kiln_fn done);

/* A fling behaviour (a carousel's snapping, from kiln_m3_carousel_defaults_*): made by kiln,
 * valid until the content callback returns, so ask for it again each composition as Compose's
 * @Composable defaults do. */
typedef struct kiln_fling_behavior kiln_fling_behavior;

typedef struct kiln_lazy_list_state kiln_lazy_list_state;
KILN_API kiln_lazy_list_state* kiln_remember_lazy_list_state(kiln_key key, int32_t first_visible_index,
                                                             int32_t first_visible_offset);
KILN_API int32_t kiln_lazy_list_state_first_visible_index(const kiln_lazy_list_state* state);    /* observes */
KILN_API int32_t kiln_lazy_list_state_first_visible_offset(const kiln_lazy_list_state* state);
KILN_API bool kiln_lazy_list_state_can_scroll_forward(const kiln_lazy_list_state* state);
KILN_API bool kiln_lazy_list_state_can_scroll_backward(const kiln_lazy_list_state* state);
KILN_API kiln_scrollable_state* kiln_lazy_list_state_scrollable(kiln_lazy_list_state* state);
KILN_API void kiln_lazy_list_state_scroll_to_item(kiln_lazy_list_state* state, int32_t index, int32_t offset, kiln_fn done);
KILN_API void kiln_lazy_list_state_animate_scroll_to_item(kiln_lazy_list_state* state, int32_t index, int32_t offset, kiln_fn done);

/* The items of a lazy list, declared in its content callback. */
typedef struct kiln_lazy kiln_lazy;
typedef struct kiln_fn_lazy { void (*call)(void* user, kiln_lazy* scope); void* user; void (*drop)(void* user); } kiln_fn_lazy;
typedef struct kiln_fn_item_key { kiln_key (*call)(void* user, int32_t index); void* user; void (*drop)(void* user); } kiln_fn_item_key;
KILN_API void kiln_lazy_item(kiln_lazy* scope, const kiln_key* key, kiln_fn content);   /* key NULL: by position */
/* item_key.call NULL: items keyed by position. */
KILN_API void kiln_lazy_items(kiln_lazy* scope, int32_t count, kiln_fn_item_key item_key, kiln_fn_int content);
KILN_API void kiln_lazy_sticky_header(kiln_lazy* scope, const kiln_key* key, kiln_fn_int content);
/* What kind the items declared after this are, by their index among those declared together: items of one kind
 * use each other's elements again when they scroll in and out. { NULL }: unsaid again. */
KILN_API void kiln_lazy_content_type(kiln_lazy* scope, kiln_fn_item_key type);

typedef struct kiln_lazy_list_options {
    size_t size;
    kiln_padding content_padding;   /* 0 */
    bool has_arrangement;           /* false: top / start (bottom / end when reversed) */
    kiln_arrangement arrangement;
    float alignment;                /* cross axis bias: KILN_ALIGN_START */
    bool reverse_layout;            /* false */
    bool user_scroll_enabled;       /* true */
    const kiln_fling_behavior* fling_behavior;   /* NULL: the platform's decay */
    struct kiln_overscroll_effect* overscroll;   /* NULL: the platform's stretch (kiln_overscroll_factory_*) */
    bool overscroll_enabled;                     /* false: nothing happens at the ends */
    struct kiln_lazy_layout_cache_window* cache_window;   /* kiln_lazy_cache_window*: how far beyond the ends items
                                                             are kept ready; NULL: about one item ahead */
} kiln_lazy_list_options;
KILN_API void kiln_lazy_list_options_init_sized(kiln_lazy_list_options* s, size_t size);
KILN_INLINE void kiln_lazy_list_options_init(kiln_lazy_list_options* s) { kiln_lazy_list_options_init_sized(s, sizeof(*s)); }
/* state NULL: a remembered state at this call. */
KILN_API void kiln_lazy_column(kiln_key key, const kiln_modifier* modifier, kiln_lazy_list_state* state,
                               const kiln_lazy_list_options* options, kiln_fn_lazy content);
KILN_API void kiln_lazy_row(kiln_key key, const kiln_modifier* modifier, kiln_lazy_list_state* state,
                            const kiln_lazy_list_options* options, kiln_fn_lazy content);

/* Lazy grids (LazyVerticalGrid / LazyHorizontalGrid). */
typedef struct kiln_lazy_grid_state kiln_lazy_grid_state;
KILN_API kiln_lazy_grid_state* kiln_remember_lazy_grid_state(kiln_key key, int32_t first_visible_index,
                                                             int32_t first_visible_offset);
KILN_API int32_t kiln_lazy_grid_state_first_visible_index(const kiln_lazy_grid_state* state);    /* observes */
KILN_API int32_t kiln_lazy_grid_state_first_visible_offset(const kiln_lazy_grid_state* state);
KILN_API bool kiln_lazy_grid_state_can_scroll_forward(const kiln_lazy_grid_state* state);
KILN_API bool kiln_lazy_grid_state_can_scroll_backward(const kiln_lazy_grid_state* state);
KILN_API kiln_scrollable_state* kiln_lazy_grid_state_scrollable(kiln_lazy_grid_state* state);
KILN_API void kiln_lazy_grid_state_scroll_to_item(kiln_lazy_grid_state* state, int32_t index, int32_t offset, kiln_fn done);
KILN_API void kiln_lazy_grid_state_animate_scroll_to_item(kiln_lazy_grid_state* state, int32_t index, int32_t offset, kiln_fn done);

/* GridCells: how the cross axis splits into slots. FIXED: `count` slots; ADAPTIVE: as many as fit
 * with at least `size` dp each; FIXED_SIZE: slots of exactly `size` dp. */
typedef enum kiln_grid_cells_kind { KILN_GRID_CELLS_FIXED, KILN_GRID_CELLS_ADAPTIVE, KILN_GRID_CELLS_FIXED_SIZE } kiln_grid_cells_kind;
typedef struct kiln_grid_cells { kiln_grid_cells_kind kind; int32_t count; float size; } kiln_grid_cells;

typedef struct kiln_lazy_grid kiln_lazy_grid;
typedef struct kiln_fn_lazy_grid { void (*call)(void* user, kiln_lazy_grid* scope); void* user; void (*drop)(void* user); } kiln_fn_lazy_grid;
/* An item's span in slots, from what is left on the current line and the slots per line
 * (return max_line_span for a full line). index: the item's index (0 for a single item). */
typedef struct kiln_fn_grid_span {
    int32_t (*call)(void* user, int32_t index, int32_t max_current_line_span, int32_t max_line_span);
    void* user; void (*drop)(void* user);
} kiln_fn_grid_span;
/* key NULL: by position. span.call NULL: one slot. */
KILN_API void kiln_lazy_grid_item(kiln_lazy_grid* scope, const kiln_key* key, kiln_fn_grid_span span, kiln_fn content);
KILN_API void kiln_lazy_grid_items(kiln_lazy_grid* scope, int32_t count, kiln_fn_item_key item_key,
                                   kiln_fn_grid_span span, kiln_fn_int content);
/* A full-line header that sticks while its items scroll. */
KILN_API void kiln_lazy_grid_sticky_header(kiln_lazy_grid* scope, const kiln_key* key, kiln_fn_int content);
KILN_API void kiln_lazy_grid_content_type(kiln_lazy_grid* scope, kiln_fn_item_key type);

typedef struct kiln_lazy_grid_options {
    size_t size;
    kiln_padding content_padding;           /* 0 */
    kiln_arrangement main_axis_arrangement; /* between lines: KILN_ARRANGE_AUTO (top / start, or
                                               bottom / end with reverse_layout, as LazyGridDsl) */
    kiln_arrangement cross_axis_arrangement;/* the slots: start (vertical grid) / top */
    bool reverse_layout;                    /* false */
    bool user_scroll_enabled;               /* true */
    const kiln_fling_behavior* fling_behavior;   /* NULL: the platform's decay */
    struct kiln_overscroll_effect* overscroll;   /* NULL: the platform's stretch (kiln_overscroll_factory_*) */
    bool overscroll_enabled;                     /* false: nothing happens at the ends */
    struct kiln_lazy_layout_cache_window* cache_window;   /* kiln_lazy_cache_window*: how far beyond the ends items
                                                             are kept ready; NULL: about one item ahead */
} kiln_lazy_grid_options;
KILN_API void kiln_lazy_grid_options_init_sized(kiln_lazy_grid_options* s, size_t size);
KILN_INLINE void kiln_lazy_grid_options_init(kiln_lazy_grid_options* s) { kiln_lazy_grid_options_init_sized(s, sizeof(*s)); }
/* state NULL: a remembered state at this call. */
KILN_API void kiln_lazy_vertical_grid(kiln_key key, const kiln_modifier* modifier, kiln_grid_cells columns, kiln_lazy_grid_state* state,
                                      const kiln_lazy_grid_options* options, kiln_fn_lazy_grid content);
KILN_API void kiln_lazy_horizontal_grid(kiln_key key, const kiln_modifier* modifier, kiln_grid_cells rows, kiln_lazy_grid_state* state,
                                        const kiln_lazy_grid_options* options, kiln_fn_lazy_grid content);

/* Lazy staggered grids (LazyVerticalStaggeredGrid / LazyHorizontalStaggeredGrid): each item goes
 * to the shortest lane; full-line items span every lane and start below all of them. */
typedef struct kiln_staggered_grid_state kiln_staggered_grid_state;
KILN_API kiln_staggered_grid_state* kiln_remember_staggered_grid_state(kiln_key key, int32_t first_visible_index,
                                                                                 int32_t first_visible_offset);
KILN_API int32_t kiln_staggered_grid_state_first_visible_index(const kiln_staggered_grid_state* state);   /* observes */
KILN_API int32_t kiln_staggered_grid_state_first_visible_offset(const kiln_staggered_grid_state* state);
KILN_API bool kiln_staggered_grid_state_can_scroll_forward(const kiln_staggered_grid_state* state);
KILN_API bool kiln_staggered_grid_state_can_scroll_backward(const kiln_staggered_grid_state* state);
KILN_API kiln_scrollable_state* kiln_staggered_grid_state_scrollable(kiln_staggered_grid_state* state);
KILN_API void kiln_staggered_grid_state_scroll_to_item(kiln_staggered_grid_state* state, int32_t index, int32_t offset, kiln_fn done);
KILN_API void kiln_staggered_grid_state_animate_scroll_to_item(kiln_staggered_grid_state* state, int32_t index, int32_t offset,
                                                                    kiln_fn done);

typedef struct kiln_staggered_grid kiln_staggered_grid;
typedef struct kiln_fn_staggered_grid {
    void (*call)(void* user, kiln_staggered_grid* scope); void* user; void (*drop)(void* user);
} kiln_fn_staggered_grid;
/* Whether item `index` spans the full line (StaggeredGridItemSpan.FullLine). */
typedef struct kiln_fn_item_full_line { bool (*call)(void* user, int32_t index); void* user; void (*drop)(void* user); } kiln_fn_item_full_line;
KILN_API void kiln_staggered_grid_item(kiln_staggered_grid* scope, const kiln_key* key, bool full_line, kiln_fn content);
/* full_line: { NULL }: every item takes one lane. */
KILN_API void kiln_staggered_grid_items(kiln_staggered_grid* scope, int32_t count, kiln_fn_item_key item_key,
                                        kiln_fn_item_full_line full_line, kiln_fn_int content);
KILN_API void kiln_staggered_grid_content_type(kiln_staggered_grid* scope, kiln_fn_item_key type);
typedef struct kiln_staggered_grid_options {
    size_t size;
    kiln_padding content_padding;            /* 0 */
    float main_axis_item_spacing;            /* dp between items in a lane: 0 */
    kiln_arrangement cross_axis_arrangement; /* the lanes: start (vertical grid) / top */
    bool reverse_layout;                     /* false: item 0 at the top (start) */
    bool user_scroll_enabled;                /* true */
    const kiln_fling_behavior* fling_behavior;   /* NULL: the platform's decay */
    struct kiln_overscroll_effect* overscroll;   /* NULL: the platform's stretch (kiln_overscroll_factory_*) */
    bool overscroll_enabled;                     /* false: nothing happens at the ends */
    struct kiln_lazy_layout_cache_window* cache_window;   /* kiln_lazy_cache_window*: how far beyond the ends items
                                                             are kept ready; NULL: about one item ahead */
} kiln_staggered_grid_options;
KILN_API void kiln_staggered_grid_options_init_sized(kiln_staggered_grid_options* s, size_t size);
KILN_INLINE void kiln_staggered_grid_options_init(kiln_staggered_grid_options* s) { kiln_staggered_grid_options_init_sized(s, sizeof(*s)); }
/* state NULL: a remembered state at this call. */
KILN_API void kiln_vertical_staggered_grid(kiln_key key, const kiln_modifier* modifier, kiln_grid_cells columns,
                                                kiln_staggered_grid_state* state, const kiln_staggered_grid_options* options,
                                                kiln_fn_staggered_grid content);
KILN_API void kiln_horizontal_staggered_grid(kiln_key key, const kiln_modifier* modifier, kiln_grid_cells rows,
                                                  kiln_staggered_grid_state* state, const kiln_staggered_grid_options* options,
                                                  kiln_fn_staggered_grid content);

typedef struct kiln_pager_state kiln_pager_state;
typedef struct kiln_fn_count { int32_t (*call)(void* user); void* user; void (*drop)(void* user); } kiln_fn_count;
KILN_API kiln_pager_state* kiln_remember_pager_state(kiln_key key, int32_t initial_page, kiln_fn_count page_count);
/* The same, starting so much of a page further: -0.5 to 0.5. */
KILN_API kiln_pager_state* kiln_remember_pager_state_at(kiln_key key, int32_t initial_page, float offset_fraction, kiln_fn_count page_count);
KILN_API int32_t kiln_pager_state_current_page(const kiln_pager_state* state);   /* observes */
KILN_API int32_t kiln_pager_state_settled_page(const kiln_pager_state* state);
KILN_API float kiln_pager_state_current_page_offset_fraction(const kiln_pager_state* state);
KILN_API void kiln_pager_state_animate_scroll_to_page(kiln_pager_state* state, int32_t page, kiln_fn done);
KILN_API void kiln_pager_state_scroll_to_page(kiln_pager_state* state, int32_t page, kiln_fn done);
/* Px, from the room there is and the spacing between pages. */
typedef struct kiln_fn_page_size { int32_t (*call)(void* user, int32_t available, int32_t spacing); void* user; void (*drop)(void* user); } kiln_fn_page_size;
typedef struct kiln_pager_options {
    size_t size;
    kiln_padding content_padding;
    float page_spacing;            /* 0 dp */
    int32_t beyond_viewport_page_count;   /* 0 */
    bool user_scroll_enabled;      /* true */
    bool reverse_layout;           /* false */
    float page_size;               /* dp; 0: the pager's own size */
    kiln_fn_page_size page_size_by;   /* instead */
    int32_t snap_position;         /* where the current page rests: 0 start, 1 centre, 2 end */
    int32_t snap_pages;            /* how many pages one fling may go: 1; 0: any number */
    float snap_threshold;          /* the part of a page a slow drag must pass to go on: 0.5 */
    float cross_alignment;         /* pages smaller than the pager: -1 top or start, 0 centre, 1 */
    kiln_fn_item_key page_key;     /* what keeps a page's state when it moves */
    const kiln_fling_behavior* fling;   /* instead of snapping to a page */
    const kiln_nested_scroll_connection* nested_scroll;   /* instead of the one that settles the pager before pages scroll */
    struct kiln_overscroll_effect* overscroll;   /* NULL: the platform's stretch (kiln_overscroll_factory_*) */
    bool overscroll_enabled;                     /* false: nothing happens at the ends */
} kiln_pager_options;
KILN_API void kiln_pager_options_init_sized(kiln_pager_options* s, size_t size);
KILN_INLINE void kiln_pager_options_init(kiln_pager_options* s) { kiln_pager_options_init_sized(s, sizeof(*s)); }
KILN_API void kiln_horizontal_pager(kiln_key key, const kiln_modifier* modifier, kiln_pager_state* state,
                                    const kiln_pager_options* options, kiln_fn_int page);
KILN_API void kiln_vertical_pager(kiln_key key, const kiln_modifier* modifier, kiln_pager_state* state,
                                  const kiln_pager_options* options, kiln_fn_int page);

/* ---------------------------------------------------------------------------------------------
 * Animation
 * ------------------------------------------------------------------------------------------- */

/* animate*AsState: the animated value now, heading for `target`. spec NULL: the default spring. */
KILN_API float kiln_animate_float(kiln_key key, float target, const kiln_anim_spec* spec);
KILN_API float kiln_animate_dp(kiln_key key, float target, const kiln_anim_spec* spec);
KILN_API kiln_color kiln_animate_color(kiln_key key, kiln_color target, const kiln_anim_spec* spec);

/* MutableTransitionState<Boolean>: a visibility (or any two-state transition) whose target is set
 * by hand and whose current state follows once the transition gets there. Remembered at the
 * call; a component's (a tooltip's) lives as long as that component's state. */
typedef struct kiln_transition_state kiln_transition_state;
KILN_API kiln_transition_state* kiln_remember_transition_state(kiln_key key, bool initial);
KILN_API bool kiln_transition_state_value(const kiln_transition_state* state);   /* observes */
KILN_API bool kiln_transition_state_target(const kiln_transition_state* state);    /* observes */
KILN_API void kiln_transition_state_set_target(kiln_transition_state* state, bool target);
KILN_API bool kiln_transition_state_is_idle(const kiln_transition_state* state);  /* current == target, not running */

/* ---------------------------------------------------------------------------------------------
 * Volition (github.com/mKonic/volition): debug builds answer its commands by name. An app tells
 * `where` about itself (state fields) and lists where `go` can send it, as a NavHost does in
 * C++. Registered until kiln_volition_unregister; the newest registration is asked first.
 * Release builds keep the registrations and answer nothing.
 * ------------------------------------------------------------------------------------------- */

typedef struct kiln_volition_fields kiln_volition_fields;
typedef struct kiln_volition_lines kiln_volition_lines;
typedef struct kiln_volition_registration kiln_volition_registration;

/* `where`: adds fields to the answer (a later registration's field replaces an earlier one's). */
typedef struct kiln_fn_volition_state { void (*call)(void* user, kiln_volition_fields* fields); void* user; void (*drop)(void* user); } kiln_fn_volition_state;
/* `destinations`: one line each, `name` or `name:<argument>`, two spaces, what it does. */
typedef struct kiln_fn_volition_lines { void (*call)(void* user, kiln_volition_lines* lines); void* user; void (*drop)(void* user); } kiln_fn_volition_lines;
/* `go name[:argument]` (argument NULL when absent): the answer ("ok: ..." or "error: ..."),
 * copied at once, or NULL when `name` is not one of this registration's destinations. */
typedef struct kiln_fn_volition_go { const char* (*call)(void* user, const char* name, const char* argument); void* user; void (*drop)(void* user); } kiln_fn_volition_go;

typedef struct kiln_volition_adapter {
    size_t size;
    kiln_fn_volition_state state;           /* absent: no fields */
    kiln_fn_volition_lines destinations;    /* absent: none */
    kiln_fn_volition_go go;                 /* absent: goes nowhere */
} kiln_volition_adapter;
KILN_API void kiln_volition_adapter_init_sized(kiln_volition_adapter* s, size_t size);
KILN_INLINE void kiln_volition_adapter_init(kiln_volition_adapter* s) { kiln_volition_adapter_init_sized(s, sizeof(*s)); }
KILN_API kiln_volition_registration* kiln_volition_register(const kiln_volition_adapter* adapter);
/* Ends the registration and drops its callbacks. */
KILN_API void kiln_volition_unregister(kiln_volition_registration* registration);

KILN_API void kiln_volition_field_text(kiln_volition_fields* fields, const char* key, const char* value);
KILN_API void kiln_volition_field_f64(kiln_volition_fields* fields, const char* key, double value);
KILN_API void kiln_volition_field_bool(kiln_volition_fields* fields, const char* key, bool value);
KILN_API void kiln_volition_field_texts(kiln_volition_fields* fields, const char* key, const char* const* values, size_t count);
KILN_API void kiln_volition_line(kiln_volition_lines* lines, const char* line);

#ifdef __cplusplus
}
#endif

#endif
