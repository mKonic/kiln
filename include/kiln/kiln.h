/* kiln C ABI: the app entry point, composition (keys, state, effects), modifiers, shapes, text
 * styles and foundation's layouts, text, images, lazy lists and pagers. Material 3 is in
 * kiln_m3.h. The rules:
 *
 * - No C++ types or exceptions cross this boundary. A call that fails logs and does nothing.
 * - Composable calls (layouts, components, remember, effects) are valid only inside a content
 *   callback, on the main thread. Each takes a kiln_key first: KILN_HERE, or a key of your own in
 *   loops. The call gets its own keyed group, so a call under a condition never takes another
 *   call's remembered state.
 * - Structs passed in start with `size_t size`. Options structs have `<name>_init(&o)`, which sets
 *   `size` and kiln's defaults; a zeroed struct is not valid. A NULL options pointer means the
 *   defaults.
 * - Callbacks are kiln_fn* structs { call, user, drop }. kiln owns them from the call that takes
 *   them and calls drop(user) once, when it no longer needs the callback. call == NULL: absent.
 * - Strings are UTF-8 and copied.
 * - What a call gives is lent: modifiers, shapes, text styles, animation specs, images, text and
 *   strings live until the callback of the app's that is running returns, so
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
 * on Android 14+: use kiln_text_layout's size in sp rather than multiplying yourself). */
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
KILN_API kiln_paragraph* kiln_text_layout(kiln_app* app, const char* utf8, float size_sp,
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
typedef struct kiln_opt_double { bool set; double value; } kiln_opt_double;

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
typedef struct kiln_fn_str { void (*call)(void* user, const char* utf8); void* user; void (*drop)(void* user); } kiln_fn_str;

/* A callback made of a function and a pointer only (no drop). */
#define KILN_FN(fn, user) (KILN_LITERAL_(kiln_fn){ (fn), (user), NULL })

/* ---------------------------------------------------------------------------------------------
 * Keys
 * ------------------------------------------------------------------------------------------- */

/* Where a composable call is, or an explicit identity. */
typedef struct kiln_key { uint64_t value; bool explicit_key; } kiln_key;

static inline uint64_t kiln_hash_str_(const char* s) {
    uint64_t h = 0xcbf29ce484222325ull;   /* FNV-1a */
    while (s && *s) { h ^= (unsigned char)*s++; h *= 0x100000001b3ull; }
    return h;
}
/* The call site: file, line and column (0 where the language has none). Hot reload takes the parts
 * apart again, so other languages must make their keys the same way. */
static inline kiln_key kiln_key_at(const char* file, uint32_t line, uint32_t column) {
    kiln_key k = { (kiln_hash_str_(file) ^ ((uint64_t)line << 20) ^ ((uint64_t)column << 1)) | 1u, false };
    return k;
}
static inline kiln_key kiln_key_int(int64_t v) {
    kiln_key k = { (uint64_t)v * 0x9E3779B97F4A7C15ull + 1, true };
    return k;
}
static inline kiln_key kiln_key_str(const char* s) { kiln_key k = { kiln_hash_str_(s) | 1u, true }; return k; }
/* The number a kiln_key_int key was made of: what crossfade's and animated_content's callbacks show. */
static inline int64_t kiln_key_to_int(kiln_key k) { return (int64_t)((k.value - 1) * 0xF1DE83E19937733Dull); }
/* The key of a call at this line. Two calls on one line need kiln_key_int / _str. */
#define KILN_HERE kiln_key_at(__FILE__, __LINE__, 0)

/* ---------------------------------------------------------------------------------------------
 * Content
 * ------------------------------------------------------------------------------------------- */

/* The app's declarative content, composed into the window. Replaces earlier content. */
KILN_API void kiln_app_set_content(kiln_app* app, kiln_fn content);

/* A keyed group around content (Compose's key(k) { }): calls inside get their own identity. */
KILN_API void kiln_group(kiln_key key, kiln_fn content);

/* ---------------------------------------------------------------------------------------------
 * State. Reading a state inside content subscribes the calling group: setting it recomposes
 * what read it. Setting is allowed from any callback on the main thread.
 * ------------------------------------------------------------------------------------------- */

typedef struct kiln_state_i64 kiln_state_i64;
typedef struct kiln_state_f64 kiln_state_f64;
typedef struct kiln_state_str kiln_state_str;

/* remember { mutableStateOf(initial) }. The *_saveable forms survive the activity being
 * recreated (rememberSaveable). */
KILN_API kiln_state_i64* kiln_remember_state_i64(kiln_key key, int64_t initial);
KILN_API kiln_state_f64* kiln_remember_state_f64(kiln_key key, double initial);
KILN_API kiln_state_str* kiln_remember_state_str(kiln_key key, const char* initial);
KILN_API kiln_state_i64* kiln_remember_saveable_i64(kiln_key key, int64_t initial);
KILN_API kiln_state_f64* kiln_remember_saveable_f64(kiln_key key, double initial);
KILN_API kiln_state_str* kiln_remember_saveable_str(kiln_key key, const char* initial);

/* A state kept outside content, for the whole app or an object of yours: free it when nothing shows
 * it any more. Content that reads one runs again when it changes. */
KILN_API kiln_state_i64* kiln_state_i64_new(int64_t initial);
KILN_API void kiln_state_i64_free(kiln_state_i64* state);
KILN_API kiln_state_f64* kiln_state_f64_new(double initial);
KILN_API void kiln_state_f64_free(kiln_state_f64* state);
KILN_API kiln_state_str* kiln_state_str_new(const char* initial);
KILN_API void kiln_state_str_free(kiln_state_str* state);

KILN_API int64_t kiln_state_i64_get(const kiln_state_i64* state);
KILN_API void kiln_state_i64_set(kiln_state_i64* state, int64_t value);
KILN_API double kiln_state_f64_get(const kiln_state_f64* state);
KILN_API void kiln_state_f64_set(kiln_state_f64* state, double value);
KILN_API const char* kiln_state_str_get(const kiln_state_str* state);
KILN_API void kiln_state_str_set(kiln_state_str* state, const char* value);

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
 * kiln_local_current: NULL where none is given. */
typedef struct kiln_local kiln_local;
typedef struct kiln_local_value {
    void* value;
    bool (*equals)(const void* a, const void* b);
    void (*drop)(void* value);
} kiln_local_value;
KILN_API kiln_local* kiln_local_new(void);
KILN_API void kiln_local_provide(kiln_key key, kiln_local* local, kiln_local_value value, kiln_fn content);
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
typedef struct kiln_fn_task_frame { void (*call)(void* user, kiln_task* task, int64_t frame_time_nanos); void* user; void (*drop)(void* user); } kiln_fn_task_frame;
KILN_API void kiln_launched_effect(kiln_key key, const uint64_t* keys, size_t key_count, kiln_fn_task start);
KILN_API void kiln_task_delay(kiln_task* task, int64_t millis, kiln_fn_task next);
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
KILN_API void kiln_text_style_options_init(kiln_text_style_options* options);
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
KILN_API kiln_anim_spec* kiln_anim_tween(int32_t duration_millis, int32_t delay_millis, kiln_easing easing);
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
KILN_API kiln_shape* kiln_shape_from_polygon(const kiln_rounded_polygon* polygon, int32_t start_angle_degrees);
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
KILN_API const char* kiln_intent_type(const kiln_intent* intent);
KILN_API int32_t kiln_intent_flags(const kiln_intent* intent);
/* A string (or URI, such as EXTRA_STREAM) extra. */
KILN_API const char* kiln_intent_extra_string(const kiln_intent* intent, const char* name);
KILN_API bool kiln_intent_has_extra(const kiln_intent* intent, const char* name);
/* A number, or a flag as 0 or 1; `fallback` when it is neither. */
KILN_API int64_t kiln_intent_extra_i64(const kiln_intent* intent, const char* name, int64_t fallback);
/* A list of strings or URIs: up to `capacity` of them into `items`; how many there are comes back. */
KILN_API size_t kiln_intent_extra_strings(const kiln_intent* intent, const char* name, const char** items, size_t capacity);
KILN_API size_t kiln_intent_clip_uri_count(const kiln_intent* intent);
KILN_API const char* kiln_intent_clip_uri(const kiln_intent* intent, size_t index);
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

/* Preferences (DataStore): typed key-value data in <files dir>/datastore/<name>.preferences. The
 * store lives for the process; opening a name again returns the same one. The getters are for
 * content: they return the stored value (the fallback when there is none, or while the file is
 * first read) and recompose the caller when it changes. The setters queue an edit that is
 * written atomically off the main thread; edits apply in the order they were made. */
typedef struct kiln_preferences kiln_preferences;
KILN_API kiln_preferences* kiln_preferences_open(const char* name);
KILN_API bool kiln_preferences_bool(kiln_key key, kiln_preferences* p, const char* name, bool fallback);
KILN_API int64_t kiln_preferences_i64(kiln_key key, kiln_preferences* p, const char* name, int64_t fallback);
KILN_API double kiln_preferences_f64(kiln_key key, kiln_preferences* p, const char* name, double fallback);
/* Valid until the next kiln call on this thread. */
KILN_API const char* kiln_preferences_str(kiln_key key, kiln_preferences* p, const char* name, const char* fallback);
KILN_API void kiln_preferences_set_bool(kiln_preferences* p, const char* name, bool value);
KILN_API void kiln_preferences_set_i64(kiln_preferences* p, const char* name, int64_t value);
KILN_API void kiln_preferences_set_f64(kiln_preferences* p, const char* name, double value);
KILN_API void kiln_preferences_set_str(kiln_preferences* p, const char* name, const char* value);
KILN_API void kiln_preferences_remove(kiln_preferences* p, const char* name);
KILN_API void kiln_preferences_clear(kiln_preferences* p);

/* Secrets at rest (security::SecureStore): string values encrypted with a key the Android
 * Keystore keeps, in one file under the no-backup directory. Opening a name again returns the
 * same store. kiln_secure_store_get: NULL when unset; valid until the next kiln call. */
typedef struct kiln_secure_store kiln_secure_store;
KILN_API kiln_secure_store* kiln_secure_store_open(const char* name);
KILN_API const char* kiln_secure_store_get(kiln_secure_store* store, const char* key);
KILN_API void kiln_secure_store_set(kiln_secure_store* store, const char* key, const char* value);
KILN_API void kiln_secure_store_remove(kiln_secure_store* store, const char* key);
KILN_API void kiln_secure_store_clear(kiln_secure_store* store);

/* HTTP: a request on a background thread through the platform (HttpEngine on Android, so
 * the system's TLS, proxies and network security config; libcurl on the desktop). `done` runs
 * once on the main thread, unless the request was cancelled. An Android app declares
 * android.permission.INTERNET. */
typedef struct kiln_http_request {
    size_t size;                    /* sizeof(kiln_http_request) */
    const char* url;
    const char* method;             /* NULL: GET */
    const char* const* headers;     /* name, value, name, value, ... */
    size_t header_count;            /* the number of pairs */
    const void* body;               /* request body bytes, or */
    size_t body_size;
    const char* body_file;          /* a file to send instead */
    const char* response_file;      /* write the response body to this file, not to `body` */
    int32_t connect_timeout_ms;     /* 0: 10 s; negative: no limit */
    int32_t read_timeout_ms;        /* 0: 10 s; negative: no limit */
    bool no_redirects;
} kiln_http_request;
/* Valid during the callback. status 0: there was no response and `error` says why. */
typedef struct kiln_http_response {
    int32_t status;
    const char* status_text;
    const char* url;                /* the URL that answered, after redirects */
    const char* body;               /* body_size bytes, followed by a 0 */
    size_t body_size;
    const char* error;              /* NULL when there is a response */
    const void* headers_;
} kiln_http_response;
typedef struct kiln_fn_http { void (*call)(void* user, const kiln_http_response* response); void* user; void (*drop)(void* user); } kiln_fn_http;
/* Starts the request; the result identifies it for kiln_http_cancel. */
KILN_API uint64_t kiln_http_fetch(const kiln_http_request* request, kiln_fn_http done);
/* Aborts a request still in progress: its callback is not called. */
KILN_API void kiln_http_cancel(uint64_t request);
/* A response header by name (case-insensitive), or NULL. Valid during the callback. */
KILN_API const char* kiln_http_response_header(const kiln_http_response* response, const char* name);
/* Whether the default network is connected (ConnectivityManager; true on the desktop and
 * without android.permission.ACCESS_NETWORK_STATE). For content: recomposes on a change. */
KILN_API bool kiln_network_connected(kiln_key key);

/* Sharing (the system's share sheet; streams: content:// URIs, may be NULL) and opening links.
 * False when nothing could be shown. kiln_should_show_permission_rationale: the user turned the
 * permission down before (Activity.shouldShowRequestPermissionRationale). */
KILN_API bool kiln_share(const char* text, const char* subject, const char* const* streams, size_t stream_count,
                         const char* mime_type, const char* chooser_title);
KILN_API bool kiln_open_uri(const char* uri);
/* A content:// URI for a file in the app's folders, to share (FileProvider.getUriForFile);
 * display_name may be NULL. NULL for a file outside them. Valid until the next call. */
KILN_API const char* kiln_get_uri_for_file(const char* path, const char* display_name);
/* The app's own language (AppCompatDelegate.setApplicationLocales): comma-separated BCP 47 tags,
 * most preferred first; "" or NULL follows the system again. The get is valid until the next call. */
KILN_API void kiln_set_application_locales(const char* language_tags);
KILN_API const char* kiln_get_application_locales(void);
/* The app's own light / dark choice (AppCompatDelegate.setDefaultNightMode), not stored: set it
 * as the app starts. */
typedef enum kiln_night_mode {
    KILN_NIGHT_MODE_FOLLOW_SYSTEM = -1,
    KILN_NIGHT_MODE_AUTO_TIME = 0,      /* dark from sunset to sunrise */
    KILN_NIGHT_MODE_NO = 1,
    KILN_NIGHT_MODE_YES = 2,
    KILN_NIGHT_MODE_AUTO_BATTERY = 3,   /* dark while battery saver is on */
} kiln_night_mode;
KILN_API void kiln_set_default_night_mode(kiln_night_mode mode);
KILN_API kiln_night_mode kiln_get_default_night_mode(void);
/* isSystemInDarkTheme: whether the app shows in dark colours now; content that asks runs again
 * when it changes. */
KILN_API bool kiln_is_system_in_dark_theme(void);
KILN_API bool kiln_should_show_permission_rationale(const char* permission);

/* A Custom Tab: the URL in the user's browser inside the app, with the toolbar colour
 * (KILN_COLOR_UNSPECIFIED: the browser's). App shortcuts (ShortcutManager): each opens the app
 * with ACTION_VIEW on its data URI; icon: a drawable or mipmap in the app's res/ by name, or
 * NULL for the app's icon. */
KILN_API bool kiln_launch_custom_tab(const char* url, kiln_color toolbar_color, bool show_title);
typedef struct kiln_shortcut {
    const char* id;
    const char* short_label;
    const char* long_label;   /* may be NULL */
    const char* data;         /* the deep link it opens */
    const char* icon;         /* may be NULL */
    int32_t rank;
} kiln_shortcut;
KILN_API bool kiln_set_dynamic_shortcuts(const kiln_shortcut* shortcuts, size_t count);
KILN_API void kiln_remove_all_dynamic_shortcuts(void);
KILN_API void kiln_report_shortcut_used(const char* id);

/* Notifications: a channel first (importance: NotificationManager.IMPORTANCE_*), then
 * notifications that open the app at `data` when tapped. Needs android.permission.POST_NOTIFICATIONS
 * granted on Android 13+. */
KILN_API bool kiln_create_notification_channel(const char* id, const char* name, int32_t importance);
KILN_API bool kiln_notify(int32_t id, const char* channel_id, const char* title, const char* text, const char* data);
KILN_API void kiln_cancel_notification(int32_t id);
KILN_API bool kiln_notifications_enabled(void);

/* Background work (WorkManager's model over JobScheduler): a unique work runs its registered
 * worker when its constraints hold, even after the app's process has gone; workers answer with
 * kiln_work_complete (once, from any thread), retried with backoff on KILN_WORK_RETRY. Register
 * workers as the library loads (a C __attribute__((constructor)), or a Rust cdylib's JNI_OnLoad
 * before kiln_jni_onload), so a process started for a job has them. A zeroed request runs once,
 * at once, with no constraints. Network constraints need android.permission.ACCESS_NETWORK_STATE. */
typedef enum kiln_work_network {
    KILN_WORK_NETWORK_NOT_REQUIRED, KILN_WORK_NETWORK_CONNECTED, KILN_WORK_NETWORK_UNMETERED,
    KILN_WORK_NETWORK_NOT_ROAMING, KILN_WORK_NETWORK_METERED, KILN_WORK_NETWORK_TEMPORARILY_UNMETERED,
} kiln_work_network;
typedef struct kiln_work_request {
    const char* worker;
    const char* input;                 /* may be NULL; C++ workers find it as the string "input" */
    kiln_work_network network;
    bool requires_charging, requires_device_idle, requires_battery_not_low, requires_storage_not_low;
    int64_t initial_delay_ms;
    bool linear_backoff;               /* else exponential */
    int64_t backoff_delay_ms;          /* 0: 30 s */
    int64_t repeat_interval_ms;        /* periodic when > 0 (at least 15 min) */
    int64_t flex_ms;                   /* 0: the whole interval */
    bool expedited;
} kiln_work_request;
typedef enum kiln_work_result { KILN_WORK_SUCCESS, KILN_WORK_FAILURE, KILN_WORK_RETRY } kiln_work_result;
typedef struct kiln_work_done kiln_work_done;
typedef struct kiln_fn_worker { void (*call)(void* user, const char* name, const char* input, int32_t run_attempt_count, kiln_work_done* done); void* user; void (*drop)(void* user); } kiln_fn_worker;
KILN_API void kiln_work_register_worker(const char* name, kiln_fn_worker worker);
KILN_API void kiln_work_complete(kiln_work_done* done, kiln_work_result result);
KILN_API void kiln_work_enqueue(const char* unique_name, const kiln_work_request* request, bool keep_existing);
KILN_API void kiln_work_cancel(const char* unique_name);
KILN_API void kiln_work_cancel_all(void);
KILN_API bool kiln_work_is_scheduled(const char* unique_name);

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

/* Device: vibration patterns (VibrationEffect; needs android.permission.VIBRATE), sensors
 * (Sensor.TYPE_*; events on the main thread until stopped), location (needs a location
 * permission; the callback runs once, has_fix false when there is none) and the biometric
 * prompt (needs android.permission.USE_BIOMETRIC; authenticators: BiometricManager's). */
KILN_API bool kiln_vibrate_waveform(const int64_t* timings_ms, const int32_t* amplitudes, size_t count, int32_t repeat);
KILN_API bool kiln_vibrate_predefined(int32_t effect);
KILN_API void kiln_cancel_vibration(void);
typedef struct kiln_fn_sensor { void (*call)(void* user, const float* values, int32_t count, int64_t timestamp_nanos); void* user; void (*drop)(void* user); } kiln_fn_sensor;
KILN_API bool kiln_has_sensor(int32_t type);
KILN_API uint64_t kiln_sensor_listen(int32_t type, int32_t sampling_period_us, kiln_fn_sensor listener);   /* 0: no such sensor */
KILN_API void kiln_sensor_stop(uint64_t listener);
typedef struct kiln_fn_location { void (*call)(void* user, bool has_fix, double latitude, double longitude, float accuracy_m); void* user; void (*drop)(void* user); } kiln_fn_location;
KILN_API void kiln_current_location(kiln_fn_location done);
KILN_API bool kiln_last_known_location(double* latitude, double* longitude);
typedef struct kiln_fn_biometric { void (*call)(void* user, bool succeeded, int32_t error_code, const char* message); void* user; void (*drop)(void* user); } kiln_fn_biometric;
KILN_API int32_t kiln_can_authenticate(int32_t authenticators);
KILN_API void kiln_authenticate(const char* title, const char* subtitle, const char* negative_button, int32_t authenticators, kiln_fn_biometric done);

/* The launch splash screen (kiln.toml's [splash]) stays until the first frame is on
 * screen, and while this is set (core-splashscreen's setKeepOnScreenCondition). */
KILN_API void kiln_keep_splash_screen(bool keep);

/* Runs fn once on the main thread, soon and in the order given; from any thread. It is how a camera
 * frame, a sound or work of the app's own sets a state. A remembered state goes away with its
 * content: use one of kiln_state_*_new where fn may run after that. */
KILN_API void kiln_post(kiln_fn fn);

/* Logging: logcat on Android (android.util.Log priorities: 2 verbose, 3 debug, 4 info, 5 warn,
 * 6 error; below info only for tags enabled with setprop log.tag.<tag>), stderr elsewhere. */
typedef enum kiln_log_level { KILN_LOG_VERBOSE = 2, KILN_LOG_DEBUG, KILN_LOG_INFO, KILN_LOG_WARN, KILN_LOG_ERROR } kiln_log_level;
KILN_API void kiln_log(kiln_log_level level, const char* tag, const char* message);
KILN_API bool kiln_log_is_loggable(kiln_log_level level, const char* tag);

/* System trace sections (Perfetto, systrace; ATrace on Android): begin and end nest on one
 * thread; a counter plots a value. Cheap when no trace is being recorded. */
KILN_API void kiln_trace_begin(const char* name);
KILN_API void kiln_trace_end(void);
KILN_API void kiln_trace_counter(const char* name, int64_t value);
/* Whether a trace is being recorded. */
KILN_API bool kiln_trace_enabled(void);
/* A section that may end on another thread; the cookie tells those of one name apart. */
KILN_API void kiln_trace_async_begin(const char* name, int32_t cookie);
KILN_API void kiln_trace_async_end(const char* name, int32_t cookie);

/* Picture-in-picture (the activity declares android:supportsPictureInPicture="true") and the
 * requested orientation (ActivityInfo.SCREEN_ORIENTATION_*). aspect 0: the platform's;
 * Android allows 2.39:1 to 1:2.39. kiln_is_in_picture_in_picture observes: content that reads
 * it recomposes when the mode changes. */
KILN_API bool kiln_enter_picture_in_picture(int32_t aspect_width, int32_t aspect_height);
KILN_API bool kiln_set_picture_in_picture_params(int32_t aspect_width, int32_t aspect_height, bool auto_enter);
KILN_API bool kiln_is_in_picture_in_picture(void);
KILN_API void kiln_set_requested_orientation(int32_t orientation);

/* App resources (the app's Android res/ folder) by name: on Android the app's
 * Resources, on the desktop the tables built from the same folder. Read inside content they
 * follow the configuration (locale, night mode). Strings are valid until the next call on this
 * thread that returns a string; NULL / false when the app has no such resource. */
typedef enum kiln_format_arg_kind { KILN_FORMAT_STRING, KILN_FORMAT_INT, KILN_FORMAT_DOUBLE } kiln_format_arg_kind;
typedef struct kiln_format_arg { kiln_format_arg_kind kind; const char* s; int64_t i; double d; } kiln_format_arg;
#define KILN_FORMAT_S(x) (KILN_LITERAL_(kiln_format_arg){ KILN_FORMAT_STRING, (x), 0, 0 })
#define KILN_FORMAT_I(x) (KILN_LITERAL_(kiln_format_arg){ KILN_FORMAT_INT, NULL, (int64_t)(x), 0 })
#define KILN_FORMAT_D(x) (KILN_LITERAL_(kiln_format_arg){ KILN_FORMAT_DOUBLE, NULL, 0, (double)(x) })
/* stringResource(id, args): String.format(locale, ...) with the args (count 0: as written). */
KILN_API const char* kiln_string_resource(const char* name, const kiln_format_arg* args, size_t count);
/* pluralStringResource(id, quantity, args). */
KILN_API const char* kiln_plural_string_resource(const char* name, int32_t quantity, const kiln_format_arg* args, size_t count);
/* String.format in a language (NULL or empty: the user's), with its digits and separators:
 * "%s has %,d notes", "%2$s". Never NULL. */
KILN_API const char* kiln_format_text(const char* pattern, const kiln_format_arg* args, size_t count, const char* language);
/* An item of a string array (NULL past its end). */
KILN_API const char* kiln_string_array_resource(const char* name, size_t index);
KILN_API size_t kiln_string_array_resource_size(const char* name);
/* An item of an integer array (0 past its end). */
KILN_API int32_t kiln_integer_array_resource(const char* name, size_t index);
KILN_API size_t kiln_integer_array_resource_size(const char* name);
KILN_API bool kiln_color_resource(const char* name, kiln_color* out);
KILN_API bool kiln_dimension_resource(const char* name, float* out_dp);
KILN_API bool kiln_integer_resource(const char* name, int32_t* out);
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
KILN_API kiln_modifier* kiln_mod_toggleable(kiln_modifier* m, bool value, bool enabled, kiln_fn_bool on_value_change);
KILN_API kiln_modifier* kiln_mod_selectable(kiln_modifier* m, bool selected, bool enabled, kiln_fn on_click);
/* Focus. A focus requester moves focus to the focusable after kiln_mod_focus_requester in its
 * chain (or inside it); remembered at the call. */
typedef struct kiln_focus_requester kiln_focus_requester;
KILN_API kiln_focus_requester* kiln_remember_focus_requester(kiln_key key);
KILN_API bool kiln_focus_requester_request_focus(kiln_focus_requester* requester);   /* false: nothing focusable */
KILN_API kiln_modifier* kiln_mod_focus_requester(kiln_modifier* m, kiln_focus_requester* requester);
KILN_API kiln_modifier* kiln_mod_focusable(kiln_modifier* m, bool enabled);
/* on_change gets whether the first focus target after it is focused. */
KILN_API kiln_modifier* kiln_mod_on_focus_changed(kiln_modifier* m, kiln_fn_bool on_change);
/* LocalFocusManager.clearFocus: valid inside content. */
KILN_API void kiln_clear_focus(bool force);
/* Nested scrolling: a connection (a top app bar's scroll behaviour gives one) sees the scrolls of
 * the content below the modified element. */
typedef struct kiln_nested_scroll_connection kiln_nested_scroll_connection;
KILN_API kiln_modifier* kiln_mod_nested_scroll(kiln_modifier* m, const kiln_nested_scroll_connection* connection);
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

typedef struct kiln_draw_scope kiln_draw_scope;
typedef struct kiln_fn_draw { void (*call)(void* user, kiln_draw_scope* scope); void* user; void (*drop)(void* user); } kiln_fn_draw;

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
KILN_API kiln_path* kiln_path_copy(const kiln_path* path);
/* The path becomes what the other is, its fill too. */
KILN_API void kiln_path_assign(kiln_path* path, const kiln_path* other);
/* A shape of your own: `build` adds its outline to the empty path, for an element of this size (px). */
typedef struct kiln_fn_shape_path { void (*call)(void* user, kiln_path* path, kiln_size size, bool rtl); void* user; void (*drop)(void* user); } kiln_fn_shape_path;
KILN_API kiln_shape* kiln_shape_path(kiln_fn_shape_path build);
/* The `d` of an SVG path: "M10 10h80v80z". */
KILN_API kiln_path* kiln_path_from_svg(const char* data);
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

KILN_API kiln_size kiln_draw_scope_size(const kiln_draw_scope* scope);
KILN_API float kiln_draw_scope_density(const kiln_draw_scope* scope);   /* px per dp */
KILN_API bool kiln_draw_scope_is_rtl(const kiln_draw_scope* scope);
KILN_API void kiln_draw_rect(kiln_draw_scope* scope, kiln_color color, kiln_offset top_left, kiln_size size, const kiln_draw_style* style);
KILN_API void kiln_draw_round_rect(kiln_draw_scope* scope, kiln_color color, kiln_offset top_left, kiln_size size, float corner_radius,
                                   const kiln_draw_style* style);
/* radius < 0: half the smaller side. */
KILN_API void kiln_draw_circle(kiln_draw_scope* scope, kiln_color color, kiln_offset center, float radius, const kiln_draw_style* style);
KILN_API void kiln_draw_oval(kiln_draw_scope* scope, kiln_color color, kiln_offset top_left, kiln_size size, const kiln_draw_style* style);
KILN_API void kiln_draw_arc(kiln_draw_scope* scope, kiln_color color, float start_angle, float sweep_angle, bool use_center,
                            kiln_offset top_left, kiln_size size, const kiln_draw_style* style);
KILN_API void kiln_draw_line(kiln_draw_scope* scope, kiln_color color, kiln_offset start, kiln_offset end, float stroke_width,
                             kiln_stroke_cap cap);
KILN_API void kiln_draw_path(kiln_draw_scope* scope, const kiln_path* path, kiln_color color, const kiln_draw_style* style);
KILN_API void kiln_draw_image(kiln_draw_scope* scope, const kiln_image_bitmap* image, kiln_offset top_left, float alpha);
/* Transform and clip until the matching restore. */
KILN_API void kiln_draw_save(kiln_draw_scope* scope);
KILN_API void kiln_draw_restore(kiln_draw_scope* scope);
KILN_API void kiln_draw_translate(kiln_draw_scope* scope, float dx, float dy);
KILN_API void kiln_draw_rotate(kiln_draw_scope* scope, float degrees, kiln_offset pivot);
KILN_API void kiln_draw_scale(kiln_draw_scope* scope, float sx, float sy, kiln_offset pivot);
KILN_API void kiln_draw_clip_rect(kiln_draw_scope* scope, kiln_rect rect, float corner_radius);
KILN_API void kiln_draw_clip_path(kiln_draw_scope* scope, const kiln_path* path);
KILN_API void kiln_draw_multiply_alpha(kiln_draw_scope* scope, float alpha);
/* drawWithContent's scope: draws what the modifier wraps (nothing in other scopes). */
KILN_API void kiln_draw_content(kiln_draw_scope* scope);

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
typedef struct kiln_measure_scope kiln_measure_scope;
typedef struct kiln_measurable kiln_measurable;
typedef struct kiln_placeable kiln_placeable;
typedef struct kiln_placement_scope kiln_placement_scope;
typedef struct kiln_measure_result kiln_measure_result;   /* from kiln_measure_scope_layout, returned to kiln */
typedef struct kiln_fn_place { void (*call)(void* user, kiln_placement_scope* scope); void* user; void (*drop)(void* user); } kiln_fn_place;
typedef struct kiln_fn_measure {
    kiln_measure_result* (*call)(void* user, kiln_measure_scope* scope, kiln_measurable* const* measurables, size_t count,
                                 kiln_int_constraints constraints);
    void* user; void (*drop)(void* user);
} kiln_fn_measure;
typedef struct kiln_fn_layout_modifier {
    kiln_measure_result* (*call)(void* user, kiln_measure_scope* scope, kiln_measurable* measurable, kiln_int_constraints constraints);
    void* user; void (*drop)(void* user);
} kiln_fn_layout_modifier;
KILN_API float kiln_measure_scope_density(const kiln_measure_scope* scope);   /* px per dp */
KILN_API bool kiln_measure_scope_is_rtl(const kiln_measure_scope* scope);
/* layout(width, height) { place }: the result to return from the measure callback. */
KILN_API kiln_measure_result* kiln_measure_scope_layout(kiln_measure_scope* scope, int32_t width, int32_t height, kiln_fn_place place);
/* The layout says where a line is in it, or where a ruler is for all inside it, px. Give back the result. */
KILN_API kiln_measure_result* kiln_measure_result_set_line(kiln_measure_result* result, const kiln_alignment_line* line, int32_t position);
typedef struct kiln_ruler kiln_ruler;
KILN_API kiln_measure_result* kiln_measure_result_set_ruler(kiln_measure_result* result, const kiln_ruler* ruler, float position);
/* This measure finds out where all will be; the one after it moves there (kiln_lookahead_layout). */
KILN_API bool kiln_measure_scope_is_looking_ahead(const kiln_measure_scope* scope);
/* Each measurable is measured at most once per measure. */
KILN_API kiln_placeable* kiln_measurable_measure(kiln_measurable* measurable, kiln_int_constraints constraints);
KILN_API int32_t kiln_measurable_min_intrinsic_width(kiln_measurable* measurable, int32_t height);
KILN_API int32_t kiln_measurable_max_intrinsic_width(kiln_measurable* measurable, int32_t height);
KILN_API int32_t kiln_measurable_min_intrinsic_height(kiln_measurable* measurable, int32_t width);
KILN_API int32_t kiln_measurable_max_intrinsic_height(kiln_measurable* measurable, int32_t width);
KILN_API const char* kiln_measurable_layout_id(const kiln_measurable* measurable);   /* kiln_mod_layout_id's, or NULL */
KILN_API float kiln_measurable_layout_number(const kiln_measurable* measurable, const char* name, float fallback);   /* kiln_mod_layout_number's */
KILN_API int32_t kiln_placeable_width(const kiln_placeable* placeable);
KILN_API int32_t kiln_placeable_height(const kiln_placeable* placeable);
/* The line's position from the top-left, or INT32_MIN when the placeable has none. */
KILN_API int32_t kiln_placeable_get(kiln_placeable* placeable, const kiln_alignment_line* line);
KILN_API void kiln_place(kiln_placement_scope* scope, kiln_placeable* placeable, int32_t x, int32_t y);
/* placeRelative: x mirrored in RTL. */
KILN_API void kiln_place_relative(kiln_placement_scope* scope, kiln_placeable* placeable, int32_t x, int32_t y);
/* z: over those with a lower one, whatever their order (0). */
KILN_API void kiln_place_at(kiln_placement_scope* scope, kiln_placeable* placeable, int32_t x, int32_t y, float z);
/* What `place` places is scrolled there: elements that animate their place do not follow it. */
KILN_API void kiln_placement_scope_scrolled(kiln_placement_scope* scope, kiln_fn place);
/* The layout that is placing, or NULL when it is not known yet. Reading it places again when it moves. */
KILN_API const kiln_layout_coordinates* kiln_placement_scope_coordinates(kiln_placement_scope* scope);
/* Rulers: lines a layout gives to everything inside it, however deep, read while placing. A ruler of your
 * own is the same one for the same name; a vertical one is a distance from the left. Never freed. */
KILN_API const kiln_ruler* kiln_ruler_named(const char* name, bool vertical);
/* One edge of the system's insets: side KILN_SIDES_LEFT, _TOP, _RIGHT or _BOTTOM. NULL for KILN_INSETS_NONE. */
KILN_API const kiln_ruler* kiln_window_insets_ruler(kiln_window_insets_type type, uint32_t side);
KILN_API float kiln_placement_scope_ruler(kiln_placement_scope* scope, const kiln_ruler* ruler, float fallback);
/* fitInside: the element takes the room between four rulers (where it has bounded room, else it is centred on
 * it). fitOutside: the room between its bounds and the first of them that leaves some. */
KILN_API kiln_modifier* kiln_mod_fit_inside(kiln_modifier* m, const kiln_ruler* left, const kiln_ruler* top, const kiln_ruler* right, const kiln_ruler* bottom);
KILN_API kiln_modifier* kiln_mod_fit_outside(kiln_modifier* m, const kiln_ruler* left, const kiln_ruler* top, const kiln_ruler* right, const kiln_ruler* bottom);
/* Layout: content's children measured and placed by `measure`. */
KILN_API void kiln_layout(kiln_key key, const kiln_modifier* modifier, kiln_fn content, kiln_fn_measure measure);
KILN_API kiln_modifier* kiln_mod_layout(kiln_modifier* m, kiln_fn_layout_modifier measure);
KILN_API kiln_modifier* kiln_mod_layout_id(kiln_modifier* m, const char* id);

typedef struct kiln_box_options {
    size_t size;
    kiln_alignment content_alignment;   /* top start */
    bool propagate_min_constraints;     /* false */
} kiln_box_options;
KILN_API void kiln_box_options_init(kiln_box_options* options);
KILN_API void kiln_box(kiln_key key, const kiln_modifier* modifier, const kiln_box_options* options, kiln_fn content);

typedef struct kiln_row_options {
    size_t size;
    kiln_arrangement horizontal_arrangement;   /* start */
    float vertical_alignment;                  /* KILN_ALIGN_START (top) */
} kiln_row_options;
KILN_API void kiln_row_options_init(kiln_row_options* options);
KILN_API void kiln_row(kiln_key key, const kiln_modifier* modifier, const kiln_row_options* options, kiln_fn content);

typedef struct kiln_column_options {
    size_t size;
    kiln_arrangement vertical_arrangement;     /* top */
    float horizontal_alignment;                /* KILN_ALIGN_START */
} kiln_column_options;
KILN_API void kiln_column_options_init(kiln_column_options* options);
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
KILN_API int32_t kiln_text_layout_result_line_for_vertical_position(const kiln_text_layout_result* layout, float y);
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
    kiln_fn_str content;
} kiln_inline_content;

typedef struct kiln_text_options {
    size_t size;
    kiln_text_overflow overflow;   /* clip */
    bool soft_wrap;                /* true */
    int32_t max_lines;             /* INT32_MAX */
    int32_t min_lines;             /* 1 */
    kiln_fn_text_layout on_text_layout;   /* after each layout */
    const kiln_inline_content* inline_content;   /* for the annotated text's inline content ranges */
    size_t inline_content_count;
} kiln_text_options;
KILN_API void kiln_text_options_init(kiln_text_options* options);
/* BasicText. style NULL: the default style (no theme; Material's Text is kiln_m3_text). */
KILN_API void kiln_basic_text(kiln_key key, const char* utf8, const kiln_modifier* modifier,
                              const kiln_text_style* style, const kiln_text_options* options);

/* Text with styled ranges and links (AnnotatedString), made with a builder. A style pushed
 * applies to the text appended until its pop; text styles contribute their span part (colour,
 * size, weight, decoration, ...). */
typedef struct kiln_annotated_string kiln_annotated_string;   /* refcounted */
typedef struct kiln_text_builder kiln_text_builder;           /* owned by the caller */
KILN_API kiln_text_builder* kiln_text_builder_new(void);
KILN_API void kiln_text_builder_append(kiln_text_builder* b, const char* utf8);
KILN_API void kiln_text_builder_push_style(kiln_text_builder* b, const kiln_text_style* style);
/* A link: opened by the platform, or `on_click` (called with the url) handles it. */
KILN_API void kiln_text_builder_push_link_url(kiln_text_builder* b, const char* url, kiln_fn_str on_click);
/* A clickable range: on_click gets the tag. */
KILN_API void kiln_text_builder_push_link_clickable(kiln_text_builder* b, const char* tag, kiln_fn_str on_click);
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
 * (kiln_text_options.inline_content). */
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
KILN_API kiln_annotated_string* kiln_annotated_string_from_html(const char* html, const kiln_text_style* link_style, kiln_fn_str on_link);
KILN_API const char* kiln_annotated_string_text(const kiln_annotated_string* s);
KILN_API int32_t kiln_annotated_string_length(const kiln_annotated_string* s);   /* UTF-16 units */
/* The value of the annotation with this tag at a place in the text; NULL: there is none. */
KILN_API const char* kiln_annotated_string_annotation(const kiln_annotated_string* s, const char* tag, int32_t offset);
KILN_API void kiln_basic_text_annotated(kiln_key key, const kiln_annotated_string* text, const kiln_modifier* modifier,
                                        const kiln_text_style* style, const kiln_text_options* options);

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
KILN_API void kiln_image_options_init(kiln_image_options* options);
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
    int32_t crossfade_millis;          /* a load not from memory fades in from the placeholder; 0: none */
    bool circle_crop;                  /* CircleCropTransformation */
    float corner_radius;               /* RoundedCornersTransformation, px; 0: none */
} kiln_async_image_options;
KILN_API void kiln_async_image_options_init(kiln_async_image_options* options);
KILN_API void kiln_async_image(kiln_key key, const char* model, const char* content_description,
                               const kiln_modifier* modifier, const kiln_async_image_options* options);

/* Media: a player remembered at the call (released when it leaves the composition), its video
 * in kiln_video_surface, and a camera's live preview (android.permission.CAMERA granted first).
 * Sources: asset:///path, file paths, content:// and http(s):// URIs. Reading the state inside
 * content recomposes when it changes. */
typedef struct kiln_player kiln_player;
typedef enum kiln_playback_state { KILN_PLAYBACK_IDLE, KILN_PLAYBACK_BUFFERING, KILN_PLAYBACK_READY, KILN_PLAYBACK_ENDED } kiln_playback_state;
typedef struct kiln_player_state {
    kiln_playback_state state;
    bool play_when_ready, is_playing, has_video, has_audio;
    int64_t position_ms, duration_ms;   /* duration -1: unknown */
    int32_t video_width, video_height, rotation_degrees;
    const char* error;                  /* "" unless it failed; valid until the next call */
    /* The playlist, and what plays (strings valid until the next call). */
    int32_t current_media_item_index, media_item_count;
    bool has_next_media_item, has_previous_media_item;
    int32_t repeat_mode;                /* kiln_repeat_mode */
    bool shuffle_mode_enabled;
    float playback_speed;
    int64_t buffered_position_ms;
    const char* current_media_id;
    const char* title;                  /* the current item's (its metadata over the stream's) */
    float pixel_width_height_ratio;     /* of the video as shown (video_width x video_height) */
    const char* cues;                   /* the subtitles showing now, one line per cue; "" none */
    /* A live HLS or DASH stream, whether its window moves, and how far behind the live edge
     * playback is (-1: not known). */
    bool is_live, is_dynamic;
    int64_t live_offset_ms;
} kiln_player_state;
typedef enum kiln_repeat_mode { KILN_REPEAT_OFF, KILN_REPEAT_ONE, KILN_REPEAT_ALL } kiln_repeat_mode;

/* A playlist item (media::MediaItem): uri required, the rest NULL / -1 when unset. Subtitles
 * (WebVTT, SubRip) show in kiln_video_surface; selection_flags: 1 default, 2 forced. */
typedef struct kiln_subtitle {
    const char* uri;
    const char* mime_type;              /* "text/vtt", "application/x-subrip"; NULL: by extension */
    const char* language;
    const char* label;
    int32_t selection_flags, role_flags;
} kiln_subtitle;
typedef struct kiln_media_item {
    size_t size;
    const char* uri;
    const char* media_id;
    const char* mime_type;
    const char* title;
    const char* artist;
    const char* artwork_uri;
    int64_t clip_start_ms;              /* 0 */
    int64_t clip_end_ms;                /* -1: to the end */
    const kiln_subtitle* subtitles;
    size_t subtitle_count;
    /* A live stream's offset from the live edge to keep, its bounds, and the speeds that may keep
     * it (MediaItem.LiveConfiguration); -1 / 0: from the media. */
    int64_t live_target_offset_ms, live_min_offset_ms, live_max_offset_ms;
    float live_min_playback_speed, live_max_playback_speed;
} kiln_media_item;
KILN_API void kiln_media_item_init(kiln_media_item* item);
/* UUID bytes use standard most-significant-byte-first order. A forced license URL
 * overrides a URL supplied by the DRM plugin or manifest. Headers are copied. */
typedef struct kiln_drm_header {
    const char* name;
    const char* value;
} kiln_drm_header;
typedef struct kiln_media_drm_configuration {
    size_t size;
    uint8_t scheme_uuid[16];
    const char* license_uri;
    const kiln_drm_header* headers;
    size_t header_count;
    bool force_default_license_uri;
} kiln_media_drm_configuration;
KILN_API void kiln_media_drm_configuration_init(kiln_media_drm_configuration* options);
/* Initialize this extended configuration, supply the app-owned ID, then assign &base to
 * kiln_media_item_with_drm.drm. The playlist copies the ID before returning. Empty IDs are
 * invalid and never turn an offline item into a streaming-license request. */
typedef struct kiln_media_offline_drm_configuration {
    kiln_media_drm_configuration base;
    const uint8_t* key_set_id;
    size_t key_set_id_size;
} kiln_media_offline_drm_configuration;
KILN_API void kiln_media_offline_drm_configuration_init(kiln_media_offline_drm_configuration* options);
/* Blocking operations on app-owned offline licenses. Use a worker and serialize calls and
 * disposal on each manager. A call may be cancelled from another thread; free it only after
 * the worker returns. Existing media DRM configuration layout remains unchanged. */
typedef struct kiln_offline_drm kiln_offline_drm;
typedef struct kiln_offline_drm_call kiln_offline_drm_call;
typedef enum kiln_offline_drm_operation {
    KILN_OFFLINE_DRM_ACQUIRE, KILN_OFFLINE_DRM_RENEW, KILN_OFFLINE_DRM_RELEASE, KILN_OFFLINE_DRM_QUERY
} kiln_offline_drm_operation;
typedef struct kiln_offline_drm_request {
    size_t size;
    int32_t operation;
    /* Init data for ACQUIRE; an opaque key-set ID for every other operation. */
    const uint8_t* data;
    size_t data_size;
    const char* mime_type;           /* ACQUIRE only */
    const char* manifest_license_uri;/* ACQUIRE only; used when the plugin has no URL */
} kiln_offline_drm_request;
typedef struct kiln_offline_drm_result {
    int32_t error;                  /* 0 on success; otherwise playback error code */
    const char* error_message;
    const uint8_t* key_set_id;       /* ACQUIRE or RENEW result; copy before returning */
    size_t key_set_id_size;
    bool expired;                  /* QUERY result */
    int64_t license_seconds, playback_seconds; /* -1 when not reported by the plugin */
} kiln_offline_drm_result;
typedef struct kiln_fn_offline_drm_result {
    void (*call)(void* user, const kiln_offline_drm_result* result);
    void* user;
    void (*drop)(void* user);
} kiln_fn_offline_drm_result;
/* Configuration must be the streaming-shaped base; pass offline IDs to execute instead. */
KILN_API kiln_offline_drm* kiln_offline_drm_create(const kiln_media_drm_configuration* config, int32_t* error);
KILN_API void kiln_offline_drm_free(kiln_offline_drm* licenses);
KILN_API kiln_offline_drm_call* kiln_offline_drm_call_new(void);
KILN_API void kiln_offline_drm_call_cancel(kiln_offline_drm_call* call);
KILN_API void kiln_offline_drm_call_free(kiln_offline_drm_call* call);
KILN_API void kiln_offline_drm_request_init(kiln_offline_drm_request* request);
/* NULL call makes the operation uncancellable. Result and callback drop run before returning
 * on the calling worker. A call handle belongs to one operation only. */
KILN_API void kiln_offline_drm_execute(kiln_offline_drm* licenses, const kiln_offline_drm_request* request,
    kiln_offline_drm_call* call, kiln_fn_offline_drm_result result);

/* A separate item wrapper keeps the old kiln_media_item array layout unchanged. Initialize
 * item with kiln_media_item_init. NULL drm means there is no DRM session for this item. */
typedef struct kiln_media_item_with_drm {
    kiln_media_item item;
    const kiln_media_drm_configuration* drm;
} kiln_media_item_with_drm;
KILN_API kiln_player* kiln_remember_player(kiln_key key);
KILN_API void kiln_player_set_media_uri(kiln_player* player, const char* uri);
KILN_API void kiln_player_play(kiln_player* player);
KILN_API void kiln_player_pause(kiln_player* player);
KILN_API void kiln_player_seek_to(kiln_player* player, int64_t position_ms);
/* The item's default position: a live stream's live edge less its target offset. */
KILN_API void kiln_player_seek_to_default_position(kiln_player* player);
KILN_API void kiln_player_set_repeat(kiln_player* player, bool repeat);
KILN_API void kiln_player_set_volume(kiln_player* player, float volume);
KILN_API void kiln_player_get_state(kiln_player* player, kiln_player_state* out);
/* The playlist (Player): items replace the playlist (reset_position: from the first item's
 * start, else keeping the current index and position), are added at an index (-1: the end),
 * moved or removed by [from, to). Prepare loads it; stop goes back to idle. */
KILN_API void kiln_player_set_media_items(kiln_player* player, const kiln_media_item* items, size_t count, bool reset_position);
KILN_API void kiln_player_add_media_items(kiln_player* player, int32_t index, const kiln_media_item* items, size_t count);
KILN_API void kiln_player_set_media_items_with_drm(kiln_player* player, const kiln_media_item_with_drm* items, size_t count, bool reset_position);
KILN_API void kiln_player_add_media_items_with_drm(kiln_player* player, int32_t index, const kiln_media_item_with_drm* items, size_t count);
typedef enum kiln_drm_playback_flag { KILN_DRM_MULTI_SESSION = 1 } kiln_drm_playback_flag;
/* One flags value per item, or NULL for all defaults. Multi-session requires streaming DRM;
 * unknown flags or conflicting offline/multi-session settings leave the playlist unchanged. */
KILN_API bool kiln_player_set_media_items_with_drm_flags(kiln_player* player, const kiln_media_item_with_drm* items,
    size_t count, const uint32_t* flags, bool reset_position);
KILN_API bool kiln_player_add_media_items_with_drm_flags(kiln_player* player, int32_t index,
    const kiln_media_item_with_drm* items, size_t count, const uint32_t* flags);
KILN_API void kiln_player_move_media_items(kiln_player* player, int32_t from, int32_t to, int32_t new_index);
KILN_API void kiln_player_remove_media_items(kiln_player* player, int32_t from, int32_t to);
KILN_API void kiln_player_prepare(kiln_player* player);
KILN_API void kiln_player_stop(kiln_player* player);
KILN_API void kiln_player_seek_to_media_item(kiln_player* player, int32_t index, int64_t position_ms);
/* seekToNext / seekToPrevious (the previous item within 3 s of the start, else its start),
 * seekBack 5 s and seekForward 15 s. */
KILN_API void kiln_player_seek_to_next(kiln_player* player);
KILN_API void kiln_player_seek_to_previous(kiln_player* player);
KILN_API void kiln_player_seek_back(kiln_player* player);
KILN_API void kiln_player_seek_forward(kiln_player* player);
KILN_API void kiln_player_set_repeat_mode(kiln_player* player, kiln_repeat_mode mode);
KILN_API void kiln_player_set_shuffle_mode_enabled(kiln_player* player, bool enabled);
/* Faster or slower (more than 0), the pitch kept unless pitch says otherwise (1). */
KILN_API void kiln_player_set_playback_parameters(kiln_player* player, float speed, float pitch);

/* Tracks (getCurrentTracks): each track of the current item with its group (Tracks::Group::id),
 * type (1 audio, 2 video, 3 text), language and whether it plays. Track selection: preferred
 * languages (most preferred first), a type turned off, or one track picked (an override; track
 * -1: none of its type; group NULL: the override for the type removed). */
typedef struct kiln_track {
    const char* group_id;
    int32_t type;
    int32_t index;                      /* in its group */
    const char* language;
    const char* label;
    const char* mime_type;
    bool supported, selected;
} kiln_track;
KILN_API size_t kiln_player_track_count(kiln_player* player);
KILN_API bool kiln_player_get_track(kiln_player* player, size_t i, kiln_track* out);   /* strings valid until the next call */
KILN_API void kiln_player_set_preferred_audio_languages(kiln_player* player, const char* const* languages, size_t count);
KILN_API void kiln_player_set_preferred_text_languages(kiln_player* player, const char* const* languages, size_t count);
KILN_API void kiln_player_set_track_type_disabled(kiln_player* player, int32_t type, bool disabled);
KILN_API void kiln_player_select_track(kiln_player* player, int32_t type, const char* group_id, int32_t track);
/* The largest video to choose (-1: no limit; setMaxVideoSize), its highest bitrate (-1: no
 * limit), and the viewport it shows in (-1 x -1: the display's size). */
KILN_API void kiln_player_set_max_video_size(kiln_player* player, int32_t max_width, int32_t max_height);
KILN_API void kiln_player_set_max_video_bitrate(kiln_player* player, int32_t max_bitrate);
KILN_API void kiln_player_set_viewport_size(kiln_player* player, int32_t width, int32_t height, bool orientation_may_change);
/* Audio focus (usage and content type: AudioAttributes.USAGE_* / CONTENT_TYPE_*; only media 1
 * and game 14 can be handled) and pausing when headphones are unplugged. */
KILN_API void kiln_player_set_audio_attributes(kiln_player* player, int32_t usage, int32_t content_type, bool handle_audio_focus);
KILN_API void kiln_player_set_handle_audio_becoming_noisy(kiln_player* player, bool handle);

/* Speech (speech::TextToSpeech, speech::SpeechRecognizer), remembered at the call and released
 * when it leaves the composition. Text to speech binds to the user's engine (or the package
 * named); speech asked for meanwhile waits for it. A listener set while it binds hears
 * KILN_TTS_ENGINE_READY or KILN_TTS_ENGINE_FAILED (utterance_id NULL); then each utterance's progress (a: the error
 * for KILN_TTS_ERROR, interrupted for KILN_TTS_STOP, the start for KILN_TTS_RANGE_START with b
 * its end). Recognition needs android.permission.RECORD_AUDIO; its listener gets the best
 * candidate as text for KILN_RECOGNITION_PARTIAL and _RESULTS, and value: the level in dB for
 * _RMS, the error (SpeechRecognizer.ERROR_*; 100: no service) for _ERROR. */
typedef struct kiln_tts kiln_tts;
typedef enum kiln_tts_event {
    KILN_TTS_START, KILN_TTS_DONE, KILN_TTS_ERROR, KILN_TTS_STOP, KILN_TTS_RANGE_START,
    KILN_TTS_ENGINE_READY, KILN_TTS_ENGINE_FAILED,
} kiln_tts_event;
typedef struct kiln_fn_tts_event { void (*call)(void* user, kiln_tts_event event, const char* utterance_id, int32_t a, int32_t b); void* user; void (*drop)(void* user); } kiln_fn_tts_event;
KILN_API kiln_tts* kiln_remember_tts(kiln_key key, const char* engine);
KILN_API void kiln_tts_set_listener(kiln_tts* tts, kiln_fn_tts_event listener);
/* 0 binding to the engine, 1 ready, 2 no engine. */
KILN_API int32_t kiln_tts_status(kiln_tts* tts);
/* utterance_id may be NULL; flush: drop what is queued and stop the current speech. */
KILN_API bool kiln_tts_speak(kiln_tts* tts, const char* text, bool flush, const char* utterance_id);
KILN_API void kiln_tts_stop(kiln_tts* tts);
KILN_API bool kiln_tts_is_speaking(kiln_tts* tts);
KILN_API void kiln_tts_set_speech_rate(kiln_tts* tts, float rate);
KILN_API void kiln_tts_set_pitch(kiln_tts* tts, float pitch);
/* A BCP 47 tag; TextToSpeech.LANG_* (negative: missing data or not supported). */
KILN_API int32_t kiln_tts_set_language(kiln_tts* tts, const char* language_tag);

typedef struct kiln_speech_recognizer kiln_speech_recognizer;
typedef enum kiln_recognition_event {
    KILN_RECOGNITION_READY, KILN_RECOGNITION_BEGINNING, KILN_RECOGNITION_RMS, KILN_RECOGNITION_END,
    KILN_RECOGNITION_PARTIAL, KILN_RECOGNITION_RESULTS, KILN_RECOGNITION_ERROR,
} kiln_recognition_event;
typedef struct kiln_fn_recognition { void (*call)(void* user, kiln_recognition_event event, const char* text, float value); void* user; void (*drop)(void* user); } kiln_fn_recognition;
KILN_API kiln_speech_recognizer* kiln_remember_speech_recognizer(kiln_key key, bool on_device);
KILN_API void kiln_speech_recognizer_set_listener(kiln_speech_recognizer* recognizer, kiln_fn_recognition listener);
/* language: BCP 47, or NULL for the device's. */
KILN_API void kiln_speech_recognizer_start(kiln_speech_recognizer* recognizer, const char* language, bool partial_results);
KILN_API void kiln_speech_recognizer_stop(kiln_speech_recognizer* recognizer);
KILN_API void kiln_speech_recognizer_cancel(kiln_speech_recognizer* recognizer);
KILN_API bool kiln_speech_recognition_available(bool on_device);
/* A media session for the player: the system's media controls (notification, lock screen,
 * headset buttons) and playback in a media foreground service (the app declares
 * FOREGROUND_SERVICE and FOREGROUND_SERVICE_MEDIA_PLAYBACK). Remembered at the call. */
typedef struct kiln_media_session kiln_media_session;
/* A user rating (media3 Rating): kind 0 heart, 1 thumb, 2 stars (max_stars), 3 percentage. */
typedef struct kiln_fn_rating { void (*call)(void* user, int32_t kind, bool rated, bool liked, int32_t max_stars, float value); void* user; void (*drop)(void* user); } kiln_fn_rating;
/* A controller asks to play (or prepare) media by id, URI or search query (the others empty):
 * return the URI to play, or NULL to refuse (onAddMediaItems). The string is copied. */
typedef struct kiln_fn_media_request { const char* (*call)(void* user, const char* media_id, const char* uri, const char* query); void* user; void (*drop)(void* user); } kiln_fn_media_request;
typedef struct kiln_media_session_options {
    size_t size;
    kiln_fn on_skip_to_previous, on_skip_to_next;   /* buttons shown when set */
    const char* session_activity_uri;              /* the notification's deep link; NULL: launch */
    bool notification;                             /* true */
    kiln_fn_str on_custom_command;                 /* a command button's custom action */
    kiln_fn_rating on_set_rating;
    kiln_fn_media_request on_media_request;        /* unset: requests are refused */
} kiln_media_session_options;
/* media3 CommandButton: a custom action, or a player command (media3's Player.COMMAND_* value:
 * 1 play / pause, 3 stop, 11 seek back, 12 seek forward, 14 shuffle, 15 repeat ...). icon:
 * CommandButton.ICON_* (0xe037 play ...), drawn with media3's drawable unless icon_resource names
 * one of the app's. slots: SLOT_* (1 central, 2 back, 3 forward, 4 back secondary, 5 forward
 * secondary, 6 overflow) in preference order; none: by the icon or command. */
typedef struct kiln_command_button {
    int32_t icon;
    const char* icon_resource;
    const char* display_name;
    const char* custom_action;      /* NULL: player_command */
    int32_t player_command;
    const int32_t* slots;
    size_t slot_count;
    bool enabled;                   /* true */
    int32_t compact_view_index;     /* its place in the collapsed notification (0-2); -1 by its slot */
} kiln_command_button;
KILN_API void kiln_command_button_init(kiln_command_button* button);
KILN_API void kiln_media_session_options_init(kiln_media_session_options* options);
KILN_API kiln_media_session* kiln_remember_media_session(kiln_key key, kiln_player* player, const kiln_media_session_options* options);
KILN_API void kiln_media_session_set_metadata(kiln_media_session* session, const char* title, const char* artist,
                                              const char* album_title, const char* artwork_uri);
/* setMediaButtonPreferences: the notification's and controllers' extra buttons. */
KILN_API void kiln_media_session_set_media_button_preferences(kiln_media_session* session, const kiln_command_button* buttons, size_t count);
/* setSessionExtras: key, value pairs. */
KILN_API void kiln_media_session_set_extras(kiln_media_session* session, const char* const* keys, const char* const* values, size_t count);
KILN_API void kiln_video_surface(kiln_key key, const kiln_modifier* modifier, kiln_player* player, bool keep_aspect_ratio);
/* Dedicated Android secure SurfaceView; not a window flag on the ordinary video surface. */
KILN_API void kiln_protected_video_surface(kiln_key key, const kiln_modifier* modifier, kiln_player* player, bool keep_aspect_ratio);
/* facing: 0 front, 1 back, 2 external. The id is valid until the next call; NULL: none. */
KILN_API const char* kiln_find_camera(int32_t facing);
KILN_API void kiln_camera_preview(kiln_key key, const kiln_modifier* modifier, const char* camera_id);
/* A camera opened with its use cases (media::Camera, CameraX's Camera): still capture when
 * image_capture (capture_mode: 0 maximize quality, 1 minimize latency, 2 zero shutter lag; flash_mode: 0 auto, 1 on,
 * 2 off). Remembered at the call; closed when the call leaves. */
typedef struct kiln_camera kiln_camera;
typedef struct kiln_camera_presence_subscription kiln_camera_presence_subscription;
typedef struct kiln_camera_presence_change {
    const char* const* added;
    size_t added_count;
    const char* const* removed;
    size_t removed_count;
} kiln_camera_presence_change;
typedef struct kiln_fn_camera_presence_change {
    void (*call)(void* user, const kiln_camera_presence_change* change);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_presence_change;
/* Main thread. Owns listener; arrays and strings are borrowed during the call.
 * A busy camera does not leave this list. An open removed camera first reports Closed/error 8. */
KILN_API kiln_camera_presence_subscription* kiln_camera_listen_for_presence(kiln_fn_camera_presence_change listener);
KILN_API void kiln_camera_presence_unsubscribe(kiln_camera_presence_subscription* subscription);
typedef struct kiln_camera_state {
    int32_t type;                       /* 0 pending open, 1 opening, 2 open, 3 closing, 4 closed */
    int32_t error;                      /* CameraState.ERROR_*; 0 none */
    const char* error_message;          /* valid until the next call */
    float zoom_ratio, min_zoom_ratio, max_zoom_ratio, linear_zoom;
    int32_t exposure_index, exposure_min, exposure_max;
    bool torch, has_flash_unit;
} kiln_camera_state;
/* Adjustable on supported sessions when max_level > 1. level is the user's selection, not measured power. */
typedef struct kiln_camera_torch_strength {
    int32_t default_level, max_level, level;
} kiln_camera_torch_strength;
/* A control's outcome: NULL on success, else why it failed. */
typedef struct kiln_fn_camera_done { void (*call)(void* user, const char* error); void* user; void (*drop)(void* user); } kiln_fn_camera_done;
/* A picture: error (ImageCaptureException's code, -1 none), and the file saved or the message. */
typedef struct kiln_fn_picture { void (*call)(void* user, int32_t error, const char* uri_or_message); void* user; void (*drop)(void* user); } kiln_fn_picture;
/* ContextCompat.checkSelfPermission: whether the app holds the permission now. */
KILN_API bool kiln_check_self_permission(const char* permission);
KILN_API kiln_camera* kiln_remember_camera(kiln_key key, const char* camera_id, bool image_capture, int32_t capture_mode, int32_t flash_mode);
/* A camera with video capture too (a Recorder with its default quality selector) when
 * video_capture; image capture as kiln_remember_camera. */
KILN_API kiln_camera* kiln_remember_video_camera(kiln_key key, const char* camera_id, bool image_capture, bool video_capture);
/* CameraX modes; vendor-defined modes use their declared integer value. */
typedef enum kiln_camera_extension_mode {
    KILN_CAMERA_EXTENSION_NONE, KILN_CAMERA_EXTENSION_BOKEH, KILN_CAMERA_EXTENSION_HDR,
    KILN_CAMERA_EXTENSION_NIGHT, KILN_CAMERA_EXTENSION_FACE_RETOUCH, KILN_CAMERA_EXTENSION_AUTO
} kiln_camera_extension_mode;
typedef enum kiln_camera_capture_format {
    KILN_CAMERA_CAPTURE_JPEG, KILN_CAMERA_CAPTURE_JPEG_ULTRA_HDR,
    KILN_CAMERA_CAPTURE_RAW, KILN_CAMERA_CAPTURE_RAW_JPEG
} kiln_camera_capture_format;
typedef enum kiln_camera_still_option {
    KILN_CAMERA_STILL_POSTVIEW = 1
} kiln_camera_still_option;
typedef struct kiln_camera_options {
    size_t size;
    bool image_capture, video_capture, auto_rotation_enabled;
    int32_t capture_mode, flash_mode; /* see kiln_remember_camera */
    int32_t extension_mode;           /* kiln_camera_extension_mode or vendor-defined */
    int32_t image_capture_format;     /* kiln_camera_capture_format */
    uint64_t still_options;           /* kiln_camera_still_option flags */
} kiln_camera_options;
typedef enum kiln_camera_mirror_mode {
    KILN_CAMERA_MIRROR_OFF = 0, KILN_CAMERA_MIRROR_ON = 1, KILN_CAMERA_MIRROR_ON_FRONT_ONLY = 2
} kiln_camera_mirror_mode;
KILN_API void kiln_camera_options_init(kiln_camera_options* options);
KILN_API kiln_camera* kiln_remember_camera_with_options(kiln_key key, const char* camera_id, const kiln_camera_options* options);
typedef enum kiln_camera_analysis_format {
    KILN_CAMERA_ANALYSIS_YUV420 = 1, KILN_CAMERA_ANALYSIS_RGBA8888 = 2,
    KILN_CAMERA_ANALYSIS_NV21 = 3, KILN_CAMERA_ANALYSIS_PRIVATE = 4
} kiln_camera_analysis_format;
typedef enum kiln_camera_analysis_backpressure {
    KILN_CAMERA_ANALYSIS_KEEP_LATEST = 0, KILN_CAMERA_ANALYSIS_BLOCK_PRODUCER = 1
} kiln_camera_analysis_backpressure;
typedef enum kiln_camera_analysis_coordinates {
    KILN_CAMERA_ANALYSIS_ORIGINAL = 0, KILN_CAMERA_ANALYSIS_VIEW = 1, KILN_CAMERA_ANALYSIS_SENSOR = 2
} kiln_camera_analysis_coordinates;
/* Separate options retain the layout and behavior of kiln_camera_options. */
typedef struct kiln_camera_analysis_options {
    size_t size;
    int32_t format, target_width, target_height, backpressure, queue_depth, coordinates;
    bool rotate_output;
} kiln_camera_analysis_options;
typedef struct kiln_camera_analysis_plane {
    const uint8_t* data;
    size_t size;
    int32_t row_stride, pixel_stride;
} kiln_camera_analysis_plane;
/* Borrowed only during the analyzer callback. PRIVATE has no planes. Finish GPU reads before returning. */
typedef struct kiln_camera_analysis_frame {
    int32_t width, height, format, rotation_degrees, plane_count;
    int64_t timestamp_ns;
    kiln_camera_analysis_plane planes[3];
    int32_t crop_left, crop_top, crop_right, crop_bottom;
    bool has_sensor_to_buffer, has_coordinate_transform;
    float sensor_to_buffer[9], coordinate_transform[9]; /* row-major */
    void* hardware_buffer; /* Android AHardwareBuffer*, PRIVATE only */
} kiln_camera_analysis_frame;
typedef struct kiln_fn_camera_analyzer {
    void (*call)(void* user, const kiln_camera_analysis_frame* frame);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_analyzer;
/* Borrows the same frame layout and adds its kiln_camera_flash_state. */
typedef struct kiln_fn_camera_analyzer_with_metadata {
    void (*call)(void* user, const kiln_camera_analysis_frame* frame, int32_t flash_state);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_analyzer_with_metadata;
KILN_API void kiln_camera_analysis_options_init(kiln_camera_analysis_options* options);
KILN_API bool kiln_camera_supports_private_analysis(const char* camera_id);
KILN_API kiln_camera* kiln_remember_camera_with_analysis(kiln_key key, const char* camera_id,
    const kiln_camera_options* options, const kiln_camera_analysis_options* analysis);
/* DEFAULT leaves stabilization at the camera template and uses the device's YUV quirk. */
typedef enum kiln_camera_feature_setting {
    KILN_CAMERA_FEATURE_DEFAULT, KILN_CAMERA_FEATURE_DISABLED, KILN_CAMERA_FEATURE_ENABLED
} kiln_camera_feature_setting;
typedef struct kiln_camera_session_features {
    size_t size;
    int32_t preview_stabilization, video_stabilization, analysis_pixel_shift; /* kiln_camera_feature_setting */
} kiln_camera_session_features;
KILN_API void kiln_camera_session_features_init(kiln_camera_session_features* features);
/* NULL analysis leaves analysis unbound. Nondefault video and analysis settings require the
 * corresponding use case. Changing a feature replaces the remembered session. */
KILN_API kiln_camera* kiln_remember_configured_camera(kiln_key key, const char* camera_id,
    const kiln_camera_options* options, const kiln_camera_analysis_options* analysis,
    const kiln_camera_session_features* features);
typedef enum kiln_camera_stabilization_mode {
    KILN_CAMERA_STABILIZATION_OFF, KILN_CAMERA_STABILIZATION_VIDEO, KILN_CAMERA_STABILIZATION_PREVIEW
} kiln_camera_stabilization_mode;
/* Capabilities of ordinary Camera2 sessions, not a promise for any particular stream combination. */
KILN_API bool kiln_camera_supports_stabilization(const char* camera_id, int32_t mode);
/* Returns false until an explicitly configured session reports a result; it may report OFF
 * even if stabilization was requested. Observes state in composition. The mode pointer may be NULL. */
KILN_API bool kiln_camera_get_stabilization(kiln_camera* camera, int32_t* mode);
/* Exact ordinary Camera2 AE range; a zeroed value keeps the template. */
typedef struct kiln_camera_frame_rate_range { int32_t minimum, maximum; } kiln_camera_frame_rate_range;
/* Returns the total count and copies at most capacity entries when ranges is non-NULL. */
KILN_API size_t kiln_camera_frame_rate_ranges(const char* camera_id, kiln_camera_frame_rate_range* ranges, size_t capacity);
typedef enum kiln_camera_group_feature_kind {
    KILN_CAMERA_GROUP_STABILIZATION, KILN_CAMERA_GROUP_FRAME_RATE, KILN_CAMERA_GROUP_QUALITY, KILN_CAMERA_GROUP_STILL_FORMAT,
    KILN_CAMERA_GROUP_HLG10 /* value and maximum_fps must be zero */
} kiln_camera_group_feature_kind;
typedef enum kiln_camera_group_quality {
    KILN_CAMERA_GROUP_QUALITY_SD, KILN_CAMERA_GROUP_QUALITY_HD, KILN_CAMERA_GROUP_QUALITY_FHD,
    KILN_CAMERA_GROUP_QUALITY_QHD, KILN_CAMERA_GROUP_QUALITY_UHD
} kiln_camera_group_quality;
/* True when a bound recorder has a selected quality. Ignores any output crop or rotation. */
KILN_API bool kiln_camera_get_selected_video_quality(kiln_camera* camera, kiln_camera_group_quality* quality);
/* value is stabilization, quality, still format, or minimum FPS. maximum_fps is for FPS only. */
typedef struct kiln_camera_group_feature { int32_t kind, value, maximum_fps; } kiln_camera_group_feature;
/* On UI. True after a successful feature-group binding, including an empty selection.
 * Writes the total to count and copies up to capacity entries when features is non-NULL. */
KILN_API bool kiln_camera_get_selected_features(kiln_camera* camera, kiln_camera_group_feature* features,
    size_t capacity, size_t* count);
typedef struct kiln_fn_camera_selected_features {
    void (*call)(void* user, const kiln_camera_group_feature* features, size_t count);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_selected_features;
/* Register on UI once per observer. Calls once on main after successful binding, or not at
 * all if the binding fails or is disposed. Always consumes the callback. Items are borrowed. */
KILN_API bool kiln_camera_observe_selected_features(kiln_camera* camera, kiln_fn_camera_selected_features observer);
typedef struct kiln_camera_session_constraints {
    size_t size;
    kiln_camera_frame_rate_range frame_rate;
    const kiln_camera_group_feature* required;
    size_t required_count;
    const kiln_camera_group_feature* preferred;
    size_t preferred_count;
} kiln_camera_session_constraints;
KILN_API void kiln_camera_session_constraints_init(kiln_camera_session_constraints* constraints);
/* Group entries are copied during this call. Group lists and explicit FPS/stabilization are exclusive. */
KILN_API kiln_camera* kiln_remember_camera_with_constraints(kiln_key key, const char* camera_id,
    const kiln_camera_options* options, const kiln_camera_analysis_options* analysis,
    const kiln_camera_session_features* features, const kiln_camera_session_constraints* constraints);
typedef enum kiln_camera_resolution_aspect {
    KILN_CAMERA_RESOLUTION_4_3, KILN_CAMERA_RESOLUTION_16_9
} kiln_camera_resolution_aspect;
typedef enum kiln_camera_resolution_fallback {
    KILN_CAMERA_RESOLUTION_EXACT, KILN_CAMERA_RESOLUTION_HIGHER_THEN_LOWER,
    KILN_CAMERA_RESOLUTION_HIGHER, KILN_CAMERA_RESOLUTION_LOWER_THEN_HIGHER, KILN_CAMERA_RESOLUTION_LOWER
} kiln_camera_resolution_fallback;
/* Reorder or compact the candidate array in place, returning the number of retained entries. */
typedef struct kiln_fn_camera_resolution_filter {
    size_t (*call)(void* user, kiln_int_size* sizes, size_t count, int32_t rotation_degrees);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_resolution_filter;
typedef struct kiln_camera_resolution_selector {
    kiln_camera_resolution_aspect aspect;
    bool exact_aspect, prefer_higher_resolution;
    kiln_int_size bound; /* both zero: unbounded within each aspect */
    kiln_camera_resolution_fallback fallback;
    kiln_fn_camera_resolution_filter filter;
    uint64_t filter_revision; /* change this to rebind when a filter's result can change */
} kiln_camera_resolution_selector;
typedef struct kiln_camera_resolution_options {
    const kiln_camera_resolution_selector* preview;
    const kiln_camera_resolution_selector* still;
    const kiln_camera_resolution_selector* analysis;
    int32_t target_rotation_degrees;
} kiln_camera_resolution_options;
/* Copies selectors for the call and consumes each filter callback. The options are borrowed. */
KILN_API kiln_camera* kiln_remember_camera_with_resolutions(kiln_key key, const char* camera_id,
    const kiln_camera_options* options, const kiln_camera_analysis_options* analysis,
    const kiln_camera_session_features* features, const kiln_camera_session_constraints* constraints,
    const kiln_camera_resolution_options* resolutions);
typedef enum kiln_camera_view_port_scale {
    KILN_CAMERA_VIEW_PORT_FILL_START, KILN_CAMERA_VIEW_PORT_FILL_CENTER, KILN_CAMERA_VIEW_PORT_FILL_END, KILN_CAMERA_VIEW_PORT_FIT
} kiln_camera_view_port_scale;
typedef struct kiln_camera_view_port {
    kiln_int_size aspect_ratio;
    int32_t rotation_degrees;
    kiln_camera_view_port_scale scale;
    bool right_to_left;
} kiln_camera_view_port;
/* Binds a shared sensor crop for preview, analysis, and ordinary JPEG. All option layouts stay unchanged. */
KILN_API kiln_camera* kiln_remember_camera_with_view_port(kiln_key key, const char* camera_id,
    const kiln_camera_options* options, const kiln_camera_analysis_options* analysis,
    const kiln_camera_session_features* features, const kiln_camera_session_constraints* constraints,
    const kiln_camera_resolution_options* resolutions, const kiln_camera_view_port* view_port);
/* Configures the selector for an extension's optional postview. Set KILN_CAMERA_STILL_POSTVIEW
 * to enable delivery. Copies the selectors and consumes all supplied filter callbacks. */
KILN_API kiln_camera* kiln_remember_camera_with_postview_resolution(kiln_key key, const char* camera_id,
    const kiln_camera_options* options, const kiln_camera_resolution_options* resolutions,
    const kiln_camera_view_port* view_port, const kiln_camera_resolution_selector* postview);
/* Video-only feature group: video_capture must be enabled. No preview or still output.
 * Required HLG10 never falls back to SDR. Layout of the constraints struct is unchanged. */
KILN_API kiln_camera* kiln_remember_video_camera_with_constraints(kiln_key key, const char* camera_id,
    const kiln_camera_options* options, const kiln_camera_session_constraints* constraints);
/* Video-only feature group with a sensor aperture applied to the recording. */
KILN_API kiln_camera* kiln_remember_video_camera_with_view_port(kiln_key key, const char* camera_id,
    const kiln_camera_options* options, const kiln_camera_session_constraints* constraints,
    const kiln_camera_view_port* view_port);
/* Called from UI. The callback runs on an analysis worker; never wait on or call UI here.
 * A null callback clears it. Replacing/clearing waits for any active callback to return. */
KILN_API void kiln_camera_set_analyzer(kiln_camera* camera, kiln_fn_camera_analyzer analyzer);
KILN_API void kiln_camera_set_analyzer_with_metadata(kiln_camera* camera, kiln_fn_camera_analyzer_with_metadata analyzer);
KILN_API void kiln_camera_set_analysis_target_rotation(kiln_camera* camera, int32_t degrees);
KILN_API bool kiln_camera_is_extension_available(const char* camera_id, int32_t mode);
typedef struct kiln_camera_extension_state {
    bool has_strength, has_mode;
    int32_t strength, mode;
} kiln_camera_extension_state;
KILN_API void kiln_camera_get_extension_state(kiln_camera* camera, kiln_camera_extension_state* out);
KILN_API bool kiln_camera_set_extension_strength(kiln_camera* camera, int32_t strength);
typedef struct kiln_camera_latency_range {
    int64_t minimum_ms, maximum_ms;
} kiln_camera_latency_range;
KILN_API bool kiln_camera_estimated_capture_latency_range(const char* camera_id, int32_t extension_mode, kiln_camera_latency_range* out);
typedef struct kiln_camera_capture_latency {
    int64_t capture_ms, processing_ms;
    bool has_capture, has_processing;
} kiln_camera_capture_latency;
KILN_API void kiln_camera_get_realtime_capture_latency(kiln_camera* camera, kiln_camera_capture_latency* out);

/* Extension sizes and feature flags are per camera and mode. Borrowed arrays are valid only
 * during the synchronous callback. A null callback can test whether capabilities are available. */
typedef struct kiln_camera_sizes {
    const kiln_int_size* items;
    size_t count;
} kiln_camera_sizes;
typedef struct kiln_camera_extension_capabilities {
    kiln_camera_sizes preview, jpeg, yuv_still, jpeg_ultra_hdr;
    bool strength, current_mode, postview, capture_progress;
    bool zoom_ratio, crop_region, autofocus, af_regions, ae_regions, awb_regions;
    bool flash, torch, exposure_compensation, ae_lock, awb_lock;
} kiln_camera_extension_capabilities;
typedef struct kiln_fn_camera_capabilities {
    void (*call)(void* user, const kiln_camera_extension_capabilities* capabilities);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_capabilities;
KILN_API bool kiln_camera_query_extension_capabilities(const char* camera_id, int32_t mode, kiln_fn_camera_capabilities callback);
/* Ordinary RAW formats. Arrays are borrowed only during the synchronous callback. */
typedef struct kiln_camera_raw_capabilities {
    kiln_camera_sizes raw;
    bool simultaneous_jpeg;
} kiln_camera_raw_capabilities;
typedef struct kiln_fn_camera_raw_capabilities {
    void (*call)(void* user, const kiln_camera_raw_capabilities* capabilities);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_raw_capabilities;
KILN_API bool kiln_camera_query_raw_capabilities(const char* camera_id, kiln_fn_camera_raw_capabilities callback);

/* Flash state of this exposure (not the requested flash or torch setting). */
typedef enum kiln_camera_flash_state {
    KILN_CAMERA_FLASH_UNKNOWN, KILN_CAMERA_FLASH_FIRED, KILN_CAMERA_FLASH_UNAVAILABLE, KILN_CAMERA_FLASH_NOT_FIRED
} kiln_camera_flash_state;
/* A shot reports supported events first, then its result. Borrowed strings, JPEG bytes and
 * bitmap last through the callback. Retain the bitmap explicitly to draw it later. */
typedef enum kiln_camera_picture_event_kind {
    KILN_CAMERA_PICTURE_STARTED, KILN_CAMERA_PICTURE_PROGRESS, KILN_CAMERA_PICTURE_POSTVIEW, KILN_CAMERA_PICTURE_FINISHED
} kiln_camera_picture_event_kind;
typedef struct kiln_camera_picture_event {
    int32_t kind;                  /* kiln_camera_picture_event_kind */
    int32_t progress;              /* 0..100 for PROGRESS */
    kiln_image_bitmap* postview;   /* for POSTVIEW; borrowed */
    int32_t error, rotation, format;/* for FINISHED: error -1 success, capture format enum */
    const char* message;
    const char* saved_uri;
    const uint8_t* jpeg;            /* in-memory capture (when file is null or empty) */
    size_t jpeg_size;
} kiln_camera_picture_event;
typedef struct kiln_fn_camera_picture_event {
    void (*call)(void* user, const kiln_camera_picture_event* event);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_picture_event;
KILN_API void kiln_camera_take_picture_with_events(kiln_camera* camera, const char* file, int32_t display_rotation, kiln_fn_camera_picture_event callback);
/* Picture events with an additional DNG payload. Legacy event layout is unchanged. All pointers
 * are borrowed for the callback. RAW-only uses file for its DNG; RAW+JPEG uses raw_file for DNG
 * and file for JPEG. A null/empty path delivers that image in memory. */
typedef struct kiln_camera_picture_event_with_dng {
    kiln_camera_picture_event event;
    const char* saved_raw_uri;
    const uint8_t* dng;
    size_t dng_size;
} kiln_camera_picture_event_with_dng;
typedef struct kiln_fn_camera_picture_event_with_dng {
    void (*call)(void* user, const kiln_camera_picture_event_with_dng* event);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_picture_event_with_dng;
KILN_API void kiln_camera_take_picture_with_dng(kiln_camera* camera, const char* file, const char* raw_file,
                                               int32_t display_rotation, kiln_fn_camera_picture_event_with_dng callback);
/* Same borrowed image payloads as above plus the exposure's kiln_camera_flash_state. */
typedef struct kiln_fn_camera_picture_event_with_metadata {
    void (*call)(void* user, const kiln_camera_picture_event_with_dng* event, int32_t flash_state);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_picture_event_with_metadata;
KILN_API void kiln_camera_take_picture_with_metadata(kiln_camera* camera, const char* file, const char* raw_file,
    int32_t display_rotation, kiln_fn_camera_picture_event_with_metadata callback);
typedef struct kiln_camera_crop_rect { int32_t left, top, right, bottom; } kiln_camera_crop_rect;
typedef enum kiln_camera_resolution_output {
    KILN_CAMERA_RESOLUTION_OUTPUT_PREVIEW, KILN_CAMERA_RESOLUTION_OUTPUT_SECONDARY_PREVIEW,
    KILN_CAMERA_RESOLUTION_OUTPUT_ANALYSIS, KILN_CAMERA_RESOLUTION_OUTPUT_JPEG,
    KILN_CAMERA_RESOLUTION_OUTPUT_RAW, KILN_CAMERA_RESOLUTION_OUTPUT_VIDEO,
} kiln_camera_resolution_output;
typedef struct kiln_camera_resolution_info {
    kiln_int_size size;
    kiln_camera_crop_rect crop;
    int32_t rotation_degrees;
} kiln_camera_resolution_info;
/* Camera input and aperture before processing (virtual input for composed video).
 * False for an unavailable or unconfigured output. Supply the display target in degrees;
 * analysis and active recording report the rotation from their current source. */
KILN_API bool kiln_camera_get_resolution_info(kiln_camera* camera, kiln_camera_resolution_output output,
    int32_t display_rotation, kiln_camera_resolution_info* info);
typedef struct kiln_fn_camera_picture_event_with_crop {
    void (*call)(void* user, const kiln_camera_picture_event_with_dng* event, int32_t flash_state, kiln_camera_crop_rect crop);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_picture_event_with_crop;
/* Empty crop: no ViewPort, no in-memory image, or not a final successful event. */
KILN_API void kiln_camera_take_picture_with_crop(kiln_camera* camera, const char* file, const char* raw_file,
    int32_t display_rotation, kiln_fn_camera_picture_event_with_crop callback);
typedef struct kiln_camera_picture_crops { kiln_camera_crop_rect jpeg, raw; } kiln_camera_picture_crops;
typedef struct kiln_fn_camera_picture_event_with_crops {
    void (*call)(void* user, const kiln_camera_picture_event_with_dng* event, int32_t flash_state, kiln_camera_picture_crops crops);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_picture_event_with_crops;
/* Separate crop metadata for in-memory JPEG and RAW. Saving a RAW file does not crop Bayer pixels. */
KILN_API void kiln_camera_take_picture_with_crops(kiln_camera* camera, const char* file, const char* raw_file,
    int32_t display_rotation, kiln_fn_camera_picture_event_with_crops callback);
/* A recording (Recorder): events as VideoRecordEvent (type 0 start, 1 status, 2 pause, 3 resume,
 * 4 finalize, with its error code; uri: the file on finalize). */
typedef struct kiln_recording kiln_recording;
typedef struct kiln_record_event {
    int32_t type, error;
    int64_t recorded_duration_nanos, num_bytes_recorded;
    int32_t audio_state;                /* AudioStats.AUDIO_STATE_* */
    const char* message;
    const char* uri;
} kiln_record_event;
typedef struct kiln_fn_record_event { void (*call)(void* user, const kiln_record_event* event); void* user; void (*drop)(void* user); } kiln_fn_record_event;
/* Starts recording into file (with_audio needs RECORD_AUDIO); limits 0: none. The recording is
 * the caller's: kiln_recording_stop and kiln_recording_free (which stops it). */
KILN_API kiln_recording* kiln_camera_start_recording(kiln_camera* camera, const char* file, bool with_audio, int64_t file_size_limit_bytes,
                                                     int64_t duration_limit_ms, int32_t display_rotation, kiln_fn_record_event listener);
typedef enum kiln_recording_destination_kind {
    KILN_RECORDING_FILE, KILN_RECORDING_DESCRIPTOR, KILN_RECORDING_MEDIA_STORE
} kiln_recording_destination_kind;
typedef enum kiln_media_store_value_kind {
    KILN_MEDIA_STORE_NULL, KILN_MEDIA_STORE_BOOL, KILN_MEDIA_STORE_INTEGER,
    KILN_MEDIA_STORE_REAL, KILN_MEDIA_STORE_STRING, KILN_MEDIA_STORE_BLOB
} kiln_media_store_value_kind;
typedef struct kiln_media_store_value {
    const char* column;
    int32_t kind;                    /* kiln_media_store_value_kind */
    int64_t integer;                 /* INTEGER or BOOL (zero is false) */
    double real;                     /* REAL */
    const char* string;              /* STRING (UTF-8) */
    const uint8_t* bytes;            /* BLOB */
    size_t byte_count;
} kiln_media_store_value;

typedef enum kiln_camera_still_destination_kind {
    KILN_CAMERA_STILL_MEMORY, KILN_CAMERA_STILL_FILE, KILN_CAMERA_STILL_MEDIA_STORE, KILN_CAMERA_STILL_STREAM,
} kiln_camera_still_destination_kind;
// The caller owns the stream. Write runs on an I/O worker; bytes are borrowed until it returns.
// Return false on failure. Kiln drops the callback once and never closes or flushes the stream.
typedef struct kiln_fn_camera_still_write {
    bool (*call)(void* user, const uint8_t* bytes, size_t size);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_still_write;
typedef struct kiln_camera_still_destination {
    int32_t kind; // kiln_camera_still_destination_kind; a zero-initialized destination returns bytes
    const char* file;
    const char* collection_uri; // null: Android's external image collection
    const kiln_media_store_value* content_values;
    size_t content_value_count;
    kiln_fn_camera_still_write write;
} kiln_camera_still_destination;
// Primary is the JPEG, or the DNG for RAW-only. Use raw only in RAW+JPEG. Destination
// strings/values are copied here. The stream callbacks and listener are taken on every call.
KILN_API void kiln_camera_take_picture_to(kiln_camera* camera, kiln_camera_still_destination primary,
                                         kiln_camera_still_destination raw, int32_t rotation,
                                         kiln_fn_camera_picture_event_with_crops listener);

typedef struct kiln_camera_still_metadata {
    bool reversed_horizontal, reversed_vertical;
    bool has_location, has_altitude, has_speed, has_time;
    double latitude, longitude, altitude_meters, speed_meters_per_second;
    int64_t time_ms;
    const char* provider;
} kiln_camera_still_metadata;
// Metadata is copied and applies only to the saved JPEG; memory bytes and DNG are untouched.
KILN_API void kiln_camera_take_picture_to_with_metadata(kiln_camera* camera, kiln_camera_still_destination primary,
    kiln_camera_still_destination raw, int32_t rotation, const kiln_camera_still_metadata* metadata,
    kiln_fn_camera_picture_event_with_crops listener);
typedef struct kiln_recording_options {
    size_t size;
    int32_t destination;            /* kiln_recording_destination_kind */
    const char* file;
    int32_t descriptor;             /* writable and seekable; caller owns it */
    const char* collection_uri;      /* NULL: content://media/external/video/media */
    const kiln_media_store_value* content_values;
    size_t content_value_count;
    bool with_audio, initial_muted, has_location;
    double latitude, longitude;      /* MP4 coordinates when has_location is true */
    int64_t file_size_limit_bytes, duration_limit_ms;
    int32_t display_rotation;
} kiln_recording_options;
KILN_API void kiln_recording_options_init(kiln_recording_options* options);
/* Copies options before returning, including strings/bytes, and duplicates a borrowed FD.
 * Free the returned recording handle with kiln_recording_free. Finalize carries the path or
 * published content URI if saved (always empty for a descriptor). */
KILN_API kiln_recording* kiln_camera_start_recording_with_options(kiln_camera* camera, const kiln_recording_options* options,
                                                                  kiln_fn_record_event listener);
/* Persistent recordings keep the output and audio alive when their camera closes or is
 * detached. Rebind only to an open camera with compatible video size. */
KILN_API kiln_recording* kiln_camera_start_persistent_recording(kiln_camera* camera, const kiln_recording_options* options,
                                                               kiln_fn_record_event listener);
KILN_API bool kiln_recording_is_persistent(const kiln_recording* recording);
KILN_API bool kiln_recording_detach_source(kiln_recording* recording);
KILN_API bool kiln_recording_bind_source(kiln_recording* recording, kiln_camera* camera);
KILN_API void kiln_recording_pause(kiln_recording* recording);
KILN_API void kiln_recording_resume(kiln_recording* recording);
KILN_API void kiln_recording_mute(kiln_recording* recording, bool muted);
KILN_API void kiln_recording_stop(kiln_recording* recording);
KILN_API void kiln_recording_free(kiln_recording* recording);
/* Set the Camera2 reopen ceiling for future bindings: -1 restores defaults, 0 disables
 * retries. A ceiling can shorten but cannot extend a standard or active-resume deadline. */
KILN_API bool kiln_camera_set_default_open_retry_ceiling(int64_t milliseconds);
/* For future bindings. The default is true: add a hidden repeating stream when required
 * and supported. False does not disable explicit preview, analysis, or recording. */
KILN_API void kiln_camera_set_default_force_repeating_stream(bool enabled);
KILN_API void kiln_camera_get_state(kiln_camera* camera, kiln_camera_state* out);
KILN_API void kiln_camera_set_zoom_ratio(kiln_camera* camera, float ratio, kiln_fn_camera_done done);
KILN_API void kiln_camera_set_linear_zoom(kiln_camera* camera, float linear_zoom, kiln_fn_camera_done done);
/* Optical field of view relative to the default camera of the same facing. Both functions return 1 when unavailable. */
KILN_API float kiln_camera_get_intrinsic_zoom_ratio(const char* camera_id);
KILN_API float kiln_camera_get_active_intrinsic_zoom_ratio(kiln_camera* camera);
KILN_API void kiln_camera_enable_torch(kiln_camera* camera, bool on, kiln_fn_camera_done done);
KILN_API void kiln_camera_get_torch_strength(kiln_camera* camera, kiln_camera_torch_strength* out);
/* While off, stores the selection without lighting the torch; while on, waits for the updated request. */
KILN_API void kiln_camera_set_torch_strength_level(kiln_camera* camera, int32_t level, kiln_fn_camera_done done);
typedef enum kiln_camera_low_light_state {
    KILN_CAMERA_LOW_LIGHT_OFF = -1, KILN_CAMERA_LOW_LIGHT_INACTIVE = 0, KILN_CAMERA_LOW_LIGHT_ACTIVE = 1
} kiln_camera_low_light_state;
typedef struct kiln_camera_low_light_boost {
    bool supported;
    int32_t state; /* kiln_camera_low_light_state */
} kiln_camera_low_light_boost;
KILN_API void kiln_camera_get_low_light_boost(kiln_camera* camera, kiln_camera_low_light_boost* out);
KILN_API void kiln_camera_enable_low_light_boost(kiln_camera* camera, bool on, kiln_fn_camera_done done);
typedef enum kiln_camera_night_mode_indicator {
    KILN_CAMERA_NIGHT_UNKNOWN = 0, KILN_CAMERA_NIGHT_NOT_RECOMMENDED = 1, KILN_CAMERA_NIGHT_RECOMMENDED = 2
} kiln_camera_night_mode_indicator;
KILN_API bool kiln_camera_supports_zero_shutter_lag(const char* camera_id);
KILN_API bool kiln_camera_supports_night_mode_indicator(const char* camera_id);
/* Live HAL recommendation (kiln_camera_night_mode_indicator), not the active extension. */
KILN_API int32_t kiln_camera_get_night_mode_indicator(kiln_camera* camera);
/* Queries device policy. Does not play any sound. */
KILN_API bool kiln_camera_must_play_shutter_sound(void);
KILN_API void kiln_camera_set_exposure_compensation_index(kiln_camera* camera, int32_t index, kiln_fn_camera_done done);
/* Focuses (AF) and meters (AE, AWB) on a point normalized in the camera's frame; done gets
 * whether it focused (kiln_fn_bool; false on failure too). */
KILN_API void kiln_camera_focus_and_meter(kiln_camera* camera, float x, float y, kiln_fn_bool done);
KILN_API void kiln_camera_cancel_focus_and_metering(kiln_camera* camera);
typedef enum kiln_camera_flash_mode {
    KILN_CAMERA_FLASH_AUTO, KILN_CAMERA_FLASH_ON, KILN_CAMERA_FLASH_OFF, KILN_CAMERA_FLASH_SCREEN
} kiln_camera_flash_mode;
typedef enum kiln_camera_screen_flash_event {
    KILN_CAMERA_SCREEN_FLASH_APPLY, KILN_CAMERA_SCREEN_FLASH_CLEAR
} kiln_camera_screen_flash_event;
typedef struct kiln_fn_camera_screen_flash {
    void (*call)(void* user, int32_t event, int64_t expiration_ms, uint64_t ready_token);
    void* user;
    void (*drop)(void* user);
} kiln_fn_camera_screen_flash;
/* Call on the UI thread before selecting SCREEN with kiln_camera_set_flash_mode on an ordinary
 * front camera. APPLY supplies a Unix time deadline and one readiness token. CLEAR restores
 * the app's light. An empty callback unregisters; an in-flight shot still clears its own light.
 * The callback belongs to the camera until replaced or released. */
KILN_API void kiln_camera_set_screen_flash(kiln_camera* camera, kiln_fn_camera_screen_flash callback);
/* Thread-safe. Signal that the app light is ready. Late and repeated signals are harmless. */
KILN_API void kiln_camera_screen_flash_ready(uint64_t ready_token);
KILN_API void kiln_camera_set_flash_mode(kiln_camera* camera, int32_t flash_mode);
// Still-only output ratio in upright coordinates at reference_rotation_degrees. A bound
// ViewPort wins. Pass (0, 0) to clear. Returns false if invalid or no still use case is bound.
KILN_API bool kiln_camera_set_still_crop_aspect_ratio(kiln_camera* camera, int32_t width, int32_t height,
                                                      int32_t reference_rotation_degrees);
/* Takes a picture into file, upright for the display rotation (degrees). */
KILN_API void kiln_camera_take_picture(kiln_camera* camera, const char* file, int32_t display_rotation, kiln_fn_picture done);
/* The camera's preview; a tap focuses there, a pinch zooms. */
/* On API 33+, changes both the displayed preview and its tap/analysis coordinates. */
KILN_API bool kiln_camera_set_preview_mirror_mode(kiln_camera* camera, int32_t mode);
KILN_API int32_t kiln_camera_get_preview_mirror_mode(kiln_camera* camera); /* -1 for an invalid handle. */
KILN_API bool kiln_camera_set_video_mirror_mode(kiln_camera* camera, int32_t mode);
KILN_API int32_t kiln_camera_get_video_mirror_mode(kiln_camera* camera);
KILN_API void kiln_camera_preview_of(kiln_key key, const kiln_modifier* modifier, kiln_camera* camera, bool tap_to_focus, bool pinch_to_zoom);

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
KILN_API kiln_lazy_list_state* kiln_remember_lazy_list_state(kiln_key key, int32_t first_visible_item_index,
                                                             int32_t first_visible_item_scroll_offset);
KILN_API int32_t kiln_lazy_list_state_first_visible_item_index(const kiln_lazy_list_state* state);    /* observes */
KILN_API int32_t kiln_lazy_list_state_first_visible_item_scroll_offset(const kiln_lazy_list_state* state);
KILN_API bool kiln_lazy_list_state_can_scroll_forward(const kiln_lazy_list_state* state);
KILN_API bool kiln_lazy_list_state_can_scroll_backward(const kiln_lazy_list_state* state);
KILN_API kiln_scrollable_state* kiln_lazy_list_state_scrollable(kiln_lazy_list_state* state);
KILN_API void kiln_lazy_list_state_scroll_to_item(kiln_lazy_list_state* state, int32_t index, int32_t offset, kiln_fn done);
KILN_API void kiln_lazy_list_state_animate_scroll_to_item(kiln_lazy_list_state* state, int32_t index, int32_t offset, kiln_fn done);

/* The items of a lazy list, declared in its content callback. */
typedef struct kiln_lazy_scope kiln_lazy_scope;
typedef struct kiln_fn_lazy { void (*call)(void* user, kiln_lazy_scope* scope); void* user; void (*drop)(void* user); } kiln_fn_lazy;
typedef struct kiln_fn_item_key { kiln_key (*call)(void* user, int32_t index); void* user; void (*drop)(void* user); } kiln_fn_item_key;
KILN_API void kiln_lazy_item(kiln_lazy_scope* scope, const kiln_key* key, kiln_fn content);   /* key NULL: by position */
/* item_key.call NULL: items keyed by position. */
KILN_API void kiln_lazy_items(kiln_lazy_scope* scope, int32_t count, kiln_fn_int content, kiln_fn_item_key item_key);
KILN_API void kiln_lazy_sticky_header(kiln_lazy_scope* scope, const kiln_key* key, kiln_fn_int content);
/* What kind the items declared after this are, by their index among those declared together: items of one kind
 * use each other's elements again when they scroll in and out. { NULL }: unsaid again. */
KILN_API void kiln_lazy_content_type(kiln_lazy_scope* scope, kiln_fn_item_key type);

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
    bool no_overscroll;                          /* true: nothing happens at the ends */
    struct kiln_lazy_layout_cache_window* cache_window;   /* kiln_lazy_cache_window*: how far beyond the ends items
                                                             are kept ready; NULL: about one item ahead */
} kiln_lazy_list_options;
KILN_API void kiln_lazy_list_options_init(kiln_lazy_list_options* options);
/* state NULL: a remembered state at this call. */
KILN_API void kiln_lazy_column(kiln_key key, const kiln_modifier* modifier, kiln_lazy_list_state* state,
                               const kiln_lazy_list_options* options, kiln_fn_lazy content);
KILN_API void kiln_lazy_row(kiln_key key, const kiln_modifier* modifier, kiln_lazy_list_state* state,
                            const kiln_lazy_list_options* options, kiln_fn_lazy content);

/* Lazy grids (LazyVerticalGrid / LazyHorizontalGrid). */
typedef struct kiln_lazy_grid_state kiln_lazy_grid_state;
KILN_API kiln_lazy_grid_state* kiln_remember_lazy_grid_state(kiln_key key, int32_t first_visible_item_index,
                                                             int32_t first_visible_item_scroll_offset);
KILN_API int32_t kiln_lazy_grid_state_first_visible_item_index(const kiln_lazy_grid_state* state);    /* observes */
KILN_API int32_t kiln_lazy_grid_state_first_visible_item_scroll_offset(const kiln_lazy_grid_state* state);
KILN_API bool kiln_lazy_grid_state_can_scroll_forward(const kiln_lazy_grid_state* state);
KILN_API bool kiln_lazy_grid_state_can_scroll_backward(const kiln_lazy_grid_state* state);
KILN_API kiln_scrollable_state* kiln_lazy_grid_state_scrollable(kiln_lazy_grid_state* state);
KILN_API void kiln_lazy_grid_state_scroll_to_item(kiln_lazy_grid_state* state, int32_t index, int32_t offset, kiln_fn done);
KILN_API void kiln_lazy_grid_state_animate_scroll_to_item(kiln_lazy_grid_state* state, int32_t index, int32_t offset, kiln_fn done);

/* GridCells: how the cross axis splits into slots. FIXED: `count` slots; ADAPTIVE: as many as fit
 * with at least `size` dp each; FIXED_SIZE: slots of exactly `size` dp. */
typedef enum kiln_grid_cells_kind { KILN_GRID_CELLS_FIXED, KILN_GRID_CELLS_ADAPTIVE, KILN_GRID_CELLS_FIXED_SIZE } kiln_grid_cells_kind;
typedef struct kiln_grid_cells { kiln_grid_cells_kind kind; int32_t count; float size; } kiln_grid_cells;

typedef struct kiln_lazy_grid_scope kiln_lazy_grid_scope;
typedef struct kiln_fn_lazy_grid { void (*call)(void* user, kiln_lazy_grid_scope* scope); void* user; void (*drop)(void* user); } kiln_fn_lazy_grid;
/* An item's span in slots, from what is left on the current line and the slots per line
 * (return max_line_span for a full line). index: the item's index (0 for a single item). */
typedef struct kiln_fn_grid_span {
    int32_t (*call)(void* user, int32_t index, int32_t max_current_line_span, int32_t max_line_span);
    void* user; void (*drop)(void* user);
} kiln_fn_grid_span;
/* key NULL: by position. span.call NULL: one slot. */
KILN_API void kiln_lazy_grid_item(kiln_lazy_grid_scope* scope, const kiln_key* key, kiln_fn_grid_span span, kiln_fn content);
KILN_API void kiln_lazy_grid_items(kiln_lazy_grid_scope* scope, int32_t count, kiln_fn_int content, kiln_fn_item_key item_key,
                                   kiln_fn_grid_span span);
/* A full-line header that sticks while its items scroll. */
KILN_API void kiln_lazy_grid_sticky_header(kiln_lazy_grid_scope* scope, const kiln_key* key, kiln_fn_int content);
KILN_API void kiln_lazy_grid_content_type(kiln_lazy_grid_scope* scope, kiln_fn_item_key type);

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
    bool no_overscroll;                          /* true: nothing happens at the ends */
    struct kiln_lazy_layout_cache_window* cache_window;   /* kiln_lazy_cache_window*: how far beyond the ends items
                                                             are kept ready; NULL: about one item ahead */
} kiln_lazy_grid_options;
KILN_API void kiln_lazy_grid_options_init(kiln_lazy_grid_options* options);
/* state NULL: a remembered state at this call. */
KILN_API void kiln_lazy_vertical_grid(kiln_key key, const kiln_modifier* modifier, kiln_grid_cells columns, kiln_lazy_grid_state* state,
                                      const kiln_lazy_grid_options* options, kiln_fn_lazy_grid content);
KILN_API void kiln_lazy_horizontal_grid(kiln_key key, const kiln_modifier* modifier, kiln_grid_cells rows, kiln_lazy_grid_state* state,
                                        const kiln_lazy_grid_options* options, kiln_fn_lazy_grid content);

/* Lazy staggered grids (LazyVerticalStaggeredGrid / LazyHorizontalStaggeredGrid): each item goes
 * to the shortest lane; full-line items span every lane and start below all of them. */
typedef struct kiln_lazy_staggered_grid_state kiln_lazy_staggered_grid_state;
KILN_API kiln_lazy_staggered_grid_state* kiln_remember_lazy_staggered_grid_state(kiln_key key, int32_t first_visible_item_index,
                                                                                 int32_t first_visible_item_scroll_offset);
KILN_API int32_t kiln_lazy_staggered_grid_state_first_visible_item_index(const kiln_lazy_staggered_grid_state* state);   /* observes */
KILN_API int32_t kiln_lazy_staggered_grid_state_first_visible_item_scroll_offset(const kiln_lazy_staggered_grid_state* state);
KILN_API bool kiln_lazy_staggered_grid_state_can_scroll_forward(const kiln_lazy_staggered_grid_state* state);
KILN_API bool kiln_lazy_staggered_grid_state_can_scroll_backward(const kiln_lazy_staggered_grid_state* state);
KILN_API kiln_scrollable_state* kiln_lazy_staggered_grid_state_scrollable(kiln_lazy_staggered_grid_state* state);
KILN_API void kiln_lazy_staggered_grid_state_scroll_to_item(kiln_lazy_staggered_grid_state* state, int32_t index, int32_t offset, kiln_fn done);
KILN_API void kiln_lazy_staggered_grid_state_animate_scroll_to_item(kiln_lazy_staggered_grid_state* state, int32_t index, int32_t offset,
                                                                    kiln_fn done);

typedef struct kiln_lazy_staggered_grid_scope kiln_lazy_staggered_grid_scope;
typedef struct kiln_fn_lazy_staggered_grid {
    void (*call)(void* user, kiln_lazy_staggered_grid_scope* scope); void* user; void (*drop)(void* user);
} kiln_fn_lazy_staggered_grid;
/* Whether item `index` spans the full line (StaggeredGridItemSpan.FullLine). */
typedef struct kiln_fn_item_full_line { bool (*call)(void* user, int32_t index); void* user; void (*drop)(void* user); } kiln_fn_item_full_line;
KILN_API void kiln_lazy_staggered_grid_item(kiln_lazy_staggered_grid_scope* scope, const kiln_key* key, bool full_line, kiln_fn content);
/* full_line: { NULL }: every item takes one lane. */
KILN_API void kiln_lazy_staggered_grid_items(kiln_lazy_staggered_grid_scope* scope, int32_t count, kiln_fn_int content,
                                             kiln_fn_item_key item_key, kiln_fn_item_full_line full_line);
KILN_API void kiln_lazy_staggered_grid_content_type(kiln_lazy_staggered_grid_scope* scope, kiln_fn_item_key type);
typedef struct kiln_lazy_staggered_grid_options {
    size_t size;
    kiln_padding content_padding;            /* 0 */
    float main_axis_item_spacing;            /* dp between items in a lane: 0 */
    kiln_arrangement cross_axis_arrangement; /* the lanes: start (vertical grid) / top */
    bool reverse_layout;                     /* false: item 0 at the top (start) */
    bool user_scroll_enabled;                /* true */
    const kiln_fling_behavior* fling_behavior;   /* NULL: the platform's decay */
    struct kiln_overscroll_effect* overscroll;   /* NULL: the platform's stretch (kiln_overscroll_factory_*) */
    bool no_overscroll;                          /* true: nothing happens at the ends */
    struct kiln_lazy_layout_cache_window* cache_window;   /* kiln_lazy_cache_window*: how far beyond the ends items
                                                             are kept ready; NULL: about one item ahead */
} kiln_lazy_staggered_grid_options;
KILN_API void kiln_lazy_staggered_grid_options_init(kiln_lazy_staggered_grid_options* options);
/* state NULL: a remembered state at this call. */
KILN_API void kiln_lazy_vertical_staggered_grid(kiln_key key, const kiln_modifier* modifier, kiln_grid_cells columns,
                                                kiln_lazy_staggered_grid_state* state, const kiln_lazy_staggered_grid_options* options,
                                                kiln_fn_lazy_staggered_grid content);
KILN_API void kiln_lazy_horizontal_staggered_grid(kiln_key key, const kiln_modifier* modifier, kiln_grid_cells rows,
                                                  kiln_lazy_staggered_grid_state* state, const kiln_lazy_staggered_grid_options* options,
                                                  kiln_fn_lazy_staggered_grid content);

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
    bool no_overscroll;                          /* true: nothing happens at the ends */
} kiln_pager_options;
KILN_API void kiln_pager_options_init(kiln_pager_options* options);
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

/* AnimatedVisibility with Compose's default transitions (fade and expand / shrink). */
KILN_API void kiln_animated_visibility(kiln_key key, bool visible, const kiln_modifier* modifier, kiln_fn content);

/* MutableTransitionState<Boolean>: a visibility (or any two-state transition) whose target is set
 * by hand and whose current state follows once the transition gets there. Remembered at the
 * call; a component's (a tooltip's) lives as long as that component's state. */
typedef struct kiln_transition_state kiln_transition_state;
KILN_API kiln_transition_state* kiln_remember_transition_state(kiln_key key, bool initial);
KILN_API bool kiln_transition_state_current(const kiln_transition_state* state);   /* observes */
KILN_API bool kiln_transition_state_target(const kiln_transition_state* state);    /* observes */
KILN_API void kiln_transition_state_set_target(kiln_transition_state* state, bool target);
KILN_API bool kiln_transition_state_is_idle(const kiln_transition_state* state);  /* current == target, not running */
/* AnimatedVisibility(visibleState): enters when the target turns true (an initial current of false
 * with a target of true animates in on first composition). */
KILN_API void kiln_animated_visibility_state(kiln_key key, kiln_transition_state* state, const kiln_modifier* modifier, kiln_fn content);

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
KILN_API void kiln_volition_adapter_init(kiln_volition_adapter* adapter);
KILN_API kiln_volition_registration* kiln_volition_register(const kiln_volition_adapter* adapter);
/* Ends the registration and drops its callbacks. */
KILN_API void kiln_volition_unregister(kiln_volition_registration* registration);

KILN_API void kiln_volition_field_string(kiln_volition_fields* fields, const char* key, const char* value);
KILN_API void kiln_volition_field_number(kiln_volition_fields* fields, const char* key, double value);
KILN_API void kiln_volition_field_bool(kiln_volition_fields* fields, const char* key, bool value);
KILN_API void kiln_volition_field_strings(kiln_volition_fields* fields, const char* key, const char* const* values, size_t count);
KILN_API void kiln_volition_line(kiln_volition_lines* lines, const char* line);

#ifdef __cplusplus
}
#endif

#endif
