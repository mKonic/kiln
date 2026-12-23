# Animation

kiln has the Compose animation APIs, from a single animated value to coordinated
transitions between screens. Animations follow the system animation scale, including
"remove animations" in the accessibility settings.

In Rust: [Animation](rust.md#animation).

## Animate a value

The `Animate*AsState` functions return a value that moves toward its target whenever the
target changes:

```cpp
auto& open = RememberState(false);
const Dp corner = AnimateDpAsState(open.Get() ? 28_dp : 12_dp);
const Color color = AnimateColorAsState(open.Get() ? Color(0xFF6750A4u) : Color(0xFFE8DEF8u));
Box(SizeMod(Clickable(Background(Modifier{}, color, CornerShape::Rounded(corner)),
                      [&open] { open.Set(!open.Peek()); }), 120_dp, 120_dp));
```

There are versions for `Float`, `Int`, `Dp`, `Color`, `Offset`, `Size`, `Rect`,
`IntOffset` and `IntSize`, and `AnimateValueAsState` for your own types. To read the
value in a layer without recomposing the caller every frame, keep a reference to the
state for as long as its call stays composed:

<!-- prelude: auto& visible = RememberState(true); -->
```cpp
const auto& opacity = AnimateValueAsStateRef(visible.Get() ? 1.f : 0.f, converters::Float());
Box(GraphicsLayer({}, [&opacity](GraphicsLayerParams& p) { p.alpha = opacity.Value(); }));
```

Keep a custom `VectorConverter` across recompositions. A new converter or a different
`label` restarts the animation at its current value without losing the layer's subscription.

## Animation specs

An animation spec chooses how the value moves. Durations and delays are specified in
milliseconds; the clock samples between milliseconds at nanosecond precision:

| Spec | Motion |
|---|---|
| `anim::Spring(dampingRatio, stiffness)` | A physical spring, the default |
| `anim::Tween(durationMillis, delayMillis, easing)` | A fixed duration along an easing curve |
| `anim::Keyframes(durationMillis, keyframes)` | Values at chosen times |
| `anim::Repeatable(iterations, spec)` | A spec played several times |
| `anim::InfiniteRepeatable(spec)` | A spec played until the call leaves |

<!-- prelude: bool visible = true; -->
```cpp
const float alpha = AnimateFloatAsState(visible ? 1.0f : 0.0f, kiln::anim::Tween(300));
```

## Appear and disappear

`AnimatedVisibility` animates content in and out:

<!-- prelude: auto& open = RememberState(false); -->
```cpp
Column(Modifier{}, [&open] {
    Text("Tap to open");
    AnimatedVisibility(open.Get(), Modifier{}, [] { Text("More text appears here."); });
});
```

The default fades and expands. Pass other transitions, combined with `+`:
`FadeIn() + ExpandVertically()` and `ShrinkVertically() + FadeOut()`. Slide, scale and
expand transitions exist for both directions.

## Switch between content

`AnimatedContent` animates from one piece of content to the next when its target
changes. `Crossfade` fades between them:

<!-- prelude: auto& count = RememberState(0); -->
```cpp
AnimatedContent(kiln::rt::Key(count.Get()), Modifier{}, [](kiln::rt::Key k) {
    Text(std::to_string(k.value));
});
```

`AnimateContentSize(modifier)` animates a composable's size when its content changes.

Inside a `LookaheadScope`, `AnimateBounds(modifier, scope)` animates a layout's size and
position to wherever the next layout puts it, such as when it changes alignment or moves
between rows:

<!-- prelude: auto& wide = RememberState(false); -->
```cpp
kiln::foundation::LookaheadScope([&wide](kiln::ui::LookaheadScope& scope) {
    Box(AnimateBounds(SizeMod(Modifier{}, Dp(wide.Get() ? 200 : 100), Dp(48)), scope));
});
```

## Transitions

`UpdateTransition` runs several animations from one state, so they start and finish
together:

<!-- prelude: auto& selected = RememberState(false); -->
```cpp
auto& transition = UpdateTransition(selected.Get());
const float scale = AnimateFloat<bool>(transition, [](const bool& on) { return on ? 1.2f : 1.0f; });
```

`transition.CurrentSegment()` changes when a transition starts. At completion the
segment's initial state becomes its target without triggering a recomposition. A later
change to an animation's target value uses the spec for that settled segment.

`RememberInfiniteTransition` repeats animations for as long as the call is in the
composition, for loading indicators and pulses:

```cpp
auto& pulse = RememberInfiniteTransition();
const float alpha = AnimateFloat(pulse, 0.3f, 1.0f,
    kiln::anim::InfiniteRepeatable(kiln::anim::Tween(800), kiln::anim::RepeatMode::Reverse));
```

## Animatable

`Animatable` is a value you animate from coroutines, for gestures that hand off to an
animation:

```cpp
auto& c = *kiln::rt::Composition::Current();
auto offset = c.Remember<std::shared_ptr<kiln::anim::Animatable>>(
    [] { return std::make_shared<kiln::anim::Animatable>(0.0f); });
auto scope = kiln::rt::RememberCoroutineScope();
Button([scope, offset] {
    scope->Launch([](std::shared_ptr<kiln::anim::Animatable> a) -> kiln::rt::Task<> {
        co_await a->AnimateTo(0.0f);
    }(offset));
}, {}, {}, [] { Text("Reset"); });
```

## Shared elements

`SharedTransitionLayout` with the `SharedElement` modifier moves an element from one
screen to the next, as in a list that opens into a detail screen. `SharedBounds` shares
only the bounds, for two different pieces of content that stand for the same thing, such
as a card and the page it opens into. `NavHost`, `NavDisplay` and `AnimatedContent`
provide the animated visibility scope these modifiers need:

```cpp
auto& open = RememberState(false);
SharedTransitionLayout(Modifier{}, [&open](SharedTransitionScope& shared) {
    AnimatedContent(kiln::rt::Key(open.Get() ? "detail" : "list"), Modifier{}, [&open, &shared](kiln::rt::Key k) {
        auto* scope = kiln::rt::Composition::Current()->Read(LocalAnimatedVisibilityScope);
        auto& title = shared.RememberSharedContentState("title");
        const bool detail = k == kiln::rt::Key("detail");
        Text("Title", shared.SharedElement(Clickable(Modifier{}, [&open] { open.Set(!open.Peek()); }), title, *scope),
             { .fontSize = Sp(detail ? 32 : 16) });
    });
});
```

The gallery's "Shared elements" section opens cards into a page with `SharedBounds`.
`ResizeMode::ScaleToBounds()` measures the content at its destination size and scales
it into the animated bounds. Set `fadeOnScaleLayer` on that resize mode to fade the
fixed-size layer instead of the changing bounds. A local `VeilOut` or `UnveilIn` keeps
the fade on the outer layer so the veil and content fade together.

## Particles

`Particles` from `kiln/foundation/Particles.h` moves many small sprites every frame and
draws them over the content. The sprites come from a `TextureAtlas`: drawings, images and
text packed into one image, numbered in the order you add them. The second type is data of
your own for each particle, here its speed.

<!-- prelude: #include <kiln/foundation/Particles.h> -->
```cpp
struct Speed { float x = 0, y = 0; };
auto& confetti = kiln::rt::Composition::Current()->RememberNew<ParticlesState<Speed>>({}, {}, 300);
auto& measurer = RememberTextMeasurer();
const TextureAtlas& atlas = RememberTextureAtlas([&measurer](TextureAtlasScope& sprites) {
    sprites.AddSprite({ Dp(12), Dp(12) }, [](DrawScope& s) { s.DrawCircle(Color::White()); });
    sprites.AddText(measurer, "🎉");
});

Box(Particles(FillMax(Modifier{}, Axis::Both), confetti, atlas, [](ParticleUpdateScope& s, Particle& p, Speed& speed) {
    p.centerX += speed.x * s.DeltaTimeSeconds();
    p.centerY += speed.y * s.DeltaTimeSeconds();
    p.alpha -= s.DeltaTimeSeconds();
    if (p.alpha <= 0) s.Deactivate();
}), Alignment::Center(), false, [&confetti] {
    Button([&confetti] {
        confetti.Spawn(40, [](ParticleSpawnScope& s, Particle& p, Speed& speed) {
            p.centerX = s.containerSize.width / 2;
            p.centerY = s.containerSize.height / 2;
            p.width = p.height = s.ToPx(Dp(16));
            p.spriteIndex = s.spawnIndex % 2;
            speed = { float(s.spawnIndex * 20 - 400), -500 };
        });
    }, {}, {}, [] { Text("Celebrate"); });
});
```

Sizes and positions are in pixels. Particles reuse your data, so set every field when you
spawn one. Pass a `ParticleEmitter<Speed>(20, spawn)` after the update block for a steady
stream of 20 a second. Frames stop while there is nothing to move, and with the device's
animations turned off the particles are removed. To draw them yourself, use
`SimulateParticles` for the movement and `DrawParticles` inside a `DrawBehind` or `Canvas`.

## Inspect a transition

Wrap a `SharedTransitionLayout` or `AnimateBounds` example in
`LookaheadAnimationVisualDebugging` from `kiln/foundation/LookaheadAnimationVisualDebug.h`.
The app draws the current and target bounds, a dashed path and a diamond at the current
center. Hatching marks a key with no match; a thick red outline marks multiple matches.

<!-- prelude: auto screen = [] {}; -->
```cpp
LookaheadAnimationVisualDebugging([screen] {
    CustomizedLookaheadAnimationVisualDebugging(Color::Blue(), screen);
}, { .showKeyLabels = true });
```

The inner call overrides the path and border color for `screen`. Omit it to assign colors
by key. Pass a string directly to `RememberSharedContentState` for a readable label; an
already hashed `rt::Key` displays its numeric ID. To change options at runtime, provide
`LocalLookaheadAnimationVisualDebugConfig` with an `std::optional<LookaheadAnimationVisualDebugConfig>`.
A null value disables diagnostics, as does leaving out the wrapper.
