# Material 3 components and theming

`kiln::material3` is a port of Compose Material 3, including the expressive components
and motion. The [gallery sample](https://github.com/mKonic/kiln/tree/master/samples/gallery) shows every component.

## Theme

Wrap the app in `MaterialTheme`. Components read their colors, type, shapes and motion
from it:

<!-- prelude: kiln_app* app = nullptr; void App(); -->
```cpp
kiln::SetContent(app, [] { MaterialTheme([] { App(); }); });
```

`MaterialThemeArgs` replaces parts of the theme. Unset fields keep the enclosing theme's:

```cpp
void AppTheme(kiln::Function<void()> content) {
    const Configuration& config = kiln::rt::Composition::Current()->Read(LocalConfiguration);
    const bool dark = IsSystemInDarkTheme();
    std::optional<ColorScheme> scheme = dark ? DynamicDarkColorScheme(config) : DynamicLightColorScheme(config);
    if (!scheme) scheme = dark ? DarkColorScheme() : LightColorScheme();
    MaterialTheme({ .colorScheme = scheme }, std::move(content));
}
```

Read the theme inside content with `MaterialTheme::colorScheme()`,
`MaterialTheme::typography()`, `MaterialTheme::shapes()` and
`MaterialTheme::motionScheme()`.

### Color

| Function | Scheme |
|---|---|
| `LightColorScheme()`, `DarkColorScheme()` | The Material 3 baseline |
| `DynamicLightColorScheme(config)`, `DynamicDarkColorScheme(config)` | From the user's wallpaper |
| `ColorSchemeFromSeed(color, dark, variant)` | Generated from one color |

The baseline functions take a callback that changes individual roles:
`LightColorScheme([](ColorScheme& c) { c.primary = Color(0xFF00658Fu); })`.

To color a screen after an image, as androidx's Palette does, use `gfx::Palette`
(`kiln/graphics/Palette.h`). It picks swatches from a bitmap: vibrant, light vibrant, dark
vibrant, muted, light muted and dark muted, plus the dominant one.

```cpp
#include <kiln/graphics/Palette.h>

kiln::ui::Color HeaderColor(const kiln::gfx::ImageBitmap& cover) {
    const kiln::gfx::Palette p = kiln::gfx::Palette::From(cover).Generate();
    const auto* s = p.VibrantSwatch();
    return kiln::ui::Color(s ? s->Rgb() : p.DominantColor(0xFF6750A4u));
}
```

Each swatch has `TitleTextColor()` and `BodyTextColor()` that read on it. `Generate()` works
on a 112 × 112 copy of the image, but run it off the main thread for large images. A swatch
color makes a seed for `ColorSchemeFromSeed`.

### Type, shapes and motion

* `Typography` holds the type scale, from `displayLarge` to `labelSmall`, with the
  emphasized styles.
* `Shapes` holds the corner sizes from `extraSmall` to `extraLarge`. `MaterialShapes`
  has the expressive shapes, such as cookies and clovers, which morph into each other.
* `MotionScheme::Standard()` and `MotionScheme::Expressive()` set the springs that
  components animate with.

## Components

| Group | Components |
|---|---|
| Actions | `Button`, `ElevatedButton`, `FilledTonalButton`, `OutlinedButton`, `TextButton`, `IconButton`, `FloatingActionButton`, `ExtendedFloatingActionButton`, `FloatingActionButtonMenu`, `ButtonGroup`, `SplitButton`, `ToggleButton`, `SegmentedButton` |
| Selection | `Checkbox`, `RadioButton`, `Switch`, `Slider`, `RangeSlider`, chips |
| Text input | `TextField`, `OutlinedTextField`, `SecureTextField`, `SearchBar`, `ExposedDropdownMenu` |
| Containers | `Card`, `ListItem`, `Surface`, `Divider`, `Carousel`, `SwipeToDismissBox` |
| Navigation | `TopAppBar` and its variants, `NavigationBar`, `ShortNavigationBar`, `NavigationRail`, `WideNavigationRail`, `NavigationDrawer`, `TabRow`, `FloatingToolbar` |
| Layout | `Scaffold`, `BottomSheetScaffold`, `NavigationSuiteScaffold`, `ThreePaneScaffold` |
| Dialogs and sheets | `AlertDialog`, `ModalBottomSheet`, `DatePicker`, `DateRangePicker`, `TimePicker`, `Menu`, `Tooltip` |
| Feedback | `Snackbar`, `Badge`, `ProgressIndicator`, `WavyProgressIndicator`, `LoadingIndicator`, `PullToRefresh` |
| Text and icons | `Text`, `Icon` |

Components take their required arguments first, then a modifier, then an options struct
for everything else, then their content:

<!-- prelude: bool isValid = true; void Submit(); -->
```cpp
ButtonOptions options;
options.enabled = isValid;
Button([&] { Submit(); }, Modifier{}, options, [] { Text("Submit"); });
```

## Floating action buttons

The regular, lowered and bottom-app-bar elevation factories in `FloatingActionButtonDefaults`
accept independent resting, pressed, focused and hovered overrides. For example,
`FloatingActionButtonDefaults::elevation({}, {}, {}, 0_dp)` changes only the hovered elevation.

Use the callback overload of `ToggleFloatingActionButtonDefaults::AnimateIcon` to read progress
from state during layout and drawing without recomposing the icon. The modifier retains the
callback. For `containerColor` and `iconColor`, pass `Color::Unspecified()` to keep either theme
endpoint without changing the other.

## App bar scroll state

`TopAppBarState::Saver()` and `BottomAppBarState::Saver()` save the height offset limit, height
offset and content offset. `RememberTopAppBarState` and `RememberBottomAppBarState` use the same savers.

## Swipe to dismiss

`SwipeToDismissBoxState::Progress()` goes from the settled anchor toward the target anchor.
It returns `1` when the two anchors coincide. The native `Saver(positionalThreshold)` preserves
only the current value; the caller supplies the threshold again on restore.

`onDismiss` runs after settling away from the resting anchor, or when a listener is enabled
while already dismissed. Replacing one nonempty callback with another does not repeat the event.

## Slider drags from code

`SliderState::Drag` runs a coroutine block with a `DragScope`. Use `scope.DragBy(pixels)` to
move along the track. An optional `MutatePriority` controls contention with other programmatic
drags: an equal or higher priority cancels the running block; a lower one does not start.

C callers can use `kiln_m3_slider_state_drag_priority` or `kiln_m3_carousel_state_scroll` with
remembered state handles. The task block calls `kiln_task_drag_by` or `kiln_task_scroll_by`
and can continue with `kiln_task_delay` or `kiln_task_next_frame`. The mutation retains its
priority between steps. `done` runs when the task ends, including when interrupted or rejected
by a higher priority. A `kiln_task*` is only valid during its current step.

## Carousel fling

`CarouselDefaults::singleAdvanceFlingBehavior(state, snapSpec)` accepts a custom snap animation.
`multiBrowseFlingBehavior(state, decaySpec, snapSpec)` also accepts a custom decay. Pass an
empty spec to keep its default. These overloads report remaining distance when invoked as a
`TargetedFlingBehavior`; use `foundation::AsFlingBehavior` to put one into `CarouselOptions`.
`targetedNoSnapFlingBehavior()` reports the decay without snapping. The C factory overloads
return handles that can go directly in `kiln_m3_carousel_options::fling_behavior`.

## Icons

`Icon` draws an `ImageVector`, tinted with the content color. Build one from SVG path
data, such as a Material Symbols icon:

```cpp
const kiln::gfx::vector::ImageVectorPtr& AddIcon() {
    static const auto icon = kiln::gfx::vector::ImageVector::Builder("Add", 24_dp, 24_dp, 960, 960)
        .Path(kiln::gfx::vector::ParsePathString("M440-440H200v-80h240v-240h80v240h240v80H520v240h-80v-240Z"),
              kiln::gfx::Brush::SolidColor(Color(0xFF000000u)))
        .Build();
    return icon;
}

void AddButton(kiln::Function<void()> addItem) {
    IconButton(std::move(addItem), Modifier{}, {}, [] { Icon(AddIcon(), std::string("Add")); });
}
```

The second argument of `Icon` is its description for accessibility services. Pass
`std::nullopt` for decorative icons.

## Images

Put images in the app's assets folder (`ASSETS` in the app's `CMakeLists.txt`), then decode
them and draw them with `Image`:

```cpp
auto& c = *kiln::rt::Composition::Current();
const auto& photo = c.Remember<kiln::gfx::ImageBitmap>([] {
    auto bytes = kiln::ReadAsset("photos/beach.jpg");
    return bytes ? kiln::gfx::ImageBitmap::Decode(*bytes) : kiln::gfx::ImageBitmap{};
});
Image(photo, std::string("A beach at sunset"), FillMax(Modifier{}, Axis::Horizontal),
      Alignment::Center(), ContentScale::Crop());
```

PNG, JPEG, WebP and HEIF decode on Android, and GIF decodes its first frame.

### Loading images

`AsyncImage` loads an image in the background and shows it when it is ready, as Coil's
`AsyncImage` does. The model is an `https://` URL, a `content://` or `file://` URI from a
picker or another app, a file path, an app asset (`asset:///photos/beach.jpg`) or a `data:`
URI.

```cpp
#include <kiln/foundation/AsyncImage.h>
#include <kiln/foundation/Layouts.h>
#include <kiln/foundation/Shapes.h>

using namespace kiln::foundation;
using namespace kiln::ui;

void Avatar(const std::string& url) {
    AsyncImage(url, std::string("Profile picture"), Clip(SizeMod(Modifier{}, 48_dp, 48_dp), CircleShape()), {
        .placeholder = std::make_shared<ColorPainter>(Color(0xFFE0E0E0)),
        .error = std::make_shared<ColorPainter>(Color(0xFFB3261E)),
        .contentScale = ContentScale::Crop(),
    });
}
```

* The image is decoded at the size its layout gives it, not at the size of the file: a
  4000 px photo in a 48 dp avatar takes the memory of a 48 dp one. Give it a size
  (`SizeMod`, `FillMaxWidth` with an aspect ratio, a fixed row height); an unbounded side
  leaves that side at the image's own size. `ContentScale::None` always loads it whole.
* `placeholder` is drawn while it loads, `error` when it fails, and `fallback` when the
  model is empty. Without them nothing is drawn. `onState` is told when it starts loading,
  and when it succeeds or fails, with the `image::ImageResult`.
* Decoded images stay in a memory cache, and downloads in a disk cache under the app's cache
  directory, so a list that scrolls back shows its images at once and an app that restarts
  does not download them again.
* Network images need `android.permission.INTERNET` ([HTTP](data.md#http)).

`image::ImageLoader::Default().Execute(request)` is the same loader for code that needs a
bitmap rather than content: a task that returns an `ImageResult`. The `ImageRequest` sets
the size, `Scale::Fit` or `Fill`, headers and cache policies, and `AsyncImage` takes one
too.

* **Crossfade.** `.crossfadeMillis = 200` fades the image in from the placeholder, as Coil's
  `crossfade(true)` does. Images from the memory cache show at once, without fading.
* **Transformations.** `ImageRequest::transformations` changes the decoded image before it is
  cached, with `image::CircleCropTransformation` or `image::RoundedCornersTransformation`, or
  your own. A transformed image is cached separately, keyed by the transformation and the size.
* **Your own layout per state.** `SubcomposeAsyncImage` composes a slot for each state
  (loading, success, error), sized by its constraints. `SubcomposeAsyncImageContent` draws the
  image itself.
* **A painter.** `RememberAsyncImagePainter` gives a painter to use anywhere a `Painter` goes.
  It loads at the size it is first drawn at.
* **Without content.** `ImageLoader::Enqueue` loads in the background, for example to preload
  images. `Peek` returns what the memory cache already has for a request.
* **A cached thumbnail first.** `ImageRequest::placeholderMemoryCacheKey` names a memory cache
  key, for example the list item's thumbnail on a detail screen. That image shows while the
  request loads, instead of `placeholder`, and the crossfade starts from it.
  `ImageResult::isPlaceholderCached` says whether it was there.
* **Memory.** Images the memory cache drops stay findable while something else still draws
  them. `ImageLoader::Options::memoryCacheStrongReferences` and `memoryCacheWeakReferences`
  turn either part off.
