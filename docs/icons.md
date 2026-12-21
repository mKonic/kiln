# Icons

Google's [Material Symbols](https://fonts.google.com/icons) are built in: 4,155 icons, each plain
and filled. Find one on that page and use its name. An app holds only the ones it uses, a few
hundred bytes each.

| Language | Header | Search, and the filled one |
|---|---|---|
| C, C++ and kiln++ | `kiln/kiln_icons.h`; in C++ also `kiln/graphics/vector/Svg.h` | `KILN_ICON_SEARCH`, `KILN_ICON_SEARCH_FILLED` |
| Rust | none | `icons::SEARCH`, `icons::SEARCH_FILLED` |

```cpp
void SearchButton(kiln::Function<void()> search) {
    IconButton(std::move(search), Modifier{}, {}, [] { Icon(kiln::gfx::vector::IconVector(KILN_ICON_SEARCH), std::string("Search")); });
}
```

```c
#include <kiln/kiln_icons.h>
#include <kiln/kiln_m3.h>

static void search_icon(void* user) {
    (void)user;
    kiln_m3_icon(KILN_HERE, kiln_icon_vector(KILN_ICON_SEARCH), "Search", NULL, KILN_COLOR_UNSPECIFIED);
}
```

```cpp
#include <kiln/kiln_icons.h>
#include <kiln/kiln_m3.hpp>

void icons() {
    kpp::m3::icon_button().icon(KILN_ICON_SEARCH).describe("Search");
    kpp::m3::icon(KILN_ICON_FAVORITE_FILLED).tint(KILN_ARGB(0xFFD02020)).size(32);
}
```

<!-- prelude: fn search() {} -->
```rust
m3::icon_button().icon(icons::SEARCH).describe("Search").on_click(|| search());
m3::icon(icons::FAVORITE_FILLED).tint(argb(0xFFD02020)).size(32, 32);
glass::menu_item("Share").icon(icons::SHARE);
```

* **Colour.** Material 3's icon takes the colour of the text around it. Without Material, use
  `kiln_icon`, `kpp::icon` or `kiln::icon`, which draw black unless you give a tint.
* **Size.** 24 dp, unless the element is given another.
* **Description.** It is what a screen reader says. Leave it out for an icon beside a text that
  says the same.
* **Right to left.** Arrows and others that point along the text turn around by themselves.
* **Names** are in upper case. In Rust, one that starts with a digit has `_` before it:
  `icons::_10K`.

## Your own icons

Export them as SVG files. In C, C++ and kiln++, put them in an `icons/` folder next to the app's
`CMakeLists.txt`. `icons/logo.svg` becomes `R::icon::logo` in `kiln_res.h` and `R_icon_logo` in
`kiln_res_c.h`, and goes wherever a built-in icon does:

```c
#include <kiln/kiln.h>
#include "kiln_res_c.h"

static void logo(void* user) {
    (void)user;
    kiln_icon(KILN_HERE, R_icon_logo, "Our logo", NULL, KILN_COLOR_UNSPECIFIED);   /* in its own colours */
}
```

In Rust, name the file:

<!-- check: skip -->
```rust
const LOGO: Icon = svg!("../icons/logo.svg");

icon(LOGO).size(96, 96);
```

Shapes, groups, transforms, clip paths, gradients and `use` are drawn. Text, pictures, masks,
filters, patterns and dashed lines are not: the log says which one a file has, and design tools can
turn most of them into paths ("outline" or "flatten").

For an SVG that comes from somewhere else while the app runs, use `kiln_image_vector_from_svg`,
`kpp::images::svg` or, in C++, `kiln::gfx::vector::ParseSvg`.

Material Symbols are Google's, under the [Apache License 2.0](https://www.apache.org/licenses/LICENSE-2.0).
You may use and change them in any app, and need not credit them.
