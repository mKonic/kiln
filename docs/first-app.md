# Write your first app

This page builds a small counter app with a top app bar, a switch, a button and a list
that grows each time you press it.

In Rust: [The first app](rust.md#the-first-app). `kiln create --c` makes a smaller one [in C](c-api.md#the-c-api).

## Create the app

In the folder where you keep your projects:

```sh
kiln create counter --label "Counter"
cd counter
```

| File | Holds |
|---|---|
| `kiln.toml` | The app's name, icon, version and permissions |
| `CMakeLists.txt` | What the app is built from |
| `src/` | The code |
| `tests/` | The app's tests |
| `assets/` | Images, fonts and other files the app reads |
| `res/` | Strings and other [app resources](resources.md), in Android's `res/` layout |
| `icons/` | SVG files as [icons](icons.md#your-own-icons) |
| `icon.png` | The launcher icon |

A kiln app is a shared library that exports one function, `kiln_main`. kiln calls it
when the app starts, and the app hands kiln its content. That is `src/main.cpp`:

```cpp
#include <kiln/kiln.hpp>
#include <kiln/material3/MaterialTheme.h>

void Counter();

extern "C" void kiln_main(kiln_app* app) {
    kiln::SetContent(app, [] { kiln::material3::MaterialTheme([] { Counter(); }); });
}
```

The screen is in `src/Counter.cpp`:

```cpp
#include <kiln/foundation/Compose.h>
#include <kiln/foundation/Layouts.h>
#include <kiln/foundation/Lazy.h>
#include <kiln/material3/AppBar.h>
#include <kiln/material3/Button.h>
#include <kiln/material3/MaterialTheme.h>
#include <kiln/material3/Scaffold.h>
#include <kiln/material3/Switch.h>
#include <kiln/material3/Text.h>

#include "kiln_res.h"   // R::string, R::plurals...: the names in res/, checked when compiling

using namespace kiln::foundation;
using namespace kiln::material3;
using namespace kiln::ui;

void Counter() {
    auto& count = RememberState(0);
    auto& fast = RememberState(false);
    ScaffoldOptions options;
    options.topBar = [] { TopAppBar([] { Text(kiln::ui::StringResource(R::string::app_name)); }, {}); };
    Scaffold({}, options, [&](const PaddingValues& padding) {
        Column(Padding(Padding(FillMax(Modifier{}, Axis::Both), padding), 16_dp),
               Arrangement::SpacedBy(16_dp), AlignmentH::Start(), [&] {
            Text(kiln::ui::PluralStringResource(R::plurals::pressed, count.Get(), count.Get()),
                 {}, { .style = MaterialTheme::typography().headlineMedium });
            Row(Modifier{}, Arrangement::SpacedBy(8_dp), AlignmentV::CenterVertically(), [&] {
                Switch(fast.Get(), [&](bool on) { fast.Set(on); });
                Text(kiln::ui::StringResource(R::string::count_by_ten));
            });
            Button([&] { count.Set(count.Get() + (fast.Get() ? 10 : 1)); }, {}, {}, [] { Text(kiln::ui::StringResource(R::string::add)); });
            auto& list = RememberLazyListState();
            LazyColumn(Weight(Modifier{}, 1), list, [&](LazyListScope& s) {
                s.Items(count.Get(), [](int i) { Text(kiln::ui::StringResource(R::string::row, i)); });
            });
        });
    });
}
```

What the code does:

* `kiln::SetContent` gives kiln the root composable. `MaterialTheme` provides the
  colors, type scale and shapes that the Material 3 components read.
* `RememberState` keeps a value across recompositions. Reading it with `Get()` subscribes
  the composable to it, and `Set()` schedules the composables that read it to run again.
* `Scaffold` places the top app bar and passes the padding that keeps content clear of
  it and of the system bars.
* Modifiers wrap one another: `Padding(FillMax(Modifier{}, Axis::Both), padding)` fills
  the screen, then pads.
* `LazyColumn` composes only the rows that are on screen.
* The text comes from `res/values/strings.xml`: `StringResource` and
  `PluralStringResource` read it in the device's language (see
  [App resources](resources.md)).

## Run it

```sh
kiln run
```

This builds the app for the attached device, installs and starts it, and shows its log. With
`-d desktop`, it runs in a window on this computer.

Leave it running, press the button a few times, then add `Text("Hello");` under the button in
`src/Counter.cpp` and save. The text appears in the running app, and the count stays. [Hot reload](tools.md#hot-reload)
says what else it can do.

## Test it

`kiln test` runs the tests in `tests/`, on this computer or on a device with `-d`. The app
starts with one:

```cpp
#include <kiln/material3/MaterialTheme.h>
#include <kiln/test/Check.h>
#include <kiln/test/ComposeUiTest.h>

void Counter();

TEST(Counter_countsPresses) {
    kiln::test::ComposeUiTest t;
    t.SetContent([] { kiln::material3::MaterialTheme([] { Counter(); }); });
    t.OnNodeWithText("Pressed 0 times").AssertExists();
    t.OnNodeWithText("Add").PerformClick();
    t.OnNodeWithText("Pressed 1 time").AssertExists();
}
```

[Testing your UI](tools.md#testing-your-ui) shows what else a test can do.

## Configure it

`kiln.toml` says what the app is. [kiln.toml](tools.md#kilntoml) lists every setting:

```toml
[app]
name = "counter"
label = "Counter"
package = "com.example.counter"
version = "1.0"
build = 1
icon = "icon.png"
permissions = ["android.permission.CAMERA"]
```

`CMakeLists.txt` says what it is built from:

```cmake
kiln_add_app(counter
    SOURCES src/main.cpp src/Counter.cpp
    LIBS kiln_material3 kiln_navigation
)
```

* Add source files to `SOURCES` as the app grows.
* `LIBS` takes any CMake target. The file is ordinary CMake, so a library the app needs can
  be added above `kiln_add_app` with `add_subdirectory` or `FetchContent`, and is then built
  for each ABI with the app. [Using other libraries](libraries.md) has examples, also for Maven
  libraries and Rust crates.

## Publish it

For Google Play, build an Android App Bundle signed with your upload key. Raise `build` in
`kiln.toml` each time you publish:

```sh
KILN_KEYSTORE_PASSWORD=... kiln build bundle --keystore my.jks --key-alias upload
```

`kiln build apk` with the same options builds a signed APK instead, for other stores and for
installing directly.

## Next

* [kiln for Compose developers](compose-developers.md), if you know Jetpack Compose
* [Composables, state and effects](composables.md)
* [Layout and lists](layout.md)
