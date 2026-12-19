# Command line tools and testing

The tools are in the [tools](https://github.com/mKonic/kiln/tree/master/tools) folder. They read the SDK and NDK locations from
`KILN_SDK` and `KILN_NDK` (see [Get started](get-started.md)) and use the device in
`ANDROID_SERIAL` when more than one is attached.

## tools/kiln

Creates apps, and builds, packs, installs and starts them.

| Command | Does |
|---|---|
| `tools/kiln new <name>` | Creates an app in `apps/<name>` (`--package id`, `--label text`, `--jvm` for [JVM code of its own](android.md#kotlin-java-and-maven-dependencies)) |
| `tools/kiln list` | Lists the apps |
| `tools/kiln build <app>` | Builds the app's library for each ABI |
| `tools/kiln apk <app>` | Builds and packs `build/apk/<app>.apk` |
| `tools/kiln bundle <app>` | Builds an Android App Bundle for Google Play, `build/apk/<app>.aab` |
| `tools/kiln run <app>` | Builds, packs, installs and starts the app |
| `tools/kiln version` | Prints the kiln version the tree is at |
| `tools/kiln update [version]` | Moves the tree to the newest release, or the one named |

| Option | Effect |
|---|---|
| `--abi arm64-v8a,x86_64` | The ABIs to build. `run` defaults to the device's, the others to both |
| `--debug` | A debuggable APK that answers [Volition](android.md#debug-builds-and-volition) |
| `--release` | An APK for publishing (the default) |
| `--keystore file --key-alias name` | Signs with your key; passwords from `KILN_KEYSTORE_PASSWORD` and `KILN_KEY_PASSWORD` |
| `--lto` | Link-time optimization: a 4-5% smaller library and a slower build, at the same speed |
| `--out file` | Where `apk` or `bundle` writes its file |

An app made with `--jvm` is built by its own Gradle build, which `build`, `apk`, `bundle`
and `run` call. `--debug`, `--keystore`, `--key-alias` and `--out` apply to it as well;
its ABIs are set in its `build.gradle.kts`.

`KILN_CONFIG` chooses the CMake build type, `RelWithDebInfo` by default. `bundle` uses
bundletool, downloaded once to `~/.cache/kiln` and checked against its checksum, or the jar
`KILN_BUNDLETOOL` names.

## Other tools

| Tool | Does |
|---|---|
| `tools/build-android.sh [abi...]` | Builds kiln and every sample into `build/android/<abi>` |
| `tools/build-aar` | Builds `build/kiln.aar` for [Gradle projects](android.md#build-with-gradle) |
| `tools/kiln-pack` | Packs a native library into an APK without Gradle |
| `tools/device-test [filter...]` | Runs the test suite on a device |
| `tools/java-lint` | Runs Android lint over kiln's Java and fails on any error, such as a call newer than Android 12 (its minimum) without a guard |
| `tools/gen-jvm` | Writes the [JVM bridge](android.md#calling-kotlin-and-java)'s Kotlin and C++ from annotated Kotlin (Gradle and CMake run it) |
| `tools/gen-capi --build build/host [--check]` | Regenerates Material 3's C, kiln++ and Rust bindings from the host compilation database. `--check` reports drift without writing files |
| `tools/bridge-test` | Runs the JVM bridge's checks on a device: no activity, with one, and after it |
| `tools/vtouchpad/run [script]` | Plays trackpad gestures on a rooted device that has no trackpad |
| `tools/docs-check [file.md...]` | Compiles the C++ and C code blocks in `docs/` against the host build |
| `tools/api-audit --scoped [module...]` | Checks API names at the revisions in `tools/upstreams.toml` against each module's native headers. Use `--androidx DIR` or `--media3 DIR` to review API dumps from a working tree instead. Qualify names in `tools/api-audit.toml` by file (`IntOffset.kt.minus`) or module (`glance/glance:Alignment.Horizontal`) to map one name only |

## Testing

The test suite runs on the desktop and on devices. On the desktop:

```sh
cmake --build build/host --target kiln_tests -j8
build/host/kiln_tests            # every test
build/host/kiln_tests Lazy Text  # tests whose names contain Lazy or Text
```

On a device, with the platform's text, images and services:

```sh
ANDROID_SERIAL=<serial> tools/device-test
```

### Writing a test

A test is a `TEST(Name) { ... }` block with `CHECK` and `CHECK_EQ`, in a file in
[tests](https://github.com/mKonic/kiln/tree/master/tests). Tests compose content without a window, then check layout, semantics
or state. The existing tests show how to compose content, send input, advance frames and
read the semantics tree.

### Testing your UI

`kiln_ui_test` is a port of Compose's ui-test, for an app's own tests. A test composes content
into a window of its own. It finds nodes the way accessibility sees them, acts on them, then
checks the result. It runs on the desktop and on devices. Link it into a test executable with
`target_link_libraries(my_tests PRIVATE kiln_ui_test kiln_material3)`.

<!-- prelude: void CounterScreen(); -->
```cpp
kiln::test::ComposeUiTest t;
t.SetContent([] { CounterScreen(); });
t.OnNodeWithText("Add").AssertHasClickAction().PerformClick();
t.OnNodeWithTag("count").AssertTextEquals({ "1" });
t.OnNodeWithTag("name").PerformTextInput("Ada");
t.OnNodeWithText("Row 40").PerformScrollTo().AssertIsDisplayed();
```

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

An app links kiln statically and exports only the entry points Android calls, so the
linker drops the parts of kiln the app does not reach and merges identical code. The
samples' stripped arm64 libraries:

| Sample | Size |
|---|---|
| `hello` | 2.7 MB |
| `gallery` (every Material 3 component) | 10.0 MB |
| `catalog` | 12.1 MB |
