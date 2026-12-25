# The kiln program and testing

`kiln` creates, builds, runs, tests and packs apps. [Get started](get-started.md) sets it up.

| Command | Does |
|---|---|
| `kiln create <folder>` | Creates an app (`--package id`, `--label text`, `--jvm` for [Kotlin or Java of its own](android.md#kotlin-java-and-maven-dependencies), `--rust` for [an app in Rust](c-api.md#rust), with `--jvm` too, `--c` for [one in C](c-api.md#the-c-api)) |
| `kiln run` | Builds the app, installs and starts it, and puts your changes into it [as you save them](#hot-reload) |
| `kiln devtools` | Opens [the tools](#devtools) for a running app: its parts, its frames and its log |
| `kiln vscode` | Installs the [VS Code extension](#vs-code) |
| `kiln test [name...]` | Runs the app's tests, all of them or those whose names contain one of these |
| `kiln build apk` | Builds an APK |
| `kiln build bundle` | Builds an Android App Bundle for Google Play |
| `kiln build desktop` | Builds the app's program for this computer |
| `kiln build lib` | Builds the app's native library |
| `kiln devices` | Lists the devices an app can run on |
| `kiln logs` | Shows the log of an app that is running |
| `kiln doctor` | Checks that everything kiln needs is installed |
| `kiln clean` | Deletes what was built for the app (`--all`: every build of kiln too) |
| `kiln samples` | Lists kiln's samples |
| `kiln pack --lib arm64-v8a=<file>` | Packs a library built another way into an APK |
| `kiln upgrade` | Moves kiln to its newest version |
| `kiln version` | Shows kiln's version |

They work on the app the current folder is in. `kiln run <folder>` names another one, or one
of kiln's samples.

| Option | Effect |
|---|---|
| `-d <device>` | Runs on that device, or on the `desktop`. Without it, `ANDROID_SERIAL` or the only one attached |
| `--debug` | `build`: a debuggable app that answers kiln's tools and [Volition](android.md#debug-builds-and-volition). `run` builds this one |
| `--release` | `run`: the build people get |
| `--detach` | `run`: returns once the app has started |
| `--abi arm64-v8a,x86_64` | `build`: the ABIs, both by default |
| `--keystore file --key-alias name` | `build`: signs with your key; passwords from `KILN_KEYSTORE_PASSWORD` and `KILN_KEY_PASSWORD` |
| `--lto` | `build`: link-time optimization: a 4-5% smaller library and a slower build, at the same speed |
| `--out file` | `build`: where to write it, instead of the app's `build` folder |
| `--json` | Prints JSON, one value a line, for scripts and editors |
| `--verbose` | Prints each command that runs and its output |

An app made with `--jvm` is built by its own Gradle build, which `run` and `build` call. Its
ABIs are set in its `build.gradle.kts`.

`KILN_CONFIG` chooses the CMake build type, `RelWithDebInfo` by default. `build bundle` uses
bundletool, downloaded once to `~/.cache/kiln` and checked against its checksum, or the jar
`KILN_BUNDLETOOL` names.

## Hot reload

While `kiln run` is running, save a file and the change is in the app about half a second later.
The app keeps running, with everything it remembers: a half-filled form stays half filled. It
works on a device and on the desktop, for code in C++ and in C.

| Key | Does |
|---|---|
| `r` | Puts changes into the app now |
| `R` | Starts the app again |
| `q` | Stops. On a device the app keeps running |

A mistake in the code is shown, and the app runs on until you fix it.

Some changes need a new start. `kiln run` says why and does it for you, and the app comes back
with its [saveable state](composables.md):

* the members of a class or its virtual functions
* a global variable's first value
* `kiln_main` itself (what it composes can change)
* `kiln.toml`, resources and assets
* files with `thread_local` variables
* the Kotlin or Java of an app with a Gradle build (`--jvm`)
* [Rust](c-api.md#rust)

What has run already does not run again: a value given to `RememberState` is its first value, so
a new one shows after `R`. The same goes for `LaunchedEffect`, unless its keys change.

This is a debug build, whose own code is not optimized. Judge speed with `kiln run --release`.

## DevTools

Press `d` in `kiln run`, or run `kiln devtools`, to open a window beside your app. It works with
the app on your computer, an emulator or a phone, and stays open while the app starts again.

* **Inspector** shows what is on the screen as your code made it: each component with its text and
  the line that calls it. Click one to see its size and to mark it in the app, or use
  **Select in app** and tap something there. **Open in editor** goes to the line.
* **Performance** shows what each frame spent its time on, and how often each of your components
  was composed. A high count for something that didn't change is work you can save: see
  [recomposition](composables.md).
* **Logs** shows what the app logs, by level and by text.

`kiln inspect` prints the same tree in the terminal, as JSON with `--json`.

**Open in editor** uses the first of VS Code, VSCodium, Cursor, Zed and Sublime Text it finds. Set
`KILN_EDITOR` for another one:

```bash
export KILN_EDITOR="nvim-qt +{line} {file}"
```

## VS Code

```sh
kiln vscode
```

This installs Kiln's extension. Open your app's folder and choose **Kiln: Run App**, or the
button at the top right of the editor. Saved changes appear in the app, mistakes in the code are
listed under Problems, and the app's log is in the Kiln output. DevTools, the device to run on,
tests and new apps are under **Kiln** in the Command Palette.

For VSCodium or Cursor, name its command: `kiln vscode codium`.

### Other editors

`kiln --json run` is made for editors. It prints one JSON object a line; `event` says what it is:

| `event` | Says |
|---|---|
| `status` | `text`: what is being done |
| `progress` | `done` of `total` build steps |
| `started` | The app runs |
| `reloaded` | A change is in the app: `files`, `milliseconds` |
| `error` | `text`: what the compiler said. The app runs on, and the next save tries again |
| `log` | `text`: a line of the app's log |
| `ended` | The app has closed |

It takes `reload`, `restart`, `devtools` and `quit`, one a line, and ends when its input closes.
The other commands take `--json` too: `kiln --json devices` lists where the app can run. C++
completion comes from clangd, which finds `build/compile_commands.json` in the app's folder.

## kiln.toml

```toml
[app]
name = "counter"                  # the target in CMakeLists.txt
label = "Counter"                 # the name people see
package = "com.example.counter"   # the Android application ID
version = "1.0"
build = 1                         # raise it each time you publish
icon = "icon.png"                 # 192 px
permissions = ["android.permission.CAMERA"]
widgets = ["counter"]             # home-screen widgets
default-locale = "en"             # the language of res/values

[splash]
background = "#1E88E5"
icon = "splash.png"
icon-background = "#FFFFFF"

[android]
manifest = "android/manifest.xml"
application = "android/application.xml"
activity = "android/activity.xml"
application-attributes = 'android:networkSecurityConfig="@xml/network"'
activity-attributes = 'android:launchMode="singleTop"'
```

* Only `name` and `package` are required. A misspelt setting is an error.
* `icon = { foreground = "front.png", background = "#1E88E5", monochrome = "mono.png" }` makes an
  adaptive icon: 432 px layers whose middle 288 px is always visible. The background is an image
  or a color. The monochrome layer is for themed icons.
* `[splash]` styles the splash screen Android shows while the app starts. Its icon is the
  launcher icon unless `icon` is set. kiln keeps it up until the first frame is drawn, and while
  the app calls `ui::KeepSplashScreenOnScreen(true)` (`kiln/ui/SplashScreen.h`) until its first
  data is in.
* `[android]` adds to the manifest kiln writes. `manifest`, `application` and `activity` are
  files with elements for `<manifest>`, `<application>` (services, receivers) and the app's
  `<activity>` (the intent filters of [deep links](navigation.md#deep-links)).

## Working on kiln

`kiln dev` is for kiln's own code:

| Command | Does |
|---|---|
| `kiln dev check` | Everything a change must pass: the generated bindings, the tests, also with the address sanitizer, the Android builds, and that an app has no part of kiln it does not use. `kiln dev check bindings toolkit` does only those parts (also `desktop`, `sanitizer`, `android`); GitHub runs them all on every push |
| `kiln dev android` | Builds kiln and every sample for Android |
| `kiln dev aar` | Builds `build/kiln.aar` for [Gradle projects](android.md#build-with-gradle) |
| `kiln dev ready` | Compiles kiln's libraries for the downloads of a release, into `build/downloads`: for both Android CPUs and this computer, or only `--desktop` or `--abi arm64-v8a`. `manifest.json` there says what each goes with |
| `kiln dev lint` | Runs Android lint over kiln's Java and fails on any error, such as a call newer than Android 12 (its minimum) without a guard |
| `kiln dev bridge-test` | Runs the JVM bridge's checks on a device, from C++, C and Rust: no activity, with one, and after it |
| `kiln dev probe "<steps>"` | Reads and drives the app in front through Android's accessibility |
| `kiln dev scripts` | Lists the scripts in [tools](https://github.com/mKonic/kiln/tree/master/tools), which `kiln dev <name>` runs |

Among the scripts:

| Script | Does |
|---|---|
| `gen-jvm` | Writes the [JVM bridge](android.md#calling-kotlin-and-java)'s Kotlin and its C++, C or Rust from annotated Kotlin (Gradle and CMake run it) |
| `gen-capi --build build/host [--check]` | Regenerates the C, kiln++ and Rust bindings of the base layer, Material 3, glass, platform services, player, camera, widgets, adaptive layouts, navigation, the database, paging and constraint layouts from the host compilation database. `--check` writes nothing: it fails when they are out of date, when kiln++ or Rust lacks something C has, and when public C++ has no C form and `tools/capi-left-out.txt` does not say why |
| `capi-reach [--check\|--accept] [header part ...]` | Lists the public C++ methods, fields and overloads that the C API does not use, as the compiler sees it. `--check` fails for one that `tools/capi-reviewed.txt` does not have; `--accept` writes that file, once what is new has been looked at |
| `capi-names [--check\|--accept [--break]]` | Checks names, function and callback signatures, field order and enum values against `include/kiln/api.txt`. `--accept` records additions. Only use `--accept --break` to accept incompatible changes before 0.1.0 or for a new major version |
| `vscode-test` | Tests the VS Code extension in the VS Code installed here, with an app on the desktop |
| `docs-check [file.md...]` | Compiles the C++, C and Rust code blocks in `docs/` against the host build |
| `api-audit --scoped [module...]` | Checks API names at the revisions in `tools/upstreams.toml` against each module's native headers. Use `--androidx DIR` or `--media3 DIR` to review API dumps from a working tree instead. Qualify names in `tools/api-audit.toml` by file (`IntOffset.kt.minus`) or module (`glance/glance:Alignment.Horizontal`) to map one name only |

## Testing

In an app's folder, `kiln test` runs the app's own tests, `tests/*.cpp`. In kiln's folder it
runs kiln's:

```sh
kiln test                        # every test
kiln test Lazy Text              # tests whose names contain Lazy or Text
kiln test -d emulator-5554       # on a device, with its text, images and services
```

### Writing a test

A test is a `TEST(Name) { ... }` block with `CHECK` and `CHECK_EQ` (`kiln/test/Check.h`), in a
file in `tests/`. Tests compose content without a window, then check layout, semantics
or state. The existing tests show how to compose content, send input, advance frames and
read the semantics tree.

### Testing your UI

`kiln_ui_test` is a port of Compose's ui-test, for an app's own tests. A test composes content
into a window of its own. It finds nodes the way accessibility sees them, acts on them, then
checks the result. It runs on the desktop and on devices. `kiln_add_app` links it into the
app's tests; another test executable names `kiln_ui_test` in `target_link_libraries`.

<!-- prelude: void CounterScreen(); -->
```cpp
kiln::test::ComposeUiTest t;
t.SetContent([] { CounterScreen(); });
t.OnNodeWithText("Add").AssertHasClickAction().PerformClick();
t.OnNodeWithTag("count").AssertTextEquals({ "1" });
t.OnNodeWithTag("name").PerformTextInput("Ada");
t.OnNodeWithText("Row 40").PerformScrollTo().AssertIsDisplayed();
```

In Rust it is `kiln::test`, with the `test` feature in `[dev-dependencies]`, and `kiln test` runs
`cargo test`. In C it is `kiln/kiln_test.h`, with the app's tests in `tests/*.c`:

<!-- prelude: fn counter() {} -->
```rust
#[test]
fn counts_presses() {
    kiln::test::run(|t| {
        t.answer("https://example.com/*", 200, "Hello");   // no request leaves the computer
        t.show(counter);
        t.text("Add").click();
        t.tag("count").assert_content("1");
        t.text("Hello").wait();                            // what another thread brings
    });
}
```

<!-- prelude: #include <kiln/kiln_test.h> -->
<!-- prelude: void counter(void* user); -->
```c
KILN_TEST(counts_presses) {
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_set_content(t, (kiln_fn){ .call = counter });
    kiln_test_node_click(kiln_test_text(t, "Add"));
    KILN_CHECK(kiln_test_node_exists(kiln_test_text(t, "1")));
    kiln_test_close(t);
}
```

An app that plays something is given silence of a length you choose, by the test's clock:
`t.sound("https://example.com/*", 60_000)` in Rust, `kiln_test_sound` in C, and in C++ a
`kiln::test::SilentPlayers` made before the player. `advance` then plays an hour at once.

Permissions are held, as on the desktop, unless you say what the user answers when the app asks:
`t.permission("android.permission.CAMERA", false)`, `kiln_test_permission`, and in C++
`ui.AnswerPermission(...)`. What the user picks when the app asks for a file, a picture or a place to
save is yours too: `t.picks(&["file:///tmp/list.txt"])`, `kiln_test_picks`, `ui.AnswerPickers(...)`;
without it they go back. The app's folders are empty ones that are gone after the test.

Keys, a watch's dial and a touch pad go to what has the focus: `node.press_key(31)`,
`node.press_key_with(31, 0x1000)` with Ctrl held, `node.rotate(0.0, 30.0)` and `t.swipe_pad(...)`.
`node.drop_text("words")` and `node.drop_uri("image/png", "content://picture")` drop something on
an element. In C these are `kiln_test_node_press_key`, `kiln_test_node_rotate`, `kiln_test_swipe_pad`
and `kiln_test_node_drop`.

What follows is the C++ one, which kiln++ apps use too. The other two have the parts of it that an
app's tests need most.

- **Finding nodes.** `OnNodeWithText`, `OnNodeWithTag`, `OnNodeWithContentDescription` and
  `OnNode(matcher)` work as in Compose. Matchers combine with `&&`, `||` and `!`:
  `HasText`, `HasClickAction`, `IsOn`, `HasAnyAncestor` and the rest.
- **Test tags.** Give a node a tag with `TestTag(modifier, "count")`.
- **The unmerged tree.** A button merges its label. Pass `useUnmergedTree` to find the label
  as its own node.
- **Actions.** `PerformClick`, `PerformTouchInput` (clicks, long and double clicks, swipes),
  `PerformTextInput` and `PerformTextReplacement`, `PerformImeAction`, `PerformScrollTo` and
  `PerformScrollToIndex`.
- **Input gestures.** `PerformKeyInput` sends Android key codes to the focused component and
  supports chords and repeats; a key that nothing is focused to receive fails the test, unless it
  moves focus or is a modifier. `PerformMouseInput` handles buttons, hover and wheel input;
  `PerformTrackpadInput` adds two-finger pans and pinches. `PerformRotaryScrollInput` sends
  scroll distances in pixels to the focused component. Use `PerformMultiModalInput` to mix
  input types on one event timeline, for example Shift-click. Pointer positions are in pixels
  relative to the selected node's visible top-left. Held input survives between blocks on the
  same test window. Touch and indirect pointer input support batched history and multi-finger
  swipes with a specified end velocity. `SendIndirectPointerInput` takes the pad size and axis;
  its positions are pad-local and its events go to focus, not to a hit test.
- **Waiting.** Actions synchronize with recomposition, layout, animations, and registered
  `IdlingResource`s. Use `WaitUntilNodeCount` or `WaitUntilAtLeastOneExists` to wait with a
  wall-clock timeout. `RunWithoutImplicitWait` reuses the semantics snapshots inside the block
  and leaves synchronization to the test.
- **List and state tests.** Use `PerformScrollToKey` for a known lazy item key or
  `PerformScrollToNode` to look for a descendant across viewports. For saveable-state tests,
  include `kiln/test/StateRestorationTester.h`, set the tester's content, then call
  `EmulateSaveAndRestore` to recreate it with the serialized state.
- **The clock.** Turn `MainClock().autoAdvance` off to step animations frame by frame with
  `AdvanceTimeBy`. As in Compose, a state change then recomposes at the next frame, while layout
  doesn't wait.
- **Configuration.** `kiln/test/DeviceConfigurationOverride.h` provides scoped dark mode,
  round-screen, layout direction, font scale, locales, input-device settings, insets, and size
  overrides. Use `Then` to combine them.
  `ForcedSize` reduces the subtree density if the requested dp size does not fit; `WindowSize`
  also overrides the size reported by window info and configuration. Bounds assertions use the
  node's density, distinguish layout and touch bounds, and can look up text baselines and links.
- **Failures.** A failed assertion throws `kiln::test::AssertionError`. Its message says what
  was expected and prints the nodes involved. `PrintTree()` prints the whole tree. With
  `RunComposeUiTest`, a `TestFailurePolicy` can save a semantics dump and notify handlers before
  rethrowing the original failure.

- **Test mode.** `ui::TestMode::IsInTestMode()` is true in test content, its effects and
  child windows. From a modifier node pass `*this`. Use
  `options.effectContext.Set(ui::TestMode::Disabled)` to opt out. Add independent flags with
  `options.effectContext.Set(std::make_shared<MyFlags>())` and read them with
  `ui::TestMode::Current<MyFlags>()`, where `MyFlags` derives from `ui::TestMode::Element`.
- **State invariants.** `RunOnEachSnapshotApply` checks each batch of state changes, before
  the UI updates. The block may read state but not modify it, find nodes or wait. The first
  exception is rethrown at the next synchronization or at `RunComposeUiTest` exit. A failure
  handler can inspect `snapshotTrace` for the registration and available write sites.
  `Dispose()` checks pending writes before stopping. Captured state must outlive the checks.

```cpp
kiln::rt::State<int> count(0);
kiln::test::RunComposeUiTest([&](kiln::test::ComposeUiTest& t) {
    auto handle = t.RunOnEachSnapshotApply([&] {
        if (count.Get() < 0) throw kiln::test::AssertionError("negative count");
    });
    count.Set(1);
    t.WaitForIdle();
    handle.Dispose();
});
```

The default text layout is monospace, so measurements are the same on every machine. Pass
`ComposeUiTestOptions::text` to use another text layout.

### Driving an app

A debug build answers Volition, so a script or an agent can test the running app by name:

```sh
volition ui                  # what is on screen
volition click "Add"         # click by label
volition wait route=detail   # wait until a condition holds
```

## Logging

`kiln::log` (`kiln/Log.h`) writes to logcat on Android and to stderr on the desktop:

```cpp
#include <kiln/Log.h>

void Loaded(int count, double ms) {
    kiln::log::Info("Notes", "loaded {} notes in {:.1f} ms", count, ms);
    kiln::log::Debug("Notes", "first id {}", 42);   // kept only for an enabled tag
}
```

Messages use `std::format`. As with `android.util.Log`, debug and verbose messages are kept
only for tags turned on with `adb shell setprop log.tag.Notes D`, and are not formatted
otherwise. From C, `kiln_log(KILN_LOG_INFO, "Notes", text)`; kiln++ has `kpp::log_info` and
Rust `kiln::log!(Info, "Notes", "loaded {} notes", n)`.

## Performance

kiln marks its frame with system trace sections, under the names Compose uses where there is
one: `Recomposer:animation`, `Recomposer:recompose` and `Compose:recompose`,
`AndroidOwner:measureAndLayout`, `AndroidOwner:onDraw`, then `kiln:submit` with
`kiln:acquire` (waiting for the next image to draw into) and `kiln:prefetch`. Record them with
Perfetto or `atrace`, for a debuggable or profileable app:

```sh
adb shell atrace --async_start -a com.example.notes view gfx
# ... use the app ...
adb shell atrace --async_dump -a com.example.notes > trace.txt
```

Add sections of your own with `kiln::trace::Section` (`kiln/Trace.h`): it lasts for its
scope, and costs one check when nothing is being recorded. `kiln::trace::Counter` plots a
value. From C, `kiln_trace_begin` and `kiln_trace_end`.

To trace posted work across threads, pass a `std::shared_ptr<kiln::rt::UiDispatcherTracer>`
to `kiln::rt::Dispatcher::SetTracer`. Match the flow ID of `UiDispatcher:Queued` on the
posting thread to `UiDispatcher:UiTask` on the dispatcher thread. Queue size counters
can arrive on either thread. `Dispatcher::RemoveTracer()` stops tracing process-wide.

## App size

A release app has only the parts of kiln it uses, with nothing to set up. Its C++, Rust or C
decides what that is:

- The linker drops the native code the app does not reach. The parts that Android has a side of,
  such as the media player, the camera, speech, biometrics, widgets and background work, come
  with the code that uses them.
- `kiln build` then drops the Java that nothing left in the library looks up by name, and leaves
  the services and receivers of missing parts out of the manifest.

This includes kiln classes you look up through JNI yourself, as long as the name is written out
in your code. A debug app has all of kiln, so a hot reload can start using any part of it. In a
Gradle build, kiln's Java stays whole.

Release APKs for arm64, and the native library in each:

| App | APK | Library |
|---|---|---|
| `hello` (draws text and shapes itself) | 3.2 MB | 3.0 MB |
| A new app from `kiln create` | 5.0 MB | 4.8 MB |
| `catalog` (every Material 3 example) | 13.8 MB | 12.8 MB |
| `gallery` (every component, media, camera and more) | 15.4 MB | 14.9 MB |
