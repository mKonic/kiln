# The guides in Rust

The other pages show C++. This one has their examples in Rust, page by page, with what differs. [The Rust
section of the C API page](c-api.md#rust) says how elements, numbers and keys work, and `kiln create --rust`
makes an app to try them in.

Every example starts with `use kiln::*;`.

## State

[Composables and state](composables.md) in Rust. An element is a function that shows others, and
`remember_state` keeps a value for it:

```rust
use kiln::*;

fn greeting(name: &str) {
    text(format!("Hello, {name}"));
}

fn counter() {
    let count = remember_state(0);
    m3::button().on_click(move || count.set(count.get() + 1)).content(move || {
        m3::text(format!("Pressed {} times", count.get()))
    });
}
```

A `State` is small and `Copy`: closures take it with `move`, and each use is the same state. `get` in content
runs that content again when the value changes, and `with` reads without a copy.

`remember_saveable` survives the process, and `remember` keeps an object of your own:

```rust
use kiln::*;

fn tabs() {
    let tab = remember_saveable(0);
    let seen: &mut Vec<i32> = remember(Vec::new);
    if !seen.contains(&tab.get()) { seen.push(tab.get()); }
    text(format!("Tab {}, {} seen", tab.get(), seen.len())).on_click(move || tab.set(tab.get() + 1));
}
```

### The first app

[Your first app](first-app.md) in Rust: a screen with its bar, a switch, a button and a list. `kiln create
--rust` begins with one much like it.

```rust
use kiln::*;

fn counter_screen() {
    let (count, fast) = (remember_state(0), remember_state(false));
    m3::scaffold().top_bar(|| m3::top_app_bar(|| m3::text("Counter"))).content(move |space| {
        column().fill().padding_of(space).padding(16).gap(16).content(move || {
            m3::text(format!("Pressed {} times", count.get())).style(m3::typography().headline_medium);
            row().gap(8).align_items(Align::Center).content(move || {
                m3::switch(fast.get()).on_checked_change(move |on| fast.set(on));
                m3::text("Count by ten")
            });
            m3::button().label("Add").on_click(move || count.set(count.get() + if fast.get() { 10 } else { 1 }));
            lazy_column(move |s| s.items(count.get(), |i| i as i64, |i| m3::text(format!("Row {i}")))).weight(1);
        });
    });
}
```

### Effects

`launched_effect` starts work when its keys change, and stops it when the content goes away. Rust has no
coroutines here: a step says what comes after it.

```rust
use kiln::*;

fn clock() {
    let seconds = remember_state(0);
    launched_effect(&[0], move |task| tick(task, seconds));
    text(format!("Running for {} s", seconds.get()));
}

fn tick(task: &Task, seconds: State<i32>) {
    task.delay(1000, move |task| {
        seconds.set(seconds.get() + 1);
        tick(task, seconds);
    });
}
```

`disposable_effect` gives what ends it:

```rust
use kiln::*;

fn listening(topic: &'static str) {
    disposable_effect(&[key_text(topic).value], move || {
        subscribe(topic);
        move || unsubscribe(topic)
    });
}

fn subscribe(topic: &str) { log!(Info, "Topics", "to {topic}"); }
fn unsubscribe(topic: &str) { log!(Info, "Topics", "no longer to {topic}"); }
```

Animations and scrolling start from an event as they are, with no scope to launch them in:

```rust
use kiln::*;

fn feed() {
    let list = remember_lazy_list_state();
    column().fill().content(move || {
        m3::button().label("Back to top").on_click(move || list.animate_scroll_to_item(0, 0));
        lazy_column(|s| s.items(100, |i| i as i64, |i| text(format!("Row {i}")))).state(list).weight(1);
    });
}
```

### Work from other threads

What C++ does with flows is a state here. `State::for_app` makes one outside content, and `background_start`
works on another thread and gives its result on the main one. This waits until the typing stops:

```rust
use kiln::*;

fn search() {
    let query = remember_text_field_state("");
    let hint = remember_state(String::from("Type to search"));
    let typed = query.text();
    launched_effect(&[key_text(&typed).value], move |task| {
        let typed = typed.clone();
        task.delay(300, move |_| hint.set(if typed.is_empty() { "Type to search".into() } else { format!("Searching {typed}") }));
    });
    m3::text_field(query);
    text(hint.get());
}
```

## Layout

[Layout](layout.md) in Rust. Compose's `Box` is `stack()`:

```rust
use kiln::*;

fn person() {
    row().padding(16).gap(12).align_items(Align::Center).content(|| {
        stack().size(40, 40).background_in(argb(0xFF6750A4), Shape::circle());
        column().weight(1).content(|| {
            text("Ada Lovelace");
            text("Online")
        });
    });
}

fn playing() {
    let card = Shape::rounded(16.0);
    stack().center().backdrop_blur_with(20, blurred_edge_treatment_of(&card)).background_in(argb(0x66FFFFFF), card).padding(16)
        .content(|| text("Now playing"));
}
```

### Scrolling and lazy lists

```rust
use kiln::*;

fn lines() {
    column().fill().vertical_scroll(remember_scroll_state()).content(|| {
        for i in 0..50 { key(i, move || text(format!("Line {i}"))); }
    });
}

#[derive(Clone, PartialEq)]
struct Contact { id: i64, name: &'static str }

fn contacts() {
    let contacts = remember_state(vec![Contact { id: 1, name: "Ada" }, Contact { id: 2, name: "Grace" }]);
    lazy_column(move |s| {
        s.sticky_header(|_| text("Contacts"));
        s.items(contacts.with(Vec::len), move |i| contacts.with(|c| c[i as usize].id), move |i| text(contacts.with(|c| c[i as usize].name)));
    }).fill().state(remember_lazy_list_state()).content_padding(16).gap(8);
}

fn cells() {
    lazy_grid(Cells::Adaptive(120.0), |s| s.items(100, |i| i as i64, |i| text(format!("Cell {i}"))));
}

fn pages() {
    horizontal_pager(remember_pager_state(0, || 5), |page| text(format!("Page {page}"))).fill();
}
```

A scrollbar that can be dragged:

```rust
use kiln::*;

fn long_list() {
    let list = remember_lazy_list_state();
    let Some(bar) = list.scrollable().indicator() else { return };
    let scroll_to = move |part: f32| {
        let to = part * (bar.content_size() - bar.viewport_size()) as f32;
        scrollable_state_scroll_raw(list.scrollable(), to - bar.scroll_offset() as f32);
    };
    lazy_column(|s| s.items(1000, |i| i as i64, |i| text(format!("Row {i}")))).state(list)
        .modifier(material3::interactive_scrollbar(Modifier::new().fill(), bar, Orientation::Vertical, scroll_to, scroll_to));
}
```

### Flow layouts and grids

```rust
use kiln::*;

fn tags() {
    flow_row().gap(8).content(|| {
        for tag in ["Vulkan", "C++", "Android", "Material 3"] { key(tag, move || text(tag)); }
    });
}

fn form() {
    grid(|g| {
        g.column(80);     // labels
        g.column_fr(1);   // values take the rest
        g.gap(8);
    }).content(|| {
        text("Name");
        text("Ada Lovelace");
        text("Note").grid_item(2, 1, 1, 2, Alignment::TopStart);   // row 2, across both columns
    });
}
```

### Constraints and motion

The feature `constraint`. Constraints are one set that names the elements, and `layout_id` gives an element
its name:

```rust
use kiln::constraint::{self, *};
use kiln::*;

fn contact() {
    let places = constraint::remember_set(|c| {
        c.constrain("avatar", |i| {
            i.link_with(Edge::Start, "parent", Edge::Start, 16, 0);
            i.center_vertically("parent");
        });
        c.constrain("name", |i| {
            i.link_with(Edge::Start, "avatar", Edge::End, 12, 0);
            i.link_with(Edge::End, "parent", Edge::End, 16, 0);
            i.center_vertically("avatar");
            i.width(Size::new().kind(SizeKind::FillToConstraints));
        });
    }, 0);
    constraint::layout(places).fill_width().content(|| {
        stack().size(48, 48).layout_id("avatar");
        text("Ada Lovelace").layout_id("name");
    });
}

fn note() {
    let places = constraint::remember_json_set("{
        title: { top: ['parent', 'top', 16], start: ['parent', 'start', 16] },
        body: { top: ['title', 'bottom', 8], centerHorizontally: 'parent' }
    }");
    constraint::layout(places).fill().content(|| {
        text("Notes").layout_id("title");
        text("Constraint sets can be swapped at run time.").layout_id("body");
    });
}
```

What `remember_set` is given last are its inputs: the set is made again when they change, and `animation`
moves there:

```rust
use kiln::constraint::{self, *};
use kiln::*;

fn growing() {
    let expanded = remember_state(false);
    let places = constraint::remember_set(move |c| {
        c.constrain("box", move |i| {
            i.width_dp(if expanded.get() { 200 } else { 48 });
            i.height_dp(48);
            i.center_in("parent");
        });
    }, expanded.get());
    constraint::layout(places).animation(tween(300)).fill().content(move || {
        stack().layout_id("box").background(argb(0xFF0000FF)).on_click(move || expanded.set(!expanded.get()));
    });
}
```

A scene moves between two sets, by a progress or a swipe:

```rust
use kiln::constraint::{self, *};
use kiln::*;

fn opening(progress: f32) {
    let scene = constraint::remember_scene("{
        ConstraintSets: {
            start: { box: { width: 64, height: 64, top: ['parent', 'top', 16], start: ['parent', 'start', 16], custom: { background: '#FF0000' } } },
            end: { box: { width: 128, height: 128, bottom: ['parent', 'bottom', 16], end: ['parent', 'end', 16], custom: { background: '#0000FF' } } }
        },
        Transitions: { default: { from: 'start', to: 'end', pathMotionArc: 'startVertical',
            KeyFrames: { KeyAttributes: [{ target: ['box'], frames: [50], rotationZ: [90] }] },
            onSwipe: { anchor: 'box', side: 'end', direction: 'down' } } }
    }");
    constraint::scene_layout(scene, progress).fill().content(|motion| {
        stack().layout_id("box").background(motion.custom_color("box", "background"));
    });
}
```

### Drawing

```rust
use kiln::*;

fn ring() {
    stack().size(100, 100).draw_behind(|d| {
        d.draw_circle(argb(0xFF6750A4), 50.0, 50.0, 40.0, Some(&stroke(4.0)));
    });
}
```

### System bars

```rust
use kiln::*;

fn watching(full: bool) {
    let window = remember_screen();
    launched_effect(&[full as u64], move |_| if full { window.hide_system_bars() } else { window.show_system_bars() });
}
```

## Text

[Text and fonts](text.md) in Rust. `m3::text` takes the theme's style, and `text` has its own:

```rust
use kiln::*;

fn texts() {
    m3::text("Hello, kiln");
    m3::text("Title").font_size(22).font_weight(500);
    text("Plain").font_size(16).color(argb(0xFF1D1B20));
    m3::text("A long sentence that keeps going past the second line and is cut off with an ellipsis.").max_lines(2);
}

fn styled() {
    m3::annotated_text(&TextBuilder::new().text("Mix ")
        .styled(TextStyle::new().bold(), |b| b.text("bold"))
        .text(" and ")
        .styled(TextStyle::new().text_background(argb(0x55E8618C)), |b| b.text("marked"))
        .text(" text.").build());
}

fn links() {
    let taps = remember_state(0);
    let look = TextStyle::new().color(m3::colors().primary).decoration(TextDecoration::Underline);
    let count = look.clone();
    m3::annotated_text(&TextBuilder::new()
        .styled(look, |b| b.link("Read the docs", "https://developer.android.com"))
        .text(" or ")
        .clickable("count", move |_| taps.set(taps.get() + 1), |b| b.styled(count, |b| b.text("count a tap"))).build());
    m3::text(format!("{} taps", taps.get()));
}

fn fonts() {
    m3::text("Serif").font_family(font_family_serif());
    let lobster = font_family_of([font_google_with("Lobster Two", 700, FontStyle::Normal, true, FontProvider::new()).into()]);
    m3::text("Downloaded").bold().font_family(lobster);
}

fn selectable() {
    selection_container().content(|| {
        column().content(|| {
            m3::text("These two lines");
            m3::text("are selected together.");
            disable_selection().content(|| m3::text("This one is not."));
        });
    });
}
```

A background with round corners that follows the text over its line breaks:

```rust
use kiln::*;

fn highlighted() {
    let plain = |says| TextBuilder::new().text(says).build();
    let marked = annotated_string_highlighted(&plain("a highlight across a line break"),
        TextHighlight::new().color(argb(0x55E8618C)).corner_radius(6).spread_left(3).spread_right(3));
    let pill = annotated_string_highlighted(&plain("pill"),
        TextHighlight::new().corner_radius(12).border_width(1).border_color(argb(0xFF6750A4)));
    m3::annotated_text(&TextBuilder::new().append(&marked).text(" and a ").append(&pill).build());
}
```

## Animation

[Animation](animation.md) in Rust:

```rust
use kiln::*;

fn blob() {
    let open = remember_state(false);
    let corner = animate_dp(if open.get() { 28.0 } else { 12.0 });
    let color = animate_color(argb(if open.get() { 0xFF6750A4 } else { 0xFFE8DEF8 }));
    stack().size(120, 120).background_in(color, Shape::rounded(corner)).on_click(move || open.set(!open.get()));
}

fn fading(visible: bool) {
    let alpha = animate_float_with(if visible { 1.0 } else { 0.0 }, tween(300));
    text("Here").alpha(alpha);
}

fn more() {
    let open = remember_state(false);
    column().on_click(move || open.set(!open.get())).content(move || {
        text("Tap to open");
        animated_visibility(open.get()).content(|| text("More text appears here."));
    });
}

fn switching() {
    let count = remember_state(0);
    animated_content(count.get()).content(|k| text(key_to_i64(k))).on_click(move || count.set(count.get() + 1));
}

fn widening() {
    let wide = remember_state(false);
    lookahead_layout().content(move |area| {
        stack().animate_bounds_in_lookahead(area).size(if wide.get() { 200 } else { 100 }, 48).on_click(move || wide.set(!wide.get()));
    });
}
```

A value that is read while drawing moves without running its content again:

```rust
use kiln::*;

fn appearing(visible: bool) {
    let opacity = remember_float_animatable(0);
    launched_effect(&[visible as u64], move |_| opacity.animate_to(if visible { 1 } else { 0 }));
    stack().size(40, 40).graphics_layer_scoped(move |layer| layer.alpha = opacity.value());
}
```

Several values that move together, one that never stops, and one moved by hand:

```rust
use kiln::*;

fn heart(selected: bool) {
    let transition = remember_transition(selected as i64);
    let scale = transition_float(transition, |on| if on == 1 { 1.2 } else { 1.0 });
    text("♥").scale(scale);
}

fn waiting() {
    let pulse = remember_infinite_transition();
    text("Loading").alpha(pulse.float(0.3, 1, anim_repeated_with(0, tween(800), true, 0)));
}

fn reset() {
    let offset = remember_float_animatable(80);
    text("Drag").offset(offset.value(), 0);
    m3::button().label("Reset").on_click(move || offset.animate_to(0));
}
```

### Shared elements

```rust
use kiln::*;

fn title() {
    let open = remember_state(false);
    shared_transition_area().content(move |area| {
        animated_content(open.get()).content(move |k| {
            let detail = key_to_i64(k) == 1;
            text("Title").font_size(if detail { 32 } else { 16 }).shared_element(area, "title").on_click(move || open.set(!open.get()));
        });
    });
}
```

### Particles

A particle has a speed, and four numbers of your own, `custom1` to `custom4`:

```rust
use kiln::*;

fn celebrate() {
    let confetti = remember_particles(300);
    let measurer = remember_text_measurer();
    let atlas = remember_texture_atlas(move |sprites| {
        sprites.add_sprite((12, 12), |d| {
            let half = d.size().0 / 2.0;
            d.draw_circle(argb(0xFFFFFFFF), half, half, half, None)
        });
        sprites.add_text(measurer, "🎉", TextStyle::new(), (16, 16));
    });
    stack().fill().center().particles(confetti, atlas, ParticleRules::new().on_update(|at, p| {
        p.center_x += p.velocity_x * at.delta_seconds;
        p.center_y += p.velocity_y * at.delta_seconds;
        p.alpha -= at.delta_seconds;
        p.alpha > 0.0   // false: it is gone
    })).content(move || {
        m3::button().label("Celebrate").on_click(move || {
            confetti.spawn(40, |at, p| {
                (p.center_x, p.center_y) = (at.container_size.width / 2.0, at.container_size.height / 2.0);
                (p.width, p.height) = (32.0, 32.0);
                p.sprite_index = at.spawn_index % 2;
                (p.velocity_x, p.velocity_y) = ((at.spawn_index * 20 - 400) as f32, -500.0);
            });
        });
    });
}
```

`lookahead_debugging` draws where elements are on the way to:

```rust
use kiln::*;

fn looked_into(screen: impl FnMut() + 'static) {
    lookahead_debugging().config(LookaheadDebugConfig::new().show_key_labels(true)).content(screen);
}
```

## Interaction

[Touch, keys and accessibility](interactivity.md) in Rust:

```rust
use kiln::*;

fn like() {
    let liked = remember_state(false);
    stack().center().padding(12).on_click(move || liked.set(!liked.get())).content(move || text(if liked.get() { "Liked" } else { "Like" }));
}

fn picture() {
    stack().size(200, 200).detect_taps(TapGestures::new()
        .on_double_tap(|at| log!(Info, "Picture", "zoom in at {} {}", at.x, at.y))
        .on_long_press(|_| log!(Info, "Picture", "show a menu")));
}

fn map() {
    let (scale, rotation) = (remember_state(1.0f32), remember_state(0.0f32));
    let (x, y) = (remember_state(0.0f32), remember_state(0.0f32));
    let state = remember_transformable_state(move |by| {
        scale.set(scale.get() * by.zoom);
        rotation.set(rotation.get() + by.rotation);
        x.set(x.get() + by.pan.x);
        y.set(y.get() + by.pan.y);
    });
    stack().fill().graphics_layer(GraphicsLayerParams::new().scale_x(scale.get()).scale_y(scale.get()).rotation_z(rotation.get())
        .translation_x(x.get()).translation_y(y.get())).transformable(state);
}
```

### Focus and text fields

```rust
use kiln::*;

fn name_form() {
    let name = remember_text_field_state("");
    let focus = remember_focus_requester();
    launched_effect(&[0], move |_| { focus.request(); });
    column().padding(16).content(move || {
        m3::outlined_text_field(name).label(|_| m3::text("Name")).line_limits(text_field_line_limits_single_line()).focus_requester(focus)
            .keyboard_options(KeyboardOptions::new().ime_action(ImeAction::Done));
        m3::text(format!("Hello, {}", name.text()));
    });
}

fn save(busy: bool) {
    m3::button().label("Save").enable_user_interaction(!busy).on_click(|| {});
}
```

### Accessibility

`describe` is what a screen reader says, and `semantics` has the rest:

```rust
use kiln::*;

fn avatar() {
    stack().size(48, 48).semantics(SemanticsProperties::new().content_description("Profile picture").role(Role::Image));
}
```

## Navigation

[Navigation](navigation.md) in Rust, with the feature `navigation`. A graph of routes:

```rust
use kiln::nav::{self, *};
use kiln::*;

fn app() {
    let nav = nav::remember_controller();
    on_new_intent(move |intent| if let Some(link) = intent.data() { nav.handle_deep_link(link); });
    nav::host(nav, "home", move |screens| {
        screens.composable("home", move |_| m3::button().label("Open item 42").on_click(move || nav.navigate("item/42")));
        screens.composable_with("item/{id}", |entry| text(format!("Item {}", entry.i64("id"))), DestinationOptions::new()
            .arguments([Argument::new().name("id").type_(nav::Type::I64)])
            .deep_links(&["https://example.com/items/{id}"]));
    });
}
```

A back stack that is yours, which is Navigation 3, comes with `kiln::adaptive`. A key is a text, so an enum
of your screens says how it is written:

```rust
use kiln::adaptive::*;
use kiln::*;

enum Route { Home, Detail(i64) }
impl Route {
    fn key(&self) -> String {
        match self { Route::Home => "home".into(), Route::Detail(id) => format!("detail/{id}") }
    }
    fn of(key: &str) -> Route {
        key.strip_prefix("detail/").and_then(|id| id.parse().ok()).map_or(Route::Home, Route::Detail)
    }
}

fn app() {
    let stack = remember_back_stack(&[&Route::Home.key()]);
    display(stack, move |screen| match Route::of(&screen.key()) {
        Route::Home => screen.content(move || m3::button().label("Open item 7").on_click(move || stack.push(Route::Detail(7).key()))),
        Route::Detail(id) => {
            // While the back gesture is under way.
            screen.gesture_transition(fade_in(), slide_out_horizontally_with(|width| width, tween(300)));
            screen.content(move || text(format!("Item {id}")));
        }
    });
}
```

## Material 3

[Material 3](material3.md) in Rust. The wallpaper's colours where there are any, and the app's own elsewhere:

```rust
use kiln::*;

#[no_mangle]
pub extern "C" fn kiln_main(app: *mut sys::kiln_app) {
    set_content(app, || app_theme(|| { m3::text("Hello"); }));
}

fn app_theme(content: impl FnMut() + 'static) {
    let dark = system_is_in_dark_theme();
    let wallpaper = if dark { material3::dynamic_dark_color_scheme() } else { material3::dynamic_light_color_scheme() };
    let colors = wallpaper.unwrap_or_else(|| if dark { material3::dark_color_scheme() } else { material3::light_color_scheme() });
    m3::theme().colors(colors).content(content);
}
```

What the theme has where an element is comes from `m3::colors()`, `m3::typography()` and `m3::shapes()`:

```rust
use kiln::*;

fn title(name: &str) {
    stack().background_in(m3::colors().primary_container, m3::shapes().large).padding(16)
        .content({ let name = name.to_string(); move || m3::text(&name).style(m3::typography().headline_medium).color(m3::colors().primary) });
}
```

A colour out of a picture:

```rust
use kiln::*;

fn header(cover: &ImageBitmap) {
    let color = remember_state(argb(0xFF6750A4));
    on_image_colors(cover, ImageColorsOptions::new(), move |found| {
        let vibrant = found.find(ImageTone::Vibrant);
        if vibrant >= 0 { color.set(found.at(vibrant)); }
    });
    spacer().fill_width().height(120).background(color.get());
}
```

Buttons, icons and pictures:

```rust
use kiln::*;

fn form(is_valid: bool, submit: impl FnMut() + 'static, add: impl FnMut() + 'static) {
    m3::button().label("Submit").enabled(is_valid).on_click(submit);
    m3::icon_button().icon(icons::ADD).describe("Add").on_click(add);
    m3::icon(icons::FAVORITE_FILLED).tint(argb(0xFFD02020)).size(32, 32);
}

fn beach() {
    let photo: &mut Option<ImageBitmap> = remember(|| ImageBitmap::from_asset("photos/beach.jpg"));
    if let Some(photo) = photo {
        image(&*photo).describe("A beach at sunset").scale_to(ContentScale::Crop).fill_width();
    }
}

fn profile(url: &str) {
    async_image(url).describe("Profile picture").placeholder(argb(0xFFE0E0E0)).error(argb(0xFFB3261E))
        .scale_to(ContentScale::Crop).size(48, 48).round();
}
```

## Resources

[Resources](resources.md) in Rust. A resource is found by its name when the app runs, so a name that is not
there gives `None`:

```rust
use kiln::*;

fn header(chapters: i32, megabytes: f64) {
    m3::text(string_resource("app_name", &[]).unwrap_or_default());
    m3::text(plural_string_resource("chapters", chapters, &[chapters.into()]).unwrap_or_default());
    m3::text(string_resource("size", &[megabytes.into()]).unwrap_or_default());
}

fn choose() {
    application_set_locales("de-DE");                      // "": the system's
    application_set_night_mode(NightMode::Yes);            // NightMode::FollowSystem
}
```

## Files, data and network

[Files, data and network](data.md) in Rust. Settings are read in content as states are:

```rust
use kiln::*;

fn dark_theme() {
    let settings = settings_open("settings");
    m3::switch(settings.bool("dark_theme")).on_checked_change(move |on| settings.set_bool("dark_theme", on));
    m3::button().label("Larger").on_click(move || settings.edit(|all| {
        let size = all.i64_with("font_size", 14);
        all.set_i64("font_size", size + 2);
    }));
}

fn signed_in(token: &str) { secure_store_open("session").set_text("token", token); }
fn token() -> Option<String> { secure_store_open("session").text("token") }
```

`edit` changes several at once, and nobody else's change comes in between. A value of your own type is a text
or bytes there, with `set_bytes` and what serde or the like makes of it.

SQLite, with the feature `database`:

```rust
use kiln::db::{self, *};
use kiln::*;

fn open_notes() -> Database {
    Database::open(db::Options::new().name("notes.db").version(2)
        .on_create(|c| c.execute("CREATE TABLE note (id INTEGER PRIMARY KEY, title TEXT NOT NULL, done INTEGER NOT NULL DEFAULT 0)", &[]))
        .migration(1, 2, |c| c.execute("ALTER TABLE note ADD COLUMN done INTEGER NOT NULL DEFAULT 0", &[])))
}

fn add_note(db: &Database, title: String) {
    db.write(move |c| c.execute("INSERT INTO note (title) VALUES (?)", &[&title]), |done| {
        if let Err(e) = done { log!(Error, "Notes", "{e}"); }
    });
}

fn titles(db: &Database) {
    let titles = db::remember_query(db, &["note"], |c| c.query("SELECT title FROM note ORDER BY id", &[], |row| row.get::<String>(0)));
    if let Some(titles) = titles.get() {
        for title in titles.iter() { text(title); }
    }
}
```

Pages, with the feature `paging`. A letter goes above the first note that has it:

```rust
use kiln::paging::{self, Load};
use kiln::*;

struct Note { id: i64, title: String }

fn notes() {
    let notes = paging::remember_items(paging::Config::new().page_size(30), |load: Load<Note>| {
        let from: i64 = load.key().map_or(0, |k| k.parse().unwrap());
        let to = (from + load.size() as i64).min(500);
        // Read them here, on any thread: a database's, an HTTP call's.
        let page: Vec<_> = (from..to).map(|id| Note { id, title: format!("Note {id}") }).collect();
        let next = (to < 500).then(|| to.to_string());
        load.finish(page, None, next.as_deref());
    });
    lazy_column(move |list| list.items(notes.count(), |i| i as i64, move |i| {
        let Some(note) = notes.get(i) else { m3::text("..."); return };
        let letter = note.title.chars().next();
        let before = (i > 0).then(|| notes.peek(i - 1)).flatten().and_then(|n| n.title.chars().next());
        column().content(move || {
            if letter != before { m3::text(letter.unwrap_or(' ')).bold(); }
            m3::text(&note.title);
        });
    }));
}
```

[Paging in the C API page](c-api.md#paging) has a list that is stored and comes from the network.

The web. An answer arrives on the main thread, where it can set states:

```rust
use kiln::*;

fn load_notes(shown: State<String>) {
    http_start(HttpRequest::new().url("https://example.com/notes.json"), move |answer| {
        shown.set(match answer.status() {
            200..=299 => answer.body(),
            0 => format!("no answer: {}", answer.error()),   // no connection, a timeout ...
            other => format!("the server says {other}"),     // 404 ...
        });
    });
}

fn save_note(json: &str, token: &str, saved: State<bool>) {
    let headers = [
        HttpField::new().name("Content-Type").value("application/json"),
        HttpField::new().name("Authorization").value(format!("Bearer {token}")),
    ];
    http_start(HttpRequest::new().url("https://example.com/notes").method("POST").headers(headers).body(json),
        move |answer| saved.set(answer.is_ok()));
}

fn fetch_cover(file: &str, progress: State<f32>) {
    http_start_with(HttpRequest::new().url("https://example.com/cover.jpg").file(file), |_| {},
        move |received: i64, total: i64| if total > 0 { progress.set(received as f32 / total as f32) });
}
```

`http_stop` with the number that `http_start` gives ends a request.

## Glass

[Glass](glass.md) in Rust, with the feature `glass`:

```rust
use kiln::glass::{self, Corners, Look, Style};
use kiln::*;

fn more(delete: impl FnMut() + Clone + 'static) {
    let open = remember_state(false);
    glass::menu(open.get(), move || { glass::button().label("More").on_click(move || open.set(true)); })
        .on_dismiss(move || open.set(false))
        .content(move || {
            glass::menu_item("Share").on_click(|| {});
            glass::menu_item("Delete").destructive().on_click(delete.clone());
        });
}

fn pieces() {
    let mut look = Look::clear();
    look.edge = 20.0;    // how wide the rounded edge is
    look.bend = 0.25;    // how far it bends what is behind it
    look.blur = 1.0;
    glass::theme(look).content(|| { glass::button().label("In this look"); });
    stack().size(80, 80).glass(Style::new().look(look), Corners::Pill);
}

fn playing() {
    let ink = glass::remember_ink(Style::new());   // the colour that reads on what is behind it
    stack().center().size(200, 56).glass_with_ink(Style::new(), Corners::Pill, ink)
        .content(move || text("Now playing").font_size(16).color(ink.get()));
}
```

## Tests and logging

`kiln test` runs `cargo test`, and [the feature `test`](c-api.md#tests) shows a screen and looks at it:

<!-- prelude: fn counter() {} -->
```rust
use kiln::test::run;
use kiln::*;

#[test]
fn counts_presses() {
    run(|t| {
        t.show(|| { m3::theme().content(counter); });
        t.text("Pressed 0 times").assert_exists();
        t.text("Add").click();
        t.text("Pressed 1 times").assert_exists();
        t.tag("name").type_text("Ada");
        assert!(t.text("Row 40").scroll_to().is_shown());
    });
}
```

`log!` writes to the system's log, and does not make the text when nobody reads it:

```rust
use kiln::*;

fn loaded(count: i32, ms: f64) {
    log!(Info, "Notes", "loaded {count} notes in {ms:.1} ms");
    log!(Debug, "Notes", "first id {}", 42);   // kept only for an enabled tag
}
```

## Android

[Android](android.md) in Rust. [Maven libraries and Kotlin](libraries.md) have a page of their own.

```rust
use kiln::*;

fn feed(loaded: State<bool>) {
    report_drawn_when(move || loaded.get());   // Android's measure of how long the app took to start
}

fn shortcuts_and_chats(user: &str, name: &str) {
    shortcut_set_all([
        Shortcut::new().id("new").short_label("New note").data("notes://new").icon("ic_add"),
        Shortcut::new().id("search").short_label("Search").data("notes://search").rank(1),
    ]);
    shortcut_push(Shortcut::new().id(format!("chat-{user}")).short_label(name).data(format!("chat://{user}"))
        .categories(&["com.example.chat.SHARE_TARGET"]).persons([Person::new().name(name).key(user)]).is_conversation(true));
}
```

### Notifications

```rust
use kiln::*;

fn notify_synced(count: i32) {
    notification_channel_create(NotificationChannel::new().id("sync").name("Sync").importance(2));   // low: no sound
    notification_show(Notification::new().id(1).channel_id("sync").title("Notes synced").text(format!("{count} notes are up to date"))
        .data("notes://list").actions([NotificationAction::new().title("Show").data("notes://list?recent")]));
}

// Runs in the background, also when the app is not open.
kiln::on_load!(|| notification_register_handler("reply", |answer| {
    let said = answer.reply().unwrap_or_default();
    notification_show(Notification::new().id(answer.id()).tag(answer.tag()).channel_id("chats").title("Ada").text("Sent")
        .remote_input_history(&[&said]));
}));

fn notify_chat() {
    notification_show(Notification::new().id(1).tag("chat").channel_id("chats").title("Ada").text("Lunch?")
        .actions([NotificationAction::new().title("Reply").data("chat/42").handler("reply")
            .reply(RemoteInput::new().label("Message").choices(&["Yes", "No"])).semantic_action(SemanticAction::Reply)]));
}

fn notify_message(user: &str, name: &str, says: &str, at_ms: i64) {
    let sender = || Person::new().name(name).key(user);
    let shortcut = format!("chat-{user}");
    notification_show(Notification::new().id(10).channel_id("chats").title(name).text(says).shortcut_id(&shortcut)
        .category("msg").people([sender()])
        .bubble(BubbleMetadata::new().shortcut_id(&shortcut).desired_height_dp(600))
        .messaging(MessagingStyle::new().user(Person::new().name("You"))
            .messages([NotificationMessage::new().text(says).timestamp_ms(at_ms).person(sender())])));
}
```

### Background work and alarms

```rust
use kiln::*;

kiln::on_load!(|| {
    work_register("sync", |run| {
        let url = run.input().text("url").unwrap_or_default();
        // The work goes on until `finish`, here when the answer has come.
        http_start(HttpRequest::new().url(url), move |answer| run.finish(if answer.is_ok() { ResultKind::Success } else { ResultKind::Retry }));
    });
    alarm_register_handler("reminder", |_, says, _| {
        notification_show(Notification::new().id(7).channel_id("reminders").title("Reminder").text(says));
    });
});

fn schedule_sync(url: &str) {
    let work = Work::new().worker("sync").input([Extra::new().name("url").text(url)]).network(NetworkType::Connected).repeat_interval_ms(60 * 60 * 1000);
    work_start_with(work, "sync-notes", ExistingWorkPolicy::Keep);
}

fn unpack() {
    let download = |part: &str| Work::new().worker("download").input([Extra::new().name("part").text(part)]);
    work_begin_chain([download("1"), download("2")]).then([Work::new().worker("unzip")]).enqueue();
}

fn remind_at(at_ms: i64, says: &str) {
    alarm_schedule("reminder", at_ms, AlarmKind::ExactWhileIdle, says);
}
```

### Home-screen widgets

```rust
use kiln::widget::*;

// As the library loads: the system starts the app without an activity to draw a widget.
kiln::on_load!(|| {
    register_with("counter", || {
        column().fill_width(true).fill_height(true).padding(12).background(Role::WidgetBackground).content(|| {
            text(format!("{} taps", state_i64("taps").unwrap_or(0))).color(Role::OnSurface).font_size(18).font_weight(FontWeight::Bold);
            button("Tap").tap(Tap::new().action("tap"));
            if width() > 200.0 { button("Open").tap(Tap::new().link("app://counter")); }
        });
    }, Definition::new().sizes(Sizes::Exact));
    register_action("tap", |run| run.change_state(|stored| stored.set_i64("taps", stored.i64("taps") + 1)));
});
```

`widgets = ["counter"]` in `kiln.toml` names it; [Android](android.md#home-screen-widgets) has the rest.

### Device features

```rust
use kiln::*;

fn unlock(unlocked: State<bool>) {
    let authenticator = remember_authenticator(AuthenticationEvents::new().on_success(move |_| unlocked.set(true)));
    m3::button().label("Unlock").on_click(move || {
        vibration_start_predefined(0);
        authenticator.authenticate(BiometricPrompt::new().title("Unlock your notes").negative_button_text("Cancel"));
    });
}

thread_local!(static POP: i32 = sound_load("asset:///pop.ogg"));   // short sounds, loaded once

fn popped(row: i32) { sound_start_with(POP.with(|p| *p), 0.8, 1.0 + row as f32 * 0.05); }

fn place() {
    let place = remember_state(String::new());
    on_position(move |here| place.set(format!("{}, {}", here.latitude(), here.longitude())));
    text(place.get());
}

fn tilt() {
    let tilt = remember_state(0.0f32);
    disposable_effect(&[0], move || {
        let sensor = sensor_start(SensorType::Accelerometer, 60_000, move |reading| tilt.set(reading.values()[0]));
        move || sensor_stop(sensor)
    });
    text(format!("{:.1}", tilt.get()));
}

fn sign_in(user: String, password: String) {
    let credentials = remember_credential_manager();
    m3::button().label("Sign in").on_click(move || credentials.request_with(CredentialsWanted::new().password(true)
        .passkey_json(r#"{"challenge":"...","rpId":"example.com"}"#), |answer| {
        if let (Some(user), Some(_password)) = (answer.user_id(), answer.password()) {
            log!(Info, "Sign-in", "as {user}");
        } else if let Some(json) = answer.passkey_json() {
            log!(Info, "Sign-in", "{} bytes for the server", json.len());
        } else if !answer.is_ok() {
            log!(Info, "Sign-in", "show the form: {}", answer.error_type());
        }
    }));
    m3::button().label("Save password").on_click(move || credentials.save_password(&user, &password));
}

fn search_by_voice(query: State<String>) {
    let voice = remember_text_to_speech();
    let recognizer = remember_speech_recognizer(SpeechRecognizerEvents::new()
        .on_partial_result(move |heard| query.set(heard.candidates().concat()))
        .on_result(move |heard| if let Some(best) = heard.candidates().first() { query.set(best.clone()) }));
    let ask = remember_permission_launcher(move |answer| {
        if answer.has("android.permission.RECORD_AUDIO") { recognizer.start_with(SpeechRecognizerOptions::new().language("en-US")); }
    });
    m3::button().label("Speak").on_click(move || { ask.ask(&["android.permission.RECORD_AUDIO"]); });
    m3::button().label("Read aloud").on_click(move || { voice.speak_with(query.get(), SpeechOptions::new().flush(true)); });
}
```

### Other apps and files

```rust
use kiln::*;

fn open_document() {
    let picked = remember_saveable(String::from("none"));
    let picker = remember_picker(move |files| picked.set(if files.count() > 0 { files.at(0) } else { "cancelled".into() }));
    m3::button().label("Open a document").on_click(move || { picker.open_document(&["*/*"]); });
    m3::text(picked.get());
}

fn share_note(title: &str, link: &str) {
    share_with(ShareContent::new().text(link).subject(title), Some("Share the note"));
}

fn share_export() {
    let file = format!("{}/exports/notes.pdf", cache_dir());
    if let Some(uri) = file_uri(&file, Some("Notes.pdf")) { share(ShareContent::new().streams(&[&uri]).mime_type("application/pdf")); }
}

fn describe(uri: &str) -> String {
    let bytes = read_content(uri).map_or(0, |b| b.len());
    format!("{}: {bytes} bytes", content_display_name(uri).unwrap_or("?".into()))
}

fn save_note(folder_uri: &str, says: &str) {
    let Some(folder) = document_folder_at(folder_uri).filter(|f| f.can_write()) else { return };
    if let Some(file) = folder.find("note.txt").or_else(|| folder.create_file("text/plain", "note")) {
        write_content(&file.uri(), says.as_bytes(), "w");
    }
}
```

### Playing media

```rust
use kiln::*;

fn clip() {
    let player = remember_player();
    launched_effect(&[0], move |_| {
        player.set_uri("asset:///intro.mp4");
        player.play();
    });
    let now = player.status();
    video_surface(player).fill_width();
    text(format!("{} s{}", now.position_ms / 1000, if now.state == PlaybackState::Ended { ", done" } else { "" }));
}

fn episodes(player: *mut sys::kiln_player) {
    player.set_items([
        MediaItem::new().uri("asset:///intro.mp4").metadata(MediaMetadata::new().title("Intro")),
        MediaItem::new().uri("https://example.com/episode.mp4").clip(MediaItemClippingConfiguration::new().start_position_ms(30_000)),
    ]);
    player.set_repeat_mode(RepeatMode::All);
    player.prepare();   // `set_uri` does this itself
    player.play();
}

fn film(player: *mut sys::kiln_player) {
    let subtitles = |file: &str, kind: &str, language: &str| MediaItemSubtitleConfiguration::new().uri(file).mime_type(kind).language(language);
    launched_effect(&[0], move |_| {   // once, not each time the content runs
        player.set_items([MediaItem::new().uri("asset:///film.mp4").subtitles([
            subtitles("asset:///film.en.vtt", "text/vtt", "en").selection_flags(1),   // shown unless another is chosen
            subtitles("asset:///film.de.srt", "application/x-subrip", "de"),
        ])]);
        player.prepare();
        player.play();
    });
    video_surface(player).fill_width().subtitles(SubtitleViewOptions::new().output(SubtitleOutput::Web));
}

fn live(player: *mut sys::kiln_player) {
    player.set_items([MediaItem::new().uri("https://example.com/live/master.m3u8")
        .live(MediaItemLiveConfiguration::new().target_offset_ms(8_000))]);   // stay 8 s behind the live edge
    player.set_track_selection(TrackSelectionParameters::new().max_video_width(1279).max_video_height(719));
    player.prepare();
    player.play();
}
```

Music that goes on without the app's screen, with its controls in the notification:

```rust
use kiln::*;

thread_local!(static MUSIC: (*mut sys::kiln_player, *mut sys::kiln_media_session) = {
    let player = player_open();
    (player, media_session_open_with(player, MediaSessionOptions::new().on_skip_to_next(|| log!(Info, "Music", "next"))))
});

fn start_playing(liked: bool) {
    let (player, session) = MUSIC.with(|m| *m);
    player.set_audio_attributes_with(AudioAttributes::new().usage(AudioUsage::Media).content_type(AudioContentType::Music), true);
    player.set_pauses_when_noisy(true);
    session.set_details(MediaMetadata::new().title("Song").artist("Band").artwork_uri("asset:///cover.jpg"));
    session.set_buttons([
        CommandButton::new().icon(if liked { CommandButtonIcon::HeartFilled } else { CommandButtonIcon::HeartUnfilled })
            .display_name("Like").custom_action("like").slots([CommandButtonSlot::Overflow]),
        CommandButton::new().icon(CommandButtonIcon::ShuffleOff).display_name("Shuffle")
            .player_command(PlayerCommand::SetShuffleMode).slots([CommandButtonSlot::Overflow]),
    ]);
    player.set_uri("asset:///song.mp3");
    player.play();
}

// Needs `activity-attributes = 'android:supportsPictureInPicture="true"'` under [android] in kiln.toml.
fn player_screen() {
    if picture_in_picture_is_active() { m3::text("Playing"); return; }   // the video alone, without controls
    m3::button().label("Picture-in-picture").on_click(|| { picture_in_picture_enter_with(PictureInPictureParams::new().aspect_width(16).aspect_height(9)); });
}
```

### Camera

```rust
use kiln::*;

fn photo(said: State<String>) {
    let Some(back) = camera_find(LensFacing::Back) else { return };
    let stamp = remember_camera_overlay(CameraOverlayTargets::new().preview(true).video(true), |frame| {
        frame.draw_over(|d| d.draw_rect(argb(0xFFFF0000), 20.0, 20.0, 200.0, 60.0, None));
        true   // false drops the frame
    });
    let camera = remember_camera_with(back.id(), CameraOptions::new().images(ImageCaptureOptions::new()).overlays(&[stamp]), ());
    camera_viewfinder(camera).fill_width();   // tap to focus, pinch to zoom
    m3::button().label("Take a photo").on_click(move || {
        camera.set_zoom_ratio(2);
        camera.take_image_with(TakeImageOptions::new().place(ImagePlace::new().file(format!("{}/photo.jpg", cache_dir()))),
            TakeImageEvents::new().on_done(move |image| said.set(if image.is_ok() { image.saved_uri() } else { image.message() })));
    });
}
```

### Surfaces and Views

```rust
use kiln::*;
use std::ffi::c_void;

fn drawing() {
    external_surface().fill().is_opaque(true)
        .on_created(|window: *mut c_void, width, height| log!(Info, "Game", "draw into {window:?}, {width} x {height}"))   // an ANativeWindow*
        .on_destroyed(|_| log!(Info, "Game", "stop drawing"));
}

fn an_ad() {
    external_surface().fill_width().height(200).z_order(AndroidExternalSurfaceZOrder::OnTop).on_child_host(|host| {
        // Your JNI code: a SurfaceControlViewHost made with these.
        let (_env, _context, _display) = (host.env(), host.context(), host.display());
    });
}

fn page() {
    android_view_class("android.webkit.WebView").fill_width().height(300)
        .update(|_env: *mut c_void, _view: *mut c_void| { /* JNI on the View: load a page, apply settings */ });
}
```
