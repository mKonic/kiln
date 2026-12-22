# The C API, kiln++ and Rust

kiln has three ways in:

| API | Header | For |
|---|---|---|
| C++ | `kiln/kiln.hpp` and the module headers | Apps built in the kiln tree, with the whole toolkit |
| C | `kiln/kiln.h`, `kiln/kiln_base.h`, `kiln/kiln_m3.h`, and [one per library](#screens-data-pages-and-constraints) | C, other languages, and apps built against the AAR |
| kiln++ | `kiln/kilnpp.hpp`, `kiln/kiln_m3.hpp` | C++ apps, in the style of the Rust crate; works against the AAR |

The C API and kiln++ are what the [AAR](android.md#build-with-gradle) ships. They cover
the runtime, layouts and custom layouts, drawing, text (with layout results and inline
content), images, focus, lazy lists and grids, pagers, Android Views and Material 3.

## The C API

```c
#include <kiln/kiln_m3.h>

#include <stdio.h>

static kiln_state_i64* g_count;

static void add(void* user) {
    (void)user;
    kiln_state_i64_set(g_count, kiln_state_i64_get(g_count) + 1);
}

static void add_label(void* user) {
    (void)user;
    kiln_m3_text(KILN_HERE, "Add", NULL, NULL);
}

static void column(void* user) {
    (void)user;
    char label[64];
    snprintf(label, sizeof label, "Pressed %lld times", (long long)kiln_state_i64_get(g_count));
    kiln_m3_text(KILN_HERE, label, NULL, NULL);
    kiln_m3_button(KILN_HERE, KILN_FN(add, NULL), NULL, NULL, KILN_FN(add_label, NULL));
}

static void themed(void* user) {
    (void)user;
    g_count = kiln_remember_state_i64(KILN_HERE, 0);
    kiln_column(KILN_HERE, kiln_mod_padding_all(NULL, 16), NULL, KILN_FN(column, NULL));
}

static void app(void* user) {
    (void)user;
    kiln_m3_material_theme(KILN_HERE, NULL, KILN_FN(themed, NULL));
}

void kiln_main(kiln_app* a) {
    kiln_app_set_content(a, KILN_FN(app, NULL));
}
```

### Rules

* **Keys.** Every composable call takes a `kiln_key` first. `KILN_HERE` makes one from
  the file and line. In a loop, use `kiln_key_int(id)` so each item keeps its own state.
* **Callbacks.** A callback is a `kiln_fn` struct of a function, a user pointer and an
  optional `drop` function. `KILN_FN(fn, user)` makes one. kiln owns a callback from the
  call that takes it and calls `drop(user)` once when it no longer needs it.
* **Options.** Optional parameters are in options structs. Initialize one with its
  `_init` function, such as `kiln_row_options_init(&o)`, before setting fields. A zeroed
  struct is not valid. `NULL` means the defaults.
* **Modifiers.** `kiln_mod_*` functions chain, starting from `NULL`:
  `kiln_mod_padding_all(kiln_mod_fill_max_width(NULL, 1), 16)`.
* **What a call gives is lent.** Modifiers, shapes, text styles, animation specs, images and
  strings live until the callback that is running returns, so
  `kiln_mod_clip(m, kiln_shape_rounded(8))` needs no cleaning up. For longer, `_keep` makes
  one that stays and `_free` gives it back. On a thread of your own, or in a long loop, put the
  calls between `kiln_pool_begin()` and `kiln_pool_end()`: what they gave goes at the end.
* **What is yours.** What `_new` makes is yours until its `_free`, and what `_open` opens until its
  `_close`. What `kiln_remember_*` gives lives as long as its call stays in the content.
* **Strings** you pass are UTF-8 and copied.
* **Callback objects.** What a callback receives (a draw scope, measurables and
  placeables, layout coordinates, a text layout result) is valid until it returns.
* **Threads.** Composable calls work only inside content, on the main thread. States are set there too:
  `kiln_post` runs a callback on it from any other thread.
* **Errors.** No C++ exception crosses the API. A call that fails logs and does nothing.

### Drawing and custom layouts

`kiln_canvas`, `kiln_mod_draw_behind` and `kiln_mod_draw_with_content` take a draw
callback. Coordinates are pixels in the element's own space:

```c
#include <kiln/kiln.h>

static void ring(void* user, kiln_draw_scope* d) {
    (void)user;
    kiln_size size = kiln_draw_scope_size(d);
    kiln_draw_style stroke = KILN_STROKE(4 * kiln_draw_scope_density(d));
    kiln_offset center = { size.width / 2, size.height / 2 };
    kiln_draw_circle(d, KILN_ARGB(0xff6750a4), center, -1, &stroke);
}

static void content(void* user) {
    (void)user;
    kiln_fn_draw on_draw = { ring, NULL, NULL };
    kiln_canvas(KILN_HERE, kiln_mod_size(NULL, 48, 48), on_draw);
}
```

`kiln_layout` measures and places its children itself, as Compose's `Layout`, and
`kiln_mod_layout` does the same for what a modifier wraps. Measure each measurable once,
then return `kiln_measure_scope_layout(scope, width, height, place)`, whose `place`
callback calls `kiln_place` for each placeable.

### Volition

Debug builds can tell [Volition](https://github.com/mKonic/volition) where the app is and
where it can go:

```c
static void state(void* user, kiln_volition_fields* fields) {
    (void)user;
    kiln_volition_field_string(fields, "screen", "notes");
    kiln_volition_field_number(fields, "count", 3);
}

static kiln_volition_registration* register_volition(void) {
    kiln_volition_adapter a;
    kiln_volition_adapter_init(&a);
    a.state.call = state;
    return kiln_volition_register(&a);   /* kiln_volition_unregister when done */
}
```

`destinations` lists places `go` accepts, and `go` answers `volition go name:argument`.
kiln++ has `kpp::volition_register`, Rust `kiln::volition::register`.

## kiln++

kiln++ is a header-only C++20 layer over the C API, so it works against the AAR. It has elements
whose settings are chained, lambdas for callbacks, keys from the call site, and handles that clean
up after themselves:

```cpp
#include <kiln/kiln_m3.hpp>

void counter() {
    auto count = kpp::remember_state<int64_t>(0);
    kpp::column().padding(16).gap(8).content([=] {
        kpp::m3::text("Pressed " + std::to_string(count.get()) + " times").font_size(20);
        kpp::m3::button().label("Add").on_click([=] { count.set(count.get() + 1); });
    });
}

extern "C" void kiln_main(kiln_app* app) {
    kpp::set_content(app, [] { kpp::m3::theme().content(counter); });
}
```

* **Elements.** A function makes an element: `kpp::row()`, `kpp::text("Hi")`, `kpp::m3::checkbox(on)`.
  What it cannot do without goes in the brackets, and every setting is a method after it. The names
  are the ones Rust has, below.
* **Order.** Size, padding, background and the like apply in the order written, as Compose's
  modifiers do: `.padding(8).background(c)` leaves the padding uncoloured,
  `.background(c).padding(8)` colours it.
* **When it shows.** An element shows at the end of its statement. One kept in a variable shows
  when the variable goes away, so do not keep it.
* **Capture by value** in content. It runs again on its own, after the call that made it returned.
  State and handles are small and cheap to copy.
* **Your own.** An element is a function that shows others. To take settings from its caller, let it
  take a `kpp::Modifier` and give it to its outermost element with `.modifier(m)`.
* **Keys** come from the line that makes the element. Another goes last in the brackets:
  `kpp::text(name, id)`.
* **The rest of C** works between them: `kiln_box(KILN_HERE, kpp::Modifier().size(10), NULL, content)`.

## Rust

[bindings/rust](https://github.com/mKonic/kiln/tree/master/bindings/rust) has two crates:

* `kiln-sys`: the raw C API, generated with bindgen. Its build script builds kiln with
  CMake.
* `kiln`: a safe layer with closures for callbacks and keys from the call site.

```rust
use kiln::*;

fn counter() {
    let count = remember_state(0i64);
    column().padding(16).gap(8).content(move || {
        m3::text(format!("Pressed {} times", count.get())).font_size(20);
        m3::button().label("Add").on_click(move || count.set(count.get() + 1))
    });
}

#[no_mangle]
pub extern "C" fn kiln_main(app: *mut sys::kiln_app) {
    set_content(app, || m3::theme().content(counter));
}
```

* **Elements.** A function makes an element: `row()`, `text("Hi")`, `m3::checkbox(on)`. What it
  cannot do without goes in the brackets, and every setting is a method after it.
* **Order.** Size, padding, background and the like apply in the order written, as Compose's
  modifiers do: `.padding(8).background(c)` leaves the padding uncoloured,
  `.background(c).padding(8)` colours it.
* **When it shows.** An element shows at the end of its statement. One kept in a variable shows
  when the variable goes away, so finish it there: `let b = m3::button(); b.label("Add");`.
* **Names.** Compose's `Box` is `stack()`, as Rust has a `Box` of its own. `size` is an element's
  box and `font_size` its text.
* **Numbers** are dp, or sp for text, and can be whole: `.padding(16)`. A text size that follows the text
  around it is `em(1.2)` (kiln++: `kpp::em(1.2f)`).
* **Your own.** An element is a function that shows others. To take settings from its caller, let
  it return its outermost element: `fn round(says: &str) -> m3::Button { ... }`.
* **Keys** come from the line that makes the element. In a loop use `key(key_int(id), || ...)`.
  Mark a function `#[track_caller]` when it is called more than once in the same content.

`kiln create --rust` makes an app that uses them:

```sh
kiln create counter --rust
cd counter
kiln run
```

Cargo builds the package, and the `kiln` program links it with kiln, for Android and the
desktop. `CMakeLists.txt` says so with `kiln_add_app(counter RUST)`; add `SOURCES` there for C or
C++ files of the app's own. For Android, install Rust's targets once:

```sh
rustup target add aarch64-linux-android x86_64-linux-android
```

[Glass controls](glass.md), [navigation, the database, paging and constraint
layouts](#screens-data-pages-and-constraints) are features of the crate, which also link their
libraries:

```toml
kiln = { path = "...", features = ["glass", "navigation", "database", "paging", "constraint"] }
```

While `kiln run` is running, a saved change builds the app and starts it again with its
[saveable state](composables.md) (`remember_saveable`). `kiln test` runs `cargo test`.

[A larger example](https://github.com/mKonic/kiln/tree/master/bindings/rust/kiln/examples), a notes
app, runs on the desktop with `cargo run --example notes` in `bindings/rust`.

## Popups, gestures and effects

`kiln/kiln_base.h` has what C++ apps get from kiln's foundation: flow, grid and flex layouts,
popups and dialogs, animated visibility and content, gradients, shadows, blur, lighting, gestures,
drag and drop, window insets, and what screen readers are told. `kiln/kilnpp.hpp` and the Rust
crate include it. The same content in each language:

```c
#include <kiln/kiln_base.h>

#include <math.h>

static void tapped(void* user, kiln_offset at) { (void)user; (void)at; }
static void chips(void* user) {
    (void)user;
    for (int i = 0; i < 5; i++) kiln_spacer(kiln_key_int(i), kiln_mod_size(NULL, 60, 24));
}
static void content(void* user) {
    (void)user;
    const kiln_arrangement gap = { .kind = KILN_ARRANGE_SPACED_BY, .spacing = 8, .align_bias = NAN };
    kiln_flow_row(KILN_HERE, NULL, gap, gap, -1, KILN_FN(chips, NULL), NULL);

    const kiln_color colors[] = { KILN_ARGB(0xffd0bcff), KILN_ARGB(0xff6750a4) };
    const kiln_offset from = { 0, 0 }, to = { 0, 300 };
    kiln_tap_gestures taps;
    kiln_tap_gestures_init(&taps);
    taps.on_double_tap.call = tapped;
    kiln_modifier* m = kiln_mod_size(NULL, 100, 100);
    m = kiln_mod_background_brush(m, kiln_brush_linear_gradient(colors, 2, from, to, KILN_TILE_MODE_CLAMP, NULL, 0), NULL, 1);
    kiln_spacer(KILN_HERE, kiln_mod_detect_taps(KILN_HERE, m, &taps));
}
```

```cpp
#include <kiln/kilnpp.hpp>

void content() {
    kpp::flow_row().horizontal(kpp::Arrange::gap(8)).vertical(kpp::Arrange::gap(8)).content([] {
        for (int i = 0; i < 5; i++) kpp::spacer().size(60, 24);
    });
    kpp::spacer().size(100)
        .background_brush(kpp::brush_linear_gradient({ 0xffd0bcff, 0xff6750a4 }, { 0, 0 }, { 0, 300 }))
        .detect_taps(kpp::TapGestures().on_double_tap([](kiln_offset) {}));
}
```

```rust
use kiln::*;

fn content() {
    flow_row().horizontal(Arrange::Gap(8.0)).vertical(Arrange::Gap(8.0)).content(|| {
        for _ in 0..5 { spacer().size(60, 24); }
    });
    let from = sys::kiln_offset { x: 0.0, y: 0.0 };
    let to = sys::kiln_offset { x: 0.0, y: 300.0 };
    spacer().size(100, 100)
        .background_brush(brush_linear_gradient(&[argb(0xffd0bcff), argb(0xff6750a4)], from, to))
        .detect_taps(TapGestures::new().on_double_tap(|_at| {}));
}
```

* Structs with settings are made by chaining in kiln++ and Rust: `MarqueeOptions().iterations(3)`,
  `MarqueeOptions::new().iterations(3)`.
* In Rust, a function whose last parameters have defaults comes twice: `fade_in()` and
  `fade_in_with(..)` with all of them.
* Settings that remember something (gestures, drag and drop) take a key in C.

## Text, pictures and lists

Text with bold parts, links or elements in it is made with a builder, and `on_text_layout` tells
where it went:

```rust
use kiln::*;

fn welcome() {
    let t = TextBuilder::new().text("Read the ").link("https://example.com", "guide")
        .styled(TextStyle::new().bold(), |b| b.text(" first")).build();
    annotated_text(t).on_text_layout(|l| log!(Info, "Text", "{} lines", l.line_count()));
}
```

```cpp
#include <kiln/kilnpp.hpp>

void welcome() {
    const auto t = kpp::TextBuilder().text("Read the ").link("https://example.com", "guide")
        .styled(kpp::TextStyle().bold(), [](kpp::TextBuilder& b) { b.text(" first"); }).build();
    kpp::text(t).on_text_layout([](kpp::TextLayout l) { kpp::log_info("Text", std::to_string(l.line_count()) + " lines"); });
}
```

A list, grid or pager is moved by the state it is given:

```rust
use kiln::*;

fn rows() {
    let list = remember_lazy_list_state();
    lazy_column(|s| s.items(1000, |i| i as i64, |i| text(format!("Row {i}")))).state(list).height(300);
    text("To the top").on_click(move || list.animate_scroll_to_item(0, 0));
}
```

```cpp
#include <kiln/kilnpp.hpp>

void rows() {
    const auto list = kpp::remember_lazy_list_state();
    kpp::lazy_column([](kpp::LazyScope s) { s.items(1000, [](int32_t i) { kpp::text(i); }); }).state(list).height(300);
    kpp::text("To the top").on_click([=] { list.animate_scroll_to_item(0); });
}
```

Drawings and layouts of your own are given a scope with methods. In kiln++, name its type in the
callback: `kpp::canvas([](kpp::DrawScope d) { d.draw_circle(red, 50, 50, 20); })`, and
`kpp::MeasureScope`, `kpp::Measurable` and `kpp::LayoutCoordinates` for the others. Pictures, icons,
insets and animation specs are `ImageBitmap`, `ImageVector`, `WindowInsets` and `AnimSpec` in both;
a copy shares what it was made from.

## Editing and styling text

`text_field` shows a `remember_text_field_state`. An input transformation changes or refuses what the
user types, an output transformation only what is shown. A field for the number of a card:

```rust
use kiln::*;

fn card_number() {
    let number = remember_text_field_state("");
    text_field(number).single_line()
        .input_transformation(input_then(
            input_by_value(|_, typed| typed.chars().filter(|c| c.is_ascii_digit()).collect::<String>()),
            input_max_length(16),
        ))
        .output_transformation(output_by(|e| {
            for at in [12, 8, 4] {
                if e.length() > at { e.insert(at, " "); }
            }
        }));
    text("Clear").on_click(move || number.clear());
    text("Undo").on_click(move || number.undo());
}
```

```cpp
#include <kiln/kilnpp.hpp>

void card_number() {
    const auto number = kpp::remember_text_field_state();
    kpp::text_field(number).single_line()
        .input_transformation(kpp::input_then(
            kpp::input_by_value([](const char*, const char* typed) {
                std::string digits;
                for (; *typed; ++typed) if (*typed >= '0' && *typed <= '9') digits += *typed;
                return digits;
            }),
            kpp::input_max_length(16)))
        .output_transformation(kpp::output_by([](kpp::TextEdit e) {
            for (int at : { 12, 8, 4 }) if (e.length() > at) e.insert(at, " ");
        }));
    kpp::text("Clear").on_click([=] { number.clear(); });
    kpp::text("Undo").on_click([=] { number.undo(); });
}
```

| For | Function |
|---|---|
| Several changes to a field as one | the state's `edit`, given a `TextEdit` |
| What is selected in a field | the state's `selection`, `select`, `selected_text` |
| Text the user can select | `selection_container`, `selection_container_with_state`, `disable_selection` |
| More entries in the menu over selected text, or fewer | the `text_menu_items` and `filter_text_menu` settings |
| HTML as text | `AnnotatedString::from_html` |
| Paragraphs, lists and notes in a text | `paragraph`, `bullet` and `annotated` of `TextBuilder` |
| A rounded highlight behind part of a text, or a drawing of your own there | `highlighted_text`, `drawn_text` |
| Fonts, gradients and shadows | the `font_family`, `text_brush` and `text_shadow` settings |
| Outlined letters, indents, hyphens, line breaks | the `details` setting, with a `TextStyleDetails` |

Places in a text count UTF-16 units, as they do in Compose. In C, `kiln_text_style_with` makes a style
from a `kiln_text_style_details`; the `base` of `kiln_text_style_options` takes it.

## Animation

A transition moves values and content together from one state to the next. Its states are numbers: a
page, 0 and 1, an enum's values. Here the back gesture moves it by hand, and the picture named `cover`
is one element that goes from its place in the list to its place on the page:

```rust
use kiln::*;

fn album() {
    let open = remember_seekable_states(0);
    let page = remember_seekable_transition(open);
    predictive_back_with(open.current_state() == 1,
        move |e| open.seek_to(e.progress, 0), move || open.animate_to(0), move || open.animate_to(1));
    let dim = transition_float_with(page, |s| if s == 1 { 0.6 } else { 0.0 }, |_, _| tween(200));
    shared_transition_area().background(argb(((dim * 255.0) as u32) << 24)).content(move |area| {
        transition_content(page).content(move |s| {
            let size = if s == 1 { 240 } else { 48 };
            stack().shared_element(area, "cover").size(size, size).background(argb(0xFF3366CC))
                .on_click(move || open.animate_to(1))
        })
    });
}
```

```cpp
#include <kiln/kilnpp.hpp>

void album() {
    const auto open = kpp::remember_seekable_states(0);
    const auto page = kpp::remember_seekable_transition(open);
    kpp::predictive_back(open.current_state() == 1, [=](const kiln_back_event* e) { open.seek_to(e->progress, 0); },
                         [=] { open.animate_to(0); }, [=] { open.animate_to(1); });
    kpp::shared_transition_area().content([=](kpp::SharedArea area) {
        kpp::transition_content(page).content([=](int64_t s) {
            const float size = s == 1 ? 240 : 48;
            kpp::stack().shared_element(area, "cover").size(size, size).background(0x1FF3366CC).on_click([=] { open.animate_to(1); });
        });
    });
}
```

`remember_transition(state)` follows a state without being moved by hand. On either kind,
`transition_float`, `transition_dp`, `transition_color` and the like give a value for each state;
`transition_visibility`, `transition_content` and `transition_crossfade` show content.

| For | Function |
|---|---|
| A value told where to go, thrown, or stopped | `remember_float_animatable`, `remember_offset_animatable`, `remember_color_animatable` |
| A value that goes on without end | `remember_infinite_transition`, with `anim_repeated(0, spec)` |
| Several points on the way | `anim_keyframes`, `anim_smooth_keyframes` |
| A curve of your own | `easing_cubic_bezier`, `easing_by`, `easing_of` |
| Moving to a new place in the layout | `animate_bounds`, inside a `shared_transition_area` |
| A value read only where it draws | `remember_animated_number`, `remember_transition_number` |

What the `anim_` functions return is lent for the callback that is running. To keep one, use
`AnimSpec::keep` in Rust and in kiln++. `spring` and `tween` return one that
is yours. In C all of these have the prefix `kiln_`.

## Drawing

The `draw_` functions fill or outline shapes in one colour. The `paint_` ones take a `DrawPaint`: a
colour or a gradient, alpha, a stroke with a path effect, a colour filter and a blend mode. Here a
dashed circle, and a tick that follows a path:

```rust
use kiln::*;

fn badge(done: f32) {
    canvas(move |d| {
        let (w, h) = d.size();
        let dashes = path_effect_dash(&[8, 6].map(|v| v as f32 * d.density()));
        d.paint_circle((w / 2.0, h / 2.0), w * 0.4, DrawPaint::new().color(argb(0xFF6750A4))
            .stroke(Stroke::new().width(3.0 * d.density()).path_effect(dashes)));

        let mut tick = Path::new();
        tick.move_to(w * 0.3, h * 0.5).line_to(w * 0.45, h * 0.65).line_to(w * 0.7, h * 0.35);
        let whole = tick.measure(false);
        let mut part = Path::new();
        whole.segment(0.0, whole.length() * done, &mut part, true);
        d.paint_path(&part, DrawPaint::new().color(argb(0xFF6750A4)).stroke(Stroke::new().width(4.0 * d.density())));
    }).size(96, 96);
}
```

```cpp
#include <kiln/kilnpp.hpp>

void badge(float done) {
    kpp::canvas([=](kpp::DrawScope d) {
        const auto [w, h] = d.size();
        const float dp = d.density();
        kpp::paint_circle(d, { w / 2, h / 2 }, w * 0.4f, kpp::DrawPaint().color(0x1FF6750A4)
            .stroke(kpp::Stroke().width(3 * dp).path_effect(kpp::path_effect_dash({ 8 * dp, 6 * dp }))));

        kpp::Path tick, part;
        tick.move_to(w * 0.3f, h * 0.5f).line_to(w * 0.45f, h * 0.65f).line_to(w * 0.7f, h * 0.35f);
        const kpp::PathMeasure whole(tick);
        whole.segment(0, whole.length() * done, part);
        kpp::paint_path(d, part, kpp::DrawPaint().color(0x1FF6750A4).stroke(kpp::Stroke().width(4 * dp)));
    }).size(96, 96);
}
```

In Rust a place, size or rectangle is written `(x, y)`, `(width, height)` or
`(left, top, right, bottom)`.

| For | Function |
|---|---|
| Several drawings faded, filtered or blended as one | `paint_together` |
| Text in a drawing | `remember_text_measurer`, `measure_text`, `draw_text` |
| Preparing once what is drawn often | the `draw_with_cache` setting |
| Recording a drawing to draw it again | `remember_graphics_layer`, `record`, `draw` |
| Joining, cutting and moving paths | `combine`, `add_path`, `translate`, `transform`, `from_svg` |
| Triangles, and a gradient over a grid of points | `paint_mesh`, `remember_mesh_gradient` |
| Polygons, stars, and one shape turning into another | `shape_regular_polygon`, `shape_star`, `shape_morph` |
| A shape from a path of your own, for the size it gets | `kiln_shape_path`, `kpp::shapes::path`, `Shape::path` |
| A picture, colour, gradient or drawing as a painter | `remember_image_painter`, `remember_color_painter`, `remember_brush_painter`, `remember_painter_by` |
| Many small moving pictures | `remember_particles`, `remember_texture_atlas`, the `particles` setting |

A brush or path effect is lent for the callback that is running. `Kept` holds one for longer, in
kiln++ and in Rust; in C use its `_keep` and `_free` functions.

## Styles

A design system can keep what its elements look like in styles: blocks that give properties their
values, some only while the element is pressed, hovered, selected, or in a state of the app's own. An
element remembers the style with its state, says it is `styled_by` it, and reads the values where it is
measured and drawn:

```rust
use kiln::*;

fn inset() -> *mut StyleProperty { style_number_property("chip/inset") }
fn fill() -> *mut StyleProperty { style_fill_property("chip/fill") }

fn chip(label: String, on: bool) {
    let source = remember_interaction_source();
    let state = remember_style_state_with(source);
    state.set_selected(on);
    let style = remember_resolved_style_with_state(style_of(|s| {
        s.number(inset(), 8);
        s.fill(fill(), argb(0xFFEADDFF));
        s.animate(move || {
            s.selected(move || s.fill(fill(), argb(0xFF6750A4)));
            s.hovered(move || s.number(inset(), 12));
        });
    }), state);
    stack().styled_by(style).hoverable(source)
        .placement(move |p| p.left(style.number(inset())))
        .appearance(move |a| {
            a.shape(Shape::rounded(8.0));
            a.background(style.fill(fill()));
        })
        .content(move || text(&label));
}
```

```cpp
#include <kiln/kilnpp.hpp>

kpp::StyleProperty inset() { return kpp::style_number_property("chip/inset"); }
kpp::StyleProperty fill() { return kpp::style_fill_property("chip/fill"); }

void chip(std::string label, bool on) {
    const auto source = kpp::remember_interaction_source();
    const auto state = kpp::remember_style_state(source);
    state.set_selected(on);
    const auto style = kpp::remember_resolved_style_with_state(kpp::style_of([](kpp::StyleScope s) {
        s.number(inset(), 8);
        s.fill(fill(), KILN_ARGB(0xFFEADDFF));
        s.animate([=] {
            s.selected([=] { s.fill(fill(), KILN_ARGB(0xFF6750A4)); });
            s.hovered([=] { s.number(inset(), 12); });
        });
    }), state);
    kpp::stack().styled_by(style).hoverable(source)
        .placement([=](kpp::BoundsScope p) { p.left(style.number(inset())); })
        .appearance([=](kpp::AppearanceScope a) {
            a.shape(kpp::shapes::rounded(8));
            a.background(style.fill(fill()));
        })
        .content([=] { kpp::text(label); });
}
```

| For | Function |
|---|---|
| Properties | `style_number_property`, and the same for `color`, `fill`, `shape`, `shadows`, `breadth`, `text`, `flag` |
| A value the elements below have too | a property made with `inherited` |
| A style over another | `style_then`; `apply` in a style's block |
| States of the app's own | the state's `set_on` and `set_number`; `on` and `state_number` in the block |
| A style for the elements inside | `provide_nested`, and `apply_nested` in theirs |
| Values that win over the states before them | `layer` |

A property is known by its name: the same name gives the same property. The values are there once the
element is, not while it is first composed.

## State of your own

A state holds a number, `bool`, text, or a value of a type of your own that can be compared. In Rust it
says `impl Value for`; lists, maps and options of values are values already. `update` changes one in place:

```rust
use kiln::*;

#[derive(Clone, PartialEq)]
struct Note { title: String, done: bool }
impl Value for Note {}

#[derive(Clone, PartialEq)]
struct Look { accent: u32 }
static LOOK: Local<Look> = Local::new(|| Look { accent: 0xff6750a4 });

fn notes() {
    let notes = remember_state(vec![Note { title: "Milk".into(), done: false }]);
    // Its readers run again when the count is another, not at every change of a note.
    let left = remember_derived(move || notes.with(|n| n.iter().filter(|n| !n.done).count()));
    on_change(move || left.get(), |n| println!("{n} left"));

    LOOK.provide(Look { accent: 0xff006a6a }, move || {
        text(format!("{} left", left.get())).color(argb(LOOK.current().accent));
        text("Done").on_click(move || notes.update(|n| n.iter_mut().for_each(|n| n.done = true)));
    });
}
```

```cpp
#include <kiln/kilnpp.hpp>

struct Look {
    kiln_color accent;
    bool operator==(const Look&) const = default;
};
const kpp::Local<Look> look(Look{ 0xff6750a4 });

void names() {
    const auto names = kpp::remember_state(std::vector<std::string>{ "Ada" });
    const auto many = kpp::remember_derived([=] { return names.get().size() > 3; });
    look.provide({ 0xff006a6a }, [=] {
        kpp::text(many.get() ? "Many" : "A few").color(look.current().accent);
        kpp::text("Add").on_click([=] { names.update([](auto& n) { n.push_back("Grace"); }); });
    });
}
```

Also here:

- `State::for_app` (`kpp::state_for_app`; `kiln_state_i64_new` and the like in C) makes a state outside
  content, for the whole app.
- `remember_saveable` keeps a number or text when the system ends the app in the background, and
  `remember_saveable_as` a value of your own, as a text (in kiln++, `remember_saveable` with two functions).
- `remember_movable_content` keeps what its content remembers when it shows somewhere else.
  `remember_saved_sections` keeps what each tab saved while another shows.
- `untracked` reads states without running again when they change.

## Layouts and input of your own

`layout_with` takes the rules of a layout: how it measures, and how wide or high it wants to be when a
parent asks. A child tells it numbers with `layout_number`:

```rust
use kiln::*;

/// Its elements side by side, as wide as their share.
fn shares() {
    layout_with()
        .rules(LayoutRules::new().measure(|s, children, c| {
            let children: Vec<_> = (0..children.count()).map(|i| children.at(i)).collect();
            let all: f32 = children.iter().map(|m| m.layout_number("share", 1)).sum();
            let placed: Vec<_> = children.iter().map(|m| {
                let width = (c.max_width as f32 * m.layout_number("share", 1) / all) as i32;
                m.measure(sys::kiln_int_constraints { min_width: width, max_width: width, ..c })
            }).collect();
            let height = placed.iter().map(|p| p.height()).max().unwrap_or(0);
            s.layout(c.max_width, height, move |p| {
                let mut x = 0;
                for child in &placed { p.place(*child, x, 0); x += child.width(); }
            })
        }))
        .content(|| {
            text("One").layout_number("share", 1);
            text("Two").layout_number("share", 2);
        });
}

/// The first 100 px of a scroll in it close it.
fn closing(content: impl FnMut() + 'static) {
    let closed = remember_state(0.0f32);
    stack().nested_scroll_by(NestedScrolling::new().on_pre_scroll(move |available, _| {
        let y = available.y.max(-100.0 - closed.get()).min(0.0);
        closed.set(closed.get() + y);
        sys::kiln_offset { x: 0.0, y }
    })).content(content);
}
```

```cpp
#include <kiln/kilnpp.hpp>

// A line as wide as the title turned out.
void underlined() {
    kpp::subcompose_layout([](kpp::MeasureScope s, kpp::SlotScope slots, kiln_int_constraints c) {
        const auto title = slots.compose("title", [] { kpp::text("A title"); }).at(0).measure({ 0, c.max_width, 0, c.max_height });
        const auto line = slots.compose("line", [] { kpp::spacer().background(0xff6750a4); }).at(0)
                              .measure({ title.width(), title.width(), 4, 4 });
        return s.layout(title.width(), title.height() + 4, [=](kpp::PlacementScope p) {
            p.place(title, 0, 0);
            p.place(line, 0, title.height());
        });
    });
}

// Takes the pictures that are dropped on it, or pasted into a field in it.
void pictures(kpp::State<std::string> shown) {
    kpp::stack().receive_content(kpp::ContentReceiving().on_receive([=](kpp::ReceivedContent content) {
        for (int32_t i = 0; i < content.count(); ++i)
            if (const auto uri = content.uri(i)) { shown.set(*uri); content.take(i); }
    })).content([] { kpp::text("Drop a picture here"); });
}
```

Also here:

- **Layouts.** A measured layout can carry lines and rulers of its own (`.line`, `.ruler`), which others
  align to; `fit_inside` keeps an element between rulers. `lazy_layout` composes only the items its
  measuring asks for. In `lookahead_layout`, `approach_layout` and `animate_bounds_in_lookahead` move an
  element to where it is going, and `on_rect_changed` tells where it is.
- **Input.** `on_interactions` and `interaction_start` follow and make presses, hovers and drags;
  `indication_of` draws what they look like. `remember_turn` lets one thing at a time change something.
  `detect_indirect_drags` takes drags from a touch pad beside the screen.
- **Scrolling.** `remember_scroll_animator` scrolls anything by an amount, and `remember_nested_scroller`
  lets a component of your own scroll with its parents. `shown_in_list` (and `_grid`, `_staggered_grid`,
  `_pager`) says which items are on the screen and where. `remember_velocity_meter` says how fast a gesture
  of your own was when it ended.

## Other apps and the system

`kiln/kiln_platform.h` (C), `kiln/kiln_platform.hpp` and `kpp::platform` (kiln++), and `kiln::platform`
(Rust) open other apps and ask Android for things. What gives an answer later is remembered as the
screen is composed, then started from a click:

```rust
use kiln::*;
use kiln::platform::*;

fn attach(note: State<String>) {
    let picker = remember_picker(move |picked| {
        if picked.count() > 0 { note.set(picked.uri(0)); }
    });
    text("Add a picture").on_click(move || { picker.pick_media(); });

    let permissions = remember_permission_launcher(|answer| {
        if answer.has("android.permission.POST_NOTIFICATIONS") {
            create_channel(NotificationChannel::new().id("notes").name("Notes"));
            platform::notify(Notification::new().id(1).channel_id("notes").title("Saved").text("Your note is safe."));
        }
    });
    text("Tell me").on_click(move || permissions.ask(&["android.permission.POST_NOTIFICATIONS"]));
}
```

```cpp
#include <kiln/kiln_platform.hpp>

namespace platform = kpp::platform;

void unlock(kpp::State<bool> open) {
    const auto authenticator = platform::remember_authenticator(platform::AuthenticationEvents()
        .on_success([=](platform::Authenticated) { open.set(true); }));
    kpp::text("Unlock").on_click([=] {
        authenticator.authenticate(platform::BiometricPromptInfo().title("Unlock your notes"));
    });
    kpp::text("Help").on_click([] { platform::open_browser_tab("https://example.com/help"); });
}
```

Also here:

- **Other apps.** `start_activity` and `remember_activity_launcher` (with an answer), documents, folders,
  contacts and the camera app; `share`, and `read_share` for what was shared with this one.
- **The browser.** A tab over the app, a session that loads pages ahead, pages to sign in on, and saved
  passwords and passkeys (`remember_credential_manager`).
- **Notifications and shortcuts.** Channels and what the user made of them (`channels`), replies
  (`on_notification_answer`), and what is shown now.
- **The device.** Where it is (`on_position`), vibration, files and folders the user chose
  (`document_at`, `folder_at`), other apps' names and icons, and picture in picture.

The permissions and manifest entries each needs are the same as from C++ ([Android](android.md)).

## The screen, stored data and background work

Also in `platform`. `current_device`, `current_surroundings` and the like say what the screen is like, and
content that asks runs again when it is otherwise. `remember_screen` gives what a click can use: the
clipboard, the keyboard, focus, vibration, links, autofill and the system bars.

```cpp
#include <kiln/kiln_platform.hpp>

namespace platform = kpp::platform;

void player(kpp::State<bool> full) {
    const auto screen = platform::remember_screen();
    kpp::text(platform::current_device().is_landscape() ? "Wide" : "Tall");
    kpp::text("Full screen").on_click([=] {
        full.toggle();
        full.get() ? screen.hide_system_bars() : screen.show_system_bars();
    });
    kpp::text("Copy the link").on_click([=] { screen.copy("https://example.com/film"); });
    platform::secure_window();      // not in screenshots while this shows
}
```

Work runs also when the app is closed. Register it as the app starts; each run ends with `finish`, once:

```rust
use kiln::*;
use kiln::platform::*;
use sys::kiln_result_kind::*;

fn app_starts() {
    register_work("upload", |run| {
        let file = run.input().text("file").unwrap_or_default();
        run.set_progress([Extra::new().name("percent").number(10)]);
        println!("sending {file}, attempt {}", run.attempt());
        run.finish(KILN_RESULT_KIND_SUCCESS);
    });
}

fn uploads(file: String) {
    let running = remember_state(0);
    on_work(WorkFilter::new().tags(&["upload"]).unfinished_only(true), move |works| running.set(works.count()));
    text(format!("{} left", running.get())).on_click(move || {
        start_work(Work::new().worker("upload").tags(&["upload"])
            .network(sys::kiln_network_type::KILN_NETWORK_TYPE_CONNECTED)
            .input([Extra::new().name("file").text(&file)]));
    });
}
```

Also here:

- **The content's own settings.** `with_density`, `with_layout_direction`, `with_locales`,
  `with_touch_settings` and `with_links_opened_by` change them for what is inside.
- **While it shows.** `keep_item`, `on_trim_memory`, `report_drawn_when`, and `remember_back_gesture` for
  content that follows the finger.
- **Typing.** `remember_typed_input` is for what draws its own text, such as a terminal: it says what the
  keyboard wants, and `set_text` tells it what is there now.
- **Stored data.** `open_settings` adds lists, bytes and several changes at once to `Preferences`;
  `open_stored_text` is a file of your own format that is written whole or not at all.
- **Secrets.** Names in a secure store, and `make_key` for keys that stay in the device's hardware.
- **Work and alarms.** Chains (`begin_work(...).then(...)`), `find_work`, `update_work`, cancelling, and
  `pending_alarms`.

## Words, pictures and the network

Also in `platform`. Numbers, dates and letters follow the user's language, or the one that is given:

```rust
use kiln::*;
use kiln::platform::*;

fn summary(notes: i64) {
    text(format_text("%s has %,d notes", &["Ada".into(), notes.into()]));
    text(format!("Today is {}", format_date_with(today(), "MMMMEEEEd", "")));
    let week = weekday_names_with(true, "");
    row().content(move || for day in &week { text(day); });
}
```

`start_streaming` gives an answer from the network in pieces as they arrive, and `start_sensor` what a
sensor measures until `stop_sensor`.

A picture gives colours for what is around it, and a transfer says how far it is:

```cpp
#include <kiln/kiln_platform.hpp>

namespace platform = kpp::platform;

void cover(kpp::ImageBitmap picture, kpp::State<int64_t> percent) {
    const auto behind = kpp::remember_state<int64_t>(0);
    platform::on_picture_colors(picture, {}, [=](platform::PictureColors all) {
        const int best = all.find(KILN_PLATFORM_TONE_DARK_VIBRANT);
        if (best >= 0) behind.set(int64_t(all.color(best)));
    });
    kpp::column().background(kiln_color(behind.get())).content([=] {
        kpp::text("Save").on_click([=] {
            platform::start_transfer(platform::Transfer().url("https://example.com/cover.png").file(kpp::files_dir() + "/cover.png"),
                [](platform::TransferAnswer answer) { if (!answer.ok()) kpp::log_error("cover", answer.error().c_str()); },
                [=](int64_t received, int64_t total) { if (total > 0) percent.set(received * 100 / total); });
        });
    });
}
```

Also here:

- **Languages.** `language_of`, `best_language` for what the app has, `upper_case` and the like;
  `change_case` on a styled text keeps its styles.
- **Dates.** `format_date` takes what to show, `format_date_as` a pattern, and `parse_date` reads one back.
- **Colours.** `contrast`, `luminance`, `minimum_alpha`, `to_hsl` and `from_hsl`.
- **Paths.** `path_to_svg` and back, `path_part`, `reverse_path`, `steps_of`, and `remember_path_area` for
  touches on a shape.
- **The network.** `current_network`, `url_encode` and `form_body`.

## Players, pictures from an address and surfaces

`kiln_playback.h`, `kpp::playback` and `kiln::playback` have the rest of the player: playlists with
details, licences and parts of a file, tracks, subtitles, and what happens while it plays.

```cpp
#include <kiln/kiln_playback.hpp>

namespace playback = kpp::playback;

void film() {
    kpp::Player player;
    const auto problem = kpp::remember_state(std::string());
    const auto started = kpp::remember_state(false);
    if (!started.get()) {
        started.set(true);
        playback::set_items(player, {
            playback::Item().uri("https://example.com/film.mpd").metadata(playback::MediaMetadata().title("The film"))
                .license(playback::License().scheme("widevine").url("https://example.com/keys")),
            playback::Item().uri("https://example.com/extra.mp4").clip(playback::MediaItemClippingConfiguration().start_position_ms(5000)),
        });
        playback::set_track_selection(player, playback::TrackSelectionParameters().preferred_audio_languages({ "ja", "en" }).max_video_height(1080));
        player.prepare();
    }
    playback::while_playing(player, playback::Events().on_error([=](int32_t code, const char*) { problem.set(playback::error_name(code)); }));
    kpp::stack().content([=] {
        playback::subtitles(player).fill();
        kpp::text(problem.get());
    });
}
```

- **The playlist.** `item_at`, `current_item`, `add_items`, `replace_items`, `set_shuffle_order`,
  `seek_to_next_item`.
- **Tracks.** `tracks_of` lists them with their languages, sizes and bit rates. `track_selection_of` gives
  the settings now, to change one and give back.
- **Subtitles.** `subtitles` shows the player's, `cue_subtitles` the app's own, and `cues_of` gives the words.
- **Media sessions.** `set_session_details` for what the notification says, and `answer_requests` when a
  car, watch or assistant asks for something to play.

A picture from an address can show anything while it loads or when it fails:

```rust
use kiln::*;

fn cover(address: &str) {
    picture_content().load(ImageLoad::new().model(address)).size(96, 96).content(|scope| match ImageLoadState::from(scope.image().state()) {
        ImageLoadState::Success => { picture_of(scope).fill(); }
        ImageLoadState::Failed => { text("No picture"); }
        _ => { text("Loading"); }
    });
}
```

- `loaded_picture` is the short form, with a painter for each state. `load_picture` loads one without
  showing it, and `remember_loaded_painter` gives a painter.
- `ImageLoad` takes request headers, a size, rounded corners, which caches to use, and `change`: a
  function that makes another picture of the loaded one.
- `clear_image_memory`, `forget_image` and `set_image_memory_limit` look after the caches.

`external_surface` is a place that something else draws, such as a game or a decoder. Its window is an
`ANativeWindow*`, valid from `on_created` until `on_destroyed`:

```rust
use kiln::*;

fn game() {
    external_surface().size(320, 180).is_opaque(true)
        .on_created(|window: *mut std::ffi::c_void, width, height| log(LogLevel::Info, "game", &format!("{window:?} {width} x {height}")))
        .on_destroyed(|_| log(LogLevel::Info, "game", "stop drawing"));
}
```

`embedded_external_surface` is drawn with the elements around it, so they can clip, turn and fade it.

## The camera, speaking and listening

`kiln_capture.h`, `kpp::capture` and `kiln::capture` have the rest of the camera: which cameras there are,
every option, pictures, frames to look at, recordings, effects, and two cameras at once. The app needs the
`CAMERA` permission first, and `RECORD_AUDIO` for a recording with sound.

```cpp
#include <kiln/kiln_capture.hpp>

#include <memory>

namespace capture = kpp::capture;

void camera_screen() {
    const auto said = kpp::remember_state(std::string());
    const auto recording = kpp::remember<std::shared_ptr<kpp::Camera::Recording>>([] { return std::make_shared<kpp::Camera::Recording>(); });
    const auto camera = capture::remember_camera("0", capture::CameraOptions()
        .pictures(capture::StillOptions().jpeg_quality(90))
        .video(capture::VideoOptions().qualities({ KILN_QUALITY_FHD, KILN_QUALITY_HD })));
    kpp::column().content([=] {
        capture::viewfinder(camera).size(300, 400);
        kpp::text("Take a picture").on_click([=] {
            capture::take_picture(camera, capture::PictureOptions().place(capture::PicturePlace().gallery(capture::GalleryEntry())),
                capture::PictureEvents().on_done([=](capture::PictureResult r) { said.set(r.ok() ? r.saved_uri() : r.message()); }));
        });
        kpp::text("Record").on_click([=] {
            *recording = capture::start_recording(camera, capture::RecordingOptions().gallery(capture::GalleryEntry()).max_duration_ms(60000),
                [=](capture::RecordingEvent e) { if (e.type() == KILN_VIDEO_RECORD_EVENT_TYPE_FINALIZE) said.set(e.output_uri()); });
        });
        kpp::text("Stop").on_click([=] { recording->stop(); });
        kpp::text(said.get());
    });
}
```

- **Which camera.** `camera_ids`, `find_camera` and `camera_of` say what each can do: sizes, frame rates,
  recording qualities, zoom, HDR and which others it opens with. `can_open` asks if outputs go together.
- **Options.** `CameraOptions` count when the camera opens. Give `remember_camera` another `input` to open
  it again with others. `required` and `preferred` name what a session should have, and
  `selected_feature_at` says what it got.
- **Now.** `status_of` has the state, zoom, exposure and torch, and content that asks runs again when they
  change. Zoom, torch and flash are set with `kiln_camera_*`, as before.
- **Pictures.** One goes to a file, the device's pictures or a function of the app's (`PicturePlace`).
  Without a place, its bytes are in the result.
- **The screen as a flash.** With `KILN_FLASH_MODE_SCREEN`, `on_screen_flash` gives a ticket. Light the
  screen, then call `screen_flash_ready` with it.
- **Recordings.** Keep what `start_recording` returns: it stops when that is freed. `sound_steps` change
  the sound on its way to the file.
- **Effects.** `remember_overlay` draws over the frames with a canvas. An `Effect` changes pictures with
  `on_picture`, or takes the frames of the preview and the recording for OpenGL or Vulkan.
- **Two cameras.** `remember_camera_pair` opens two with their own options. `remember_camera_mix` puts both
  in one picture.

`set_analyzer` gives each frame on a thread of the camera's. States are set on the main thread, which
`post` goes to (`kiln_post` in C):

```rust
use kiln::capture::{self, *};
use kiln::*;

// `light` is made once with State::for_app(0), so that it is still there for a frame that comes late.
fn brightness(light: State<u64>) {
    let camera = capture::remember_camera("0", capture::CameraOptions::new().analysis(capture::AnalysisOptions::new().target_size((640, 480))));
    let started = remember_state(false);
    if !started.get() {
        started.set(true);
        set_analyzer(camera, move |frame| {
            let y = frame.plane_bytes(0);
            let average = y.iter().map(|b| *b as u64).sum::<u64>() / y.len().max(1) as u64;
            post(move || light.set(average));
        });
    }
    text(format!("Brightness {}", light.get()));
}
```

The platform module has the rest of speaking and listening: voices, languages, pauses, volume and what the
speech is for, and everything the recogniser heard with how sure it is:

```rust
use kiln::platform::*;
use kiln::*;

fn talk() {
    let speaker = remember_text_to_speech();
    let recognizer = remember_speech_recognizer(false);
    let heard = remember_state(String::new());
    text("Say it").on_click(move || {
        set_speech_use(speaker, SpeechUse::Assistant);
        say_with(speaker, "What would you like?", SpeechOptions::new().flush(true).volume(0.8));
    });
    text("Listen").on_click(move || listen(recognizer, ListenOptions::new().language("en-GB"), ListenEvents::new().on_heard(move |h| heard.set(h.candidates().join(" or ")))));
    text(heard.get());
}
```

## Home screen widgets

A widget is content that the launcher draws, from elements of its own: `kiln::widget` in Rust,
`kpp::widget` (`kiln_widget.hpp`) in kiln++ and `kiln_widget_*` (`kiln_widget.h`) in C. Register widgets
and actions as the library loads: the system starts the app without an activity to draw one.

```rust
use kiln::widget::*;

fn register() {
    register_widget_with("notes", || {
        scaffold().title_bar(|| title_bar("ic_note", "Notes")).content(|| {
            text(state_text("last").unwrap_or("No notes yet".into())).color(Role::OnSurface).font_size(18);
            lazy_column().content(|list| list.items(3, |i| text(format!("Note {i}")).color(Role::OnSurface)));
            filled_button("Add").on_click(|| change_state(name(), id(), |stored| stored.set_text("last", "A new note")));
        });
    }, Definition::new().sizes(Sizes::Exact));
    register_action("clear", |run| run.change_state(|stored| stored.clear()));
}
```

```cpp
#include <kiln/kiln_widget.hpp>

namespace widget = kpp::widget;

void register_widgets() {
    widget::register_widget("counter", [] {
        widget::column().fill_width(true).padding(12).background(KILN_WIDGET_ROLE_WIDGET_BACKGROUND).widget_background(true).align(KILN_ALIGN_CENTER).content([] {
            widget::text(std::to_string(widget::state_number("taps").value_or(0)) + " taps").color(KILN_WIDGET_ROLE_ON_SURFACE);
            widget::button("Tap").tap("tap");
            if (widget::width() > 200) widget::button("Open").tap(widget::Tap().link("app://counter"));
        });
    });
    widget::register_action("tap", [](widget::ActionRun run) {
        run.change_state([](widget::Stored stored) { stored.set_number("taps", stored.number("taps") + 1); });
    });
}
```

- **The manifest.** Name the widgets in `kiln.toml` and describe them in `res/xml`, as
  [android.md](android.md) shows.
- **Settings.** These elements have settings of their own, not those of the app's elements: size,
  `expand`, padding, background, corners, a tap, a description for screen readers.
- **Colours.** A role follows the system's colours, by day and by night. A colour, a pair for day and
  night, or a resource by name work too, and `theme` changes the roles for its content.
- **Taps.** `on_click` runs a function of the content. `tap` runs a registered action, opens the app at
  a link, sends a broadcast or starts a service, with values. The widget is drawn again after a
  function or an action.
- **What is stored.** Each widget on the home screen has texts, numbers and flags of its own.
  `change_state` changes them and draws it again; the content reads them with `state_text` and the like.
- **Loading.** `on_load` gets what the content needs first, then calls `ready`.
- **From the app.** `update_all`, `update` and `update_if` draw widgets again, `request_pin` asks the
  user to place one, and `show_previews` gives the launcher pictures for its list.

## Layouts that follow the window

`kiln/kiln_adaptive.h`, `kiln/kiln_adaptive.hpp` (`kpp::adaptive`) and `kiln::adaptive`; it comes with
Material 3. `current_window` says how wide and high the window is, whether it is folded on a table, and
its hinges. Content that asks runs again when that changes.

`suite_scaffold` puts the app's places in a bar at the bottom of a narrow window and in a rail beside
the content of a wide one:

```rust
use kiln::adaptive::*;
use kiln::*;

fn app() {
    let tab = remember_state(0);
    suite_scaffold().items(move || {
        suite_item(tab.get() == 0).label(|| text("Notes")).on_click(move || tab.set(0));
        suite_item(tab.get() == 1).label(|| text("Search")).on_click(move || tab.set(1));
    }).content(move || { if tab.get() == 0 { notes() } else { text("Search"); } });
}

fn notes() {
    let panes = remember_list_panes();
    panes_layout(panes).drag_handle(true)
        .side(move || text("Note 7").on_click(move || panes.go_with(Pane::Main, Some("7"))))
        .main(move || text(panes.content(Pane::Main).map_or("Pick a note".into(), |id| format!("Note {id}"))));
}
```

`panes_layout` shows a list and its details beside each other where there is room, and one of them where
there is not: `go` shows a pane, with the id of what it is about, and the back gesture or `go_back`
returns. `remember_supporting_panes` is the same for a main pane and what supports it. `PanesOptions`
says how many fit, what one without room does (`Adapt`: nothing, below another, or over the others), and
the places the line between two rests at; `PaneLook` says how wide a pane is and how it comes and goes.

`display` shows screens over a back stack that is a list of texts the app changes itself:

```cpp
#include <kiln/kiln_adaptive.hpp>

namespace adaptive = kpp::adaptive;

void app() {
    const auto stack = adaptive::remember_back_stack({ "notes" });
    adaptive::display(stack, [=](adaptive::Screen screen) {
        if (screen.key() == "notes") {
            screen.list_pane("", [] { kpp::text("Pick a note"); });
            screen.content([=] { kpp::text("Note 7").on_click([=] { stack.push("note/7"); }); });
        } else {
            screen.detail_pane();
            screen.content([=, note = screen.key()] { kpp::text(note).on_click([=] { stack.pop(); }); });
        }
    }).list_panes(true);
}
```

Each screen says what it shows and, when it wants to, that it is a dialog, a pane, or how it comes and
goes. `together` and `arrange` show several of the last ones in a layout of the app's own, and
`send_result` and `on_result` hand a value from one screen to another. `match_link` finds which of the
app's patterns a link matches, and what is in its `{places}`. With routes and arguments in place of a
list of texts, use [navigation](#navigation).

## Screens, data, pages and constraints

What an app adds with a library of its own is there from C, kiln++ and Rust as well:

| For | C++ `LIBS` | C | kiln++ | Rust feature and module |
|---|---|---|---|---|
| [Navigation](navigation.md) | `kiln_navigation` | `kiln/kiln_nav.h` | `kiln/kiln_nav.hpp`, `kpp::nav` | `navigation`, `kiln::nav` |
| [A database](data.md#sqlite) | `kiln_sqlite` | `kiln/kiln_db.h` | `kiln/kilnpp_db.hpp`, `kpp::db` | `database`, `kiln::db` |
| [Paging](data.md#paging) | `kiln_paging` | `kiln/kiln_paging.h` | `kiln/kilnpp_paging.hpp`, `kpp::paging` | `paging`, `kiln::paging` |
| [Constraint layouts](layout.md#constraintlayout) | `kiln_constraintlayout` | `kiln/kiln_constraint.h` | `kiln/kiln_constraint.hpp`, `kpp::constraint` | `constraint`, `kiln::constraint` |

In the AAR they are in `kiln`, except the database, which is in `kiln_sqlite3`: add
`kiln::kiln_sqlite3` to the app's libraries.

### Navigation

```rust
use kiln::nav::{self, *};
use kiln::*;

fn app() {
    let nav = nav::remember_controller();
    nav::host(nav, "home", move |screens| {
        screens.composable("home", move |_| text("Open note 42").on_click(move || nav.navigate("note/42")));
        screens.composable_with("note/{id}", move |note| {
            text(format!("Note {}", note.get_long("id"))).on_click(move || { nav.pop_back_stack(); })
        }, DestinationOptions::new().arguments([Argument::new().name("id").type_(nav::Type::Long)]));
    });
}
```

```cpp
#include <kiln/kiln_nav.hpp>

void app() {
    namespace nav = kpp::nav;
    auto controller = nav::remember_controller();
    nav::host(controller, "home", [=](nav::Graph screens) {
        screens.composable("home", [=](nav::Entry) {
            kpp::text("Open note 42").on_click([=] { controller.navigate("note/42"); });
        });
        screens.composable("note/{id}", [](nav::Entry note) {
            kpp::text("Note " + std::to_string(note.get_long("id")));
        }, nav::DestinationOptions().arguments({ nav::Argument().name("id").type(KILN_NAV_TYPE_LONG) }));
    });
}
```

```c
#include <kiln/kiln_nav.h>

#include <stdio.h>

static void home(void* nav, kiln_nav_entry* entry) {
    (void)nav;
    (void)entry;
    kiln_basic_text(KILN_HERE, "Home", NULL, NULL, NULL);
}
static void note(void* nav, kiln_nav_entry* entry) {
    (void)nav;
    char title[32];
    snprintf(title, sizeof title, "Note %lld", (long long)kiln_nav_entry_get_long(entry, "id", 0));
    kiln_basic_text(KILN_HERE, title, NULL, NULL, NULL);
}
static void screens(void* nav, kiln_nav_graph* graph) {
    kiln_nav_fn_entry h = { home, nav, NULL }, n = { note, nav, NULL };
    kiln_nav_graph_composable(graph, "home", h, NULL);
    kiln_nav_argument id;
    kiln_nav_argument_init(&id);
    id.name = "id";
    id.type = KILN_NAV_TYPE_LONG;
    kiln_nav_destination_options options;
    kiln_nav_destination_options_init(&options);
    options.arguments = &id;
    options.arguments_count = 1;
    kiln_nav_graph_composable(graph, "note/{id}", n, &options);
}
static void app(void* user) {
    (void)user;
    kiln_nav_controller* nav = kiln_nav_remember_controller(KILN_HERE);
    kiln_nav_fn_graph graph = { screens, nav, NULL };
    kiln_nav_host(KILN_HERE, nav, "home", graph, NULL, NULL);   /* later: kiln_nav_controller_navigate(nav, "note/42", NULL) */
}
```

* A screen gives a value back with `set_result(name, value)` before it is popped. The screen it
  returns to reads it with `result(name)`.
* `NavigateOptions`, `HostOptions` and `DestinationOptions` have what the C++ options have: one copy
  on top, popping up to a route, transitions, deep links.

### A database

Work is given as a function over a connection and runs on another thread. It must not touch content
or states. Its result comes back on the main thread.

```rust
use kiln::db::{self, *};
use kiln::*;

fn open() -> Database {
    Database::open(db::Options::new().name("notes.db").version(1).on_create(|c| {
        c.execute("CREATE TABLE note (id INTEGER PRIMARY KEY, title TEXT NOT NULL)", &[])
    }))
}

fn notes(db: &Database) {
    let titles = db::remember_query(db, &["note"], |c| c.query("SELECT title FROM note", &[], |row| row.get::<String>(0)));
    let count = titles.get().map_or(0, |t| t.len());
    let db = db.clone();
    text(format!("{count} notes")).on_click(move || {
        db.write(|c| c.execute("INSERT INTO note (title) VALUES (?)", &[&"Milk"]), |result| if let Err(e) = result { log!(Error, "Notes", "{e}") })
    });
}
```

```cpp
#include <kiln/kilnpp_db.hpp>

namespace db = kpp::db;

db::Database open_notes() {
    return db::open(db::Options().name("notes.db").version(1).on_create([](db::Connection c) {
        c.execute("CREATE TABLE note (id INTEGER PRIMARY KEY, title TEXT NOT NULL)");
    }));
}

void notes(db::Database notes) {
    auto titles = db::remember_query<std::vector<std::string>>(notes, { "note" }, [](db::Connection c) {
        return db::rows(db::prepare(c, "SELECT title FROM note"), [](db::Statement row) { return row.get_text(0); });
    });
    kpp::text(std::to_string(titles ? titles->size() : 0) + " notes").on_click([=] {
        notes.write([](db::Connection c) { db::prepare(c, "INSERT INTO note (title) VALUES (?)", "Milk").step(); });
    });
}
```

```c
#include <kiln/kiln_db.h>

#include <stdlib.h>

static void insert(void* title, kiln_db_connection* c) {
    kiln_db_statement* s = kiln_db_connection_prepare(c, "INSERT INTO note (title) VALUES (?)");
    kiln_db_statement_bind_text(s, 1, title);
    kiln_db_statement_step(s);
}
static void inserted(void* user, const char* error) { (void)user; (void)error; /* "" when it worked */ }

void add_note(kiln_db_database* db, char* title /* malloc'd: freed when the work is done */) {
    kiln_db_fn_connection work = { insert, title, free };
    kiln_fn_str done = { inserted, NULL, NULL };
    kiln_db_database_write(db, work, done);
}
```

* A write is one transaction. The first error is kept, the calls after it do nothing, and the write
  is rolled back. In Rust `?` ends the work early.
* `remember_query` (C: `kiln_db_observe`) reads again after each write that changes one of the
  tables. Give what else the query uses as its input: it starts again when that changes.
* Opening is cheap, and the first work makes the file. A Rust `Database` closes when its last clone is
  gone. In C and kiln++ call `kiln_db_database_close`, `close()`.

### Paging

A function loads one page: it is given the page's key, and gives the items and the keys around it.
It may finish later, from any thread.

```rust
use kiln::paging::{self, Load};
use kiln::*;

fn notes() {
    let notes = paging::remember_items(paging::Config::new().page_size(30), |load: Load<String>| {
        let page: usize = load.key().map_or(0, |k| k.parse().unwrap());
        std::thread::spawn(move || {
            let items = (0..load.size()).map(|i| format!("Note {i} of page {page}")).collect::<Vec<_>>();
            load.finish(items, None, Some(&(page + 1).to_string()));
        });
    });
    lazy_column(move |list| list.items(notes.count(), |i| i as i64, move |i| match notes.get(i) {
        Some(note) => text(note.as_str()),
        None => text("..."),
    }));
}
```

```cpp
#include <kiln/kilnpp_paging.hpp>

#include <thread>

void notes() {
    auto notes = kpp::paging::remember_list<std::string>(kpp::paging::Config().page_size(30), [](kpp::paging::Page<std::string> page) {
        std::thread([page] {
            const int n = page.key() ? std::stoi(*page.key()) : 0;
            page.finish({ "First of page " + std::to_string(n) }, {}, std::to_string(n + 1));
        }).detach();
    });
    kpp::lazy_column([=](kpp::LazyScope list) {
        list.items(notes.count(), [=](int i) {
            auto note = notes.get(i);
            kpp::text(note ? *note : "...");
        });
    });
}
```

* Items are of any type in kiln++ and Rust. In C each is an `int64_t` (an index, or a pointer cast to
  one), with a function that is called when it is no longer used. 0 is a placeholder.
* `status` says whether a side is loading, failed or at its end; `retry` loads again what failed, and
  `refresh` everything. `reload` is for when what the pages are made of has changed.

A list that is stored on the device and comes from the network has two functions. One gives pages of what
is stored. The other is asked for more when that ends, and when the list opens; it stores the answer:

```rust
use kiln::paging::{self, LoadType};
use kiln::*;
use std::sync::{Arc, Mutex};

fn stored_notes(store: Arc<Mutex<Vec<String>>>) -> paging::Items<String> {
    let reading = store.clone();
    paging::remember_remote_items(paging::Config::new().page_size(30), true, move |load| {
        let all = reading.lock().unwrap();
        let last = all.len().saturating_sub(1) / 30;
        let page = load.key().map_or(0, |k| k.parse().unwrap()).min(last);
        let (before, after) = (page.checked_sub(1).map(|p| p.to_string()), (page < last).then(|| (page + 1).to_string()));
        load.finish(all.iter().skip(page * 30).take(30).cloned().collect::<Vec<_>>(), before.as_deref(), after.as_deref());
    }, move |remote| {
        let store = store.clone();
        std::thread::spawn(move || match remote.kind() {
            LoadType::Prepend => remote.finish(true),
            kind => {
                let mut all = store.lock().unwrap();
                if kind == LoadType::Refresh { all.clear(); }
                let from = all.len();
                all.extend((from..from + 60).map(|i| format!("Note {i}")));
                remote.finish(all.len() >= 600);
            }
        });
    })
}
```

In kiln++ it is `kpp::paging::remember_remote_list<T>`. After a refresh the stored list may be shorter
than the page that is asked for, so give the last page there is, as above.

### Constraint layouts

The constraints name their elements, and `layout_id` gives an element its name.

```rust
use kiln::constraint::{self, *};
use kiln::*;

fn contact() {
    let places = constraint::remember_set(|c| {
        c.constrain("photo", |i| {
            i.link(Edge::Start, "parent", Edge::Start);
            i.link(Edge::Top, "parent", Edge::Top);
        });
        c.constrain("name", |i| {
            i.link_with(Edge::Start, "photo", Edge::End, 16, 0);
            i.center_vertically("photo");
        });
    }, 0);
    constraint::layout(places).content(|| {
        spacer().layout_id("photo").size(48, 48).background(argb(0xff6750a4));
        text("Ada").layout_id("name");
    });
}
```

A `Size` gives an element's width or height another rule, such as a part of the parent's; `min_wrap_content`
and `max_wrap_content` keep it no smaller, or no larger, than what it holds.

```cpp
#include <kiln/kiln_constraint.hpp>

void contact() {
    namespace constraint = kpp::constraint;
    auto places = constraint::remember_set([](constraint::Scope c) {
        c.constrain("photo", [](constraint::Item i) {
            i.link(KILN_CONSTRAINT_EDGE_START, "parent", KILN_CONSTRAINT_EDGE_START);
            i.link(KILN_CONSTRAINT_EDGE_TOP, "parent", KILN_CONSTRAINT_EDGE_TOP);
        });
        c.constrain("name", [](constraint::Item i) {
            i.link(KILN_CONSTRAINT_EDGE_START, "photo", KILN_CONSTRAINT_EDGE_END, 16);
            i.center_vertically("photo");
        });
    }, kpp::Key(0));
    constraint::layout(places).content([] {
        kpp::spacer().layout_id("photo").size(48).background(0xff6750a4);
        kpp::text("Ada").layout_id("name");
    });
}
```

Guidelines, barriers, chains, flows and grids are functions of the same scope. `remember_json_set`
reads constraints from JSON5, and `motion_layout`, `remember_scene` and `scene_layout` move between
sets of them.

## View models and the lifecycle

A view model keeps what a screen works with through a change of configuration, and while the screen
is on the back stack:

```rust
use kiln::*;
use std::cell::Cell;

struct Notes { opened: Cell<i32> }

fn screen() {
    let notes = view_model("notes", |saved| Notes { opened: Cell::new(saved.get("opened").map_or(0, |n| n.parse().unwrap())) });
    while_started(0, || log!(Info, "Notes", "shows"), || log!(Info, "Notes", "does not show"));
    text(format!("{}", notes.opened.get()));
}
```

```cpp
#include <kiln/kilnpp.hpp>

struct Notes { int opened = 0; };

void screen() {
    auto notes = kpp::view_model<Notes>("notes", [](kpp::SavedTexts saved) { return Notes{ std::stoi(saved.get("opened").value_or("0")) }; });
    kpp::while_started(kpp::Key(0), [] { /* shows */ }, [] { /* does not show */ });
    kpp::text(std::to_string(notes->opened));
}
```

`saved` holds texts by name that also come back when the system ended the app in the background: set
them as they change. In C, `kiln_remember_view_model` keeps an `int64_t`, a pointer cast to one, and
calls `clear` with it at the end.
