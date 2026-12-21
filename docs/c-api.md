# The C API, kiln++ and Rust

kiln has three ways in:

| API | Header | For |
|---|---|---|
| C++ | `kiln/kiln.hpp` and the module headers | Apps built in the kiln tree, with the whole toolkit |
| C | `kiln/kiln.h`, `kiln/kiln_base.h`, `kiln/kiln_m3.h` | C, other languages, and apps built against the AAR |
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
  `kiln_mod_padding_all(kiln_mod_fill_max_width(NULL, 1), 16)`. A modifier is valid
  until the content callback that made it returns.
* **Handles.** Shapes, text styles, animation specs and images are reference counted:
  the call that creates one returns a reference, and `_release` drops it.
* **Strings** are UTF-8 and copied. A string that kiln returns stays valid until the next
  call on that thread that returns a string.
* **Callback objects.** What a callback receives (a draw scope, measurables and
  placeables, layout coordinates, a text layout result) is valid until it returns. A text
  layout result can be kept with `kiln_text_layout_result_retain`.
* **Threads.** Composable calls work only inside content, on the main thread.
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
* **Numbers** are dp, or sp for text, and can be whole: `.padding(16)`.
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

[Glass controls](glass.md) are a feature of the crate, which also links their library:

```toml
kiln = { path = "...", features = ["glass"] }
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
    const kiln_arrangement gap = { KILN_ARRANGE_SPACED_BY, 8, NAN };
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
