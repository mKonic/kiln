# Glass

Controls that float over the content as pieces of glass: what is behind them shows through and
bends at their rounded edges, light runs along the rim, and a button can turn into its
menu as one drop does into another. It is a library of its own, so an app that does not use it
does not carry it:

```cmake
kiln_add_app(notes SOURCES main.cpp LIBS kiln_glass)
```

Glass is for what sits above the content, such as bars, buttons and menus. The content itself
is better without it.

In Rust: [Glass](rust.md#glass).

## Ready-made parts

`kiln/glass/Parts.h`:

| Part | What it is |
|---|---|
| `GlassButton`, `GlassButtonGroup` | A button; several on one piece of glass |
| `GlassToolbar` | A row of them over the top or bottom of a screen |
| `GlassTabBar` | Tabs, with a mark that lifts into a drop while it moves and can be dragged |
| `GlassSwitch`, `GlassSlider` | Their thumbs turn into a drop while held |
| `GlassMenu`, `GlassMenuItem` | A menu that its button turns into |
| `GlassSheet` | A panel from the bottom, dragged down to dismiss |

<!-- prelude: void Share(); void Delete(); -->
```cpp
auto& open = RememberState(false);
GlassMenu(open.Get(), [&open] { open.Set(false); },
          [&open] { GlassButton([&open] { open.Set(true); }, [] { GlassText("More"); }); },
          [] {
              GlassMenuItem("Share", [] { Share(); });
              GlassMenuItem("Delete", [] { Delete(); }, {}, true);
          });
```

## Layered materials

`GlassLook::Of(GlassMaterial::Small)` (`Medium`, `Large`, `Clear`) is glass as system interfaces
layer it, for controls, menus and sheets, light or dark. It merges and lights up like any other.
On Atrium OS it is the default.

## From C, kiln++ and Rust

| Language | Where | Turned on with |
|---|---|---|
| C | `kiln/kiln_glass.h`, `kiln_glass_button(...)` | `LIBS kiln_glass` |
| kiln++ | `kiln/kiln_glass.hpp`, `kpp::glass::button(...)` | `LIBS kiln_glass` |
| Rust | `kiln::glass::button(...)` | `features = ["glass"]` in Cargo.toml |

```cpp
#include <kiln/kiln_glass.hpp>

void remove_note();

void more_menu() {
    namespace glass = kpp::glass;
    auto open = kpp::remember_state<bool>(false);
    glass::menu(open.get(), [=] { glass::button().label("More").on_click([=] { open.set(true); }); })
        .on_dismiss([=] { open.set(false); })
        .content([] { glass::menu_item("Delete").destructive().on_click(remove_note); });

    auto look = glass::Look::clear();
    look.edge = 20;
    kpp::stack().size(80).glass({ .look = look }, glass::Corners::pill());
}
```

```rust
use kiln::glass::{Corners, Look, Style};
use kiln::*;

fn remove_note() {}

fn more_menu() {
    let open = remember_state(false);
    glass::menu(open.get(), move || glass::button().label("More").on_click(move || open.set(true)))
        .on_dismiss(move || open.set(false))
        .content(|| glass::menu_item("Delete").destructive().on_click(remove_note));

    let mut look = Look::clear();
    look.edge = 20.0;
    stack().size(80, 80).glass(Style::new().look(look), Corners::Pill);
}
```

## The look

A `GlassLook` is a set of numbers. Start from one and change what you like:

<!-- prelude: void App(); -->
```cpp
GlassLook look = GlassLook::Clear();
look.edge = 20_dp;     // how wide the rounded edge is
look.bend = 0.25f;     // how far it bends what is behind it
look.blur = 1_dp;

GlassTheme(look, std::nullopt, 0, [] { App(); });               // everything in App
Box(Glass(SizeMod(Modifier{}, 80_dp, 80_dp), GlassStyle{}.Look(look)));   // one piece
```

| Look | For |
|---|---|
| `Clear()` | The default: what is behind stays readable, only its edge bends |
| `Drop()` | Small things without text: the rim curls like a thick drop's |
| `Soft()` | Clear, blurred a little |
| `Frosted(dark)` | Text over anything: black, or white when dark, keeps a contrast of 4.5 to 1 |

With `bend` past a third, the image folds over at the rim and text there turns unreadable.

Menus and sheets are frosted and tab bars a little blurred, as they hold words over other
words. `LocalGlassPanelLook` and `LocalGlassBarLook` change that.

The last number of `GlassTheme` is the strength, meant as a setting for the app's users: 0 is
the look as it is, 0.5 frosted and 1 not see-through at all. When the system's high-contrast
text is on, glass is always solid.

## Your own pieces

`Glass(m, style, shape)` puts glass behind an element. `GlassStyle` also has `Tint(color)`,
`Interactive()` (it grows, leans and lights up under the finger) and `None()`, which a piece
fades to and from.

* **Groups.** `GlassGroup(m, spacing)` draws all glass inside it together. The pieces share
  one image of what is behind them, which is faster, and those closer than `spacing` merge.
  That is for pieces that move into or out of each other: leave it out for buttons side by side.
* **Text colour.** `RememberGlassInk()` is black or white, whichever reads over what is behind
  the piece at the moment. Pass it to `Glass` and draw the content in `ink->Get()`. The parts
  do this themselves.

```cpp
const auto ink = RememberGlassInk();
Box(Glass(SizeMod(Modifier{}, 200_dp, 56_dp), {}, CornerShape::Pill(), nullptr, ink), Alignment::Center(), false,
    [ink] { BasicText("Now playing", {}, { 16, ink->Get() }); });
```

Glass sees what was drawn before it in the same window. It does not see video or camera
surfaces, or another window's content.
