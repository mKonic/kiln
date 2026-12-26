#include "kiln/glass/Parts.h"

#include "kiln/animation/Animatable.h"
#include "kiln/foundation/Animate.h"
#include "kiln/foundation/Draggable.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/Focus.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Insets.h"
#include "kiln/foundation/Popup.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/text/BasicText.h"
#include "kiln/ui/ColorSpace.h"
#include "kiln/ui/Locals.h"

#include <algorithm>
#include <cmath>

namespace kiln::glass {

    using namespace kiln::foundation;
    using namespace kiln::ui;

    namespace {

        rt::Composition& Current() { return rt::Composition::Here(); }
        rt::Local<bool> LocalInButtonGroup{ false };
        rt::Local<std::shared_ptr<const kiln::Function<void()>>> LocalCloseMenu{ nullptr };

        // Its job is kept beside `a` and stops with it, so it must not hold what owns them both.
        rt::Task<> To(anim::Animatable* a, float to, anim::SpecPtr spec) { co_await a->AnimateTo(to, std::move(spec)); }
        anim::SpecPtr Bouncy() { return anim::Spring(0.7f, 420.0f, 0.001f); }
        anim::SpecPtr Calm() { return anim::Spring(1.0f, 420.0f, 0.001f); }

        Color Ink() {
            const Color c = Current().Read(LocalGlassContentColor);
            return c.Specified() ? c : GlassContentColor();
        }

        Color Fading(Color c) { return AnimateColorAsState(c, anim::Tween(180)); }

        // A mark or thumb that slides: a flat pill at rest, a drop of clear glass while it is
        // held or on its way.
        struct Drop {
            anim::Animatable at, lift{ 0.0f };
            rt::Job atJob, liftJob;
            bool held = false;
            explicit Drop(float start) : at(start) {}

            static void Lift(const std::shared_ptr<Drop>& d, float to) { d->Lift(to); }
            void Lift(float to) {
                liftJob = rt::Launch(rt::Dispatcher::Main(), To(&lift, to, to > 0 ? anim::Spring(0.75f, 900.0f, 0.001f) : anim::Spring(0.8f, 260.0f, 0.001f)));
            }
            static void Go(const std::shared_ptr<Drop>& d, float to) {
                d->atJob = rt::Launch(rt::Dispatcher::Main(), d->Travel(to));
            }
            void Move(float to) {
                atJob = {};
                at.SnapTo(to);
            }

        private:
            rt::Task<> Travel(float to) {
                if (!held && std::abs(at.Float() - to) > 0.01f) Lift(1);
                co_await at.AnimateTo(to, Bouncy());
                if (!held) Lift(0);
            }
        };
        std::shared_ptr<Drop> RememberDrop(float start) {
            return Current().Remember<std::shared_ptr<Drop>>([&] { return std::make_shared<Drop>(start); });
        }

        // The lifted drop over what was drawn so far, `rest` its size when flat.
        void DrawDrop(DrawScope& d, Rect rest, float lift, float grow, bool dark) {
            if (lift <= 0.01f) return;
            const float px = d.ToPx(Dp(1)), out = grow * px * lift;
            GlassPiece p;
            p.rect = rest.Inflate(out);
            const float r = std::min(p.rect.Width(), p.rect.Height()) / 2;
            p.radii = { r, r, r, r };
            p.presence = std::min(lift, 1.0f);
            GlassLook look = GlassLook::Drop();
            look.edge = Dp(r / px * 0.6f);
            look.bend = 0.45f;
            const GlassOptics o = GlassOpticsFor(look, dark, 0, false, 2 * r, d);
            d.Record([p, o](DrawScope& s) { s.DrawGlass({ p }, o); });
        }

        // The latest of what a control was given, for its gesture handlers.
        template<typename T> std::shared_ptr<T> Latest(T value) {
            auto& slot = Current().Remember<std::shared_ptr<T>>([] { return std::make_shared<T>(); });
            *slot = std::move(value);
            return slot;
        }

        GlassStyle PanelStyle(GlassStyle s) {
            if (!s.look) {
                const auto look = Current().Read(LocalGlassPanelLook);
                s.look = look ? *look : Current().Read(LocalGlassLook).material != GlassMaterial::None ? GlassLook::Of(GlassMaterial::Large)
                                                                                                       : GlassLook::Frosted(IsGlassDark());
            }
            return s;
        }

        Modifier Pressed(Modifier m, std::shared_ptr<MutableInteractionSource> source, Color ink, Dp corner) {
            return DrawBehind(std::move(m), [source, ink, corner](DrawScope& d) {
                if (source->IsPressed() || source->IsFocused()) d.DrawRoundRect(ink.WithAlpha(0.1f), {}, d.GetSize(), std::min(d.ToPx(corner), d.GetSize().MinDimension() / 2));
            });
        }

    }

    void GlassText(const std::string& text, float size, bool bold, Modifier m) {
        TextStyle style(size, Ink());
        if (bold) style.WithWeight(text::FontWeight{ 600 });
        BasicText(text, m, style);
    }

    void GlassButton(kiln::Function<void()> onClick, kiln::Function<void()> content, Modifier m, GlassButtonOptions options) {
        const bool plain = Current().Read(LocalInButtonGroup);
        const auto own = RememberGlassInk(options.style);
        const Color ink = plain ? Ink() : Fading(own->Get());
        const auto source = RememberInteractionSource();
        ClickableOptions click;
        click.enabled = options.enabled;
        click.role = Role::Button;
        click.interactionSource = source;
        click.useLocalIndication = false;
        m = DefaultMinSize(std::move(m), Dp(48), Dp(48));
        m = plain ? Pressed(std::move(m), source, ink, Dp(24)) : Glass(std::move(m), options.style, options.shape, options.enabled ? source : nullptr, own);
        m = Clickable(std::move(m), std::move(onClick), click);
        if (!options.label.empty()) m = Semantics(std::move(m), [label = options.label](SemanticsConfiguration& c) { c.contentDescription = { label }; });
        Box(Padding(std::move(m), Dp(14), Dp(10)), Alignment::Center(), false, [ink, content = std::move(content), enabled = options.enabled] {
            Current().Provide(LocalGlassContentColor, enabled ? ink : ink.WithAlpha(0.38f), content);
        });
    }

    void GlassButtonGroup(kiln::Function<void()> content, Modifier m, GlassStyle style) {
        const auto ink = RememberGlassInk(style);
        Row(Glass(std::move(m), style, CornerShape::Pill(), nullptr, ink), Arrangement::Start(), AlignmentV::CenterVertically(), [ink = Fading(ink->Get()), content = std::move(content)] {
            Current().Provide(LocalInButtonGroup, true, [ink, content] { Current().Provide(LocalGlassContentColor, ink, content); });
        });
    }

    void GlassToolbar(kiln::Function<void()> content, Modifier m, Arrangement arrangement) {
        Row(Padding(GlassGroup(FillMax(std::move(m), Axis::Horizontal)), Dp(16), Dp(8)), arrangement, AlignmentV::CenterVertically(), std::move(content));
    }

    void GlassTabBar(int selected, kiln::Function<void(int)> onSelect, std::vector<GlassTab> tabs, Modifier m, GlassStyle style) {
        const int count = int(tabs.size());
        if (count == 0) return;
        auto& c = Current();
        const auto drop = RememberDrop(float(selected));
        if (!style.look) {
            if (const auto look = c.Read(LocalGlassBarLook)) style.look = look;
            else {
                style.look = c.Read(LocalGlassLook);
                style.look->blur = Dp(std::max(style.look->blur.value, 4.0f));
            }
        }
        const auto own = RememberGlassInk(style);
        const Color ink = Fading(own->Get());
        // Lighter over dark, where the accent itself would sink in.
        const Color accent = Fading(own->Get() == Color::White() ? Lerp(c.Read(LocalGlassAccent), Color::White(), 0.55f) : c.Read(LocalGlassAccent));
        const bool dark = IsGlassDark(), rtl = c.Read(LocalLayoutDirection) == LayoutDirection::Rtl;
        struct Now { int selected = 0, count = 1; bool rtl = false; kiln::Function<void(int)> onSelect; };
        const auto now = Latest(Now{ selected, count, rtl, onSelect });
        c.LaunchedEffect(rt::Keys{ selected }, [drop, selected]() -> rt::Task<> {
            if (drop->at.Target()[0] != float(selected)) Drop::Go(drop, float(selected));
            co_return;
        });
        const auto tabRect = [drop, count, rtl](const DrawScope& d) {
            const float inset = d.ToPx(Dp(4)), w = (d.GetSize().width - 2 * inset) / float(count);
            const float at = rtl ? float(count - 1) - drop->at.Float() : drop->at.Float();
            // Stretched along its way.
            const float off = std::abs(drop->at.Target()[0] - drop->at.Float()), stretch = drop->held ? 0 : std::min(off, 1.0f) * w * 0.12f;
            const float left = inset + at * w - stretch;
            return Rect{ left, inset, left + w + 2 * stretch, d.GetSize().height - inset };
        };
        m = SelectableGroup(Glass(Height(std::move(m), Dp(64)), style, CornerShape::Pill(), nullptr, own));
        struct Handled { std::shared_ptr<Drop> drop; std::shared_ptr<Now> now; };   // read anew: what is remembered moves with the order
        m = foundation::detail::PointerInputWithNewest(std::move(m), rt::Keys(std::string("GlassTabBar")), std::make_shared<Handled>(drop, now), [](PointerInputScope& s) -> rt::Task<> {
            DragCallbacks drag;
            drag.onDragStart = [&s](const PointerInputChange&, const PointerInputChange&, Offset) { const auto handled = foundation::detail::NewestOf<Handled>(s); const auto& drop = handled->drop; drop->held = true; Drop::Lift(drop, 1); };
            drag.onDrag = [&s](const PointerInputChange&, Offset by) {
                const auto handled = foundation::detail::NewestOf<Handled>(s); const auto& drop = handled->drop; const auto& now = handled->now;
                const float w = std::max(float(s.Size().width) / float(now->count), 1.0f);
                drop->Move(std::clamp(drop->at.Float() + by.x / w * (now->rtl ? -1.0f : 1.0f), -0.15f, float(now->count) - 0.85f));
            };
            const auto end = [&s](bool choose) {
                const auto handled = foundation::detail::NewestOf<Handled>(s); const auto& drop = handled->drop; const auto& now = handled->now;
                drop->held = false;
                const int to = std::clamp(int(std::lround(drop->at.Float())), 0, now->count - 1), from = now->selected;
                if (choose && to != from && now->onSelect) now->onSelect(to);
                Drop::Go(drop, float(from));   // the effect above sends it on when the choice is taken
                Drop::Lift(drop, 0);
            };
            drag.onDragEnd = [end](const PointerInputChange&) { end(true); };
            drag.onDragCancel = [end] { end(false); };
            co_await DetectHorizontalDragGestures(s, std::move(drag));
        });
        m = DrawWithContent(std::move(m), [drop, ink, dark, tabRect](ContentDrawScope& d) {
            const Rect r = tabRect(d);
            const float lift = std::clamp(drop->lift.Float(), 0.0f, 1.0f);
            if (lift < 1) d.DrawRoundRect(ink.WithAlpha(0.1f * (1 - lift)), { r.left, r.top }, { r.Width(), r.Height() }, r.Height() / 2);
            d.DrawContent();
            DrawDrop(d, r, drop->lift.Float(), 5, dark);
        });
        Row(Padding(std::move(m), Dp(4)), Arrangement::Start(), AlignmentV::CenterVertically(), [count, selected, now, ink, accent, tabs = std::move(tabs)] {
            for (int i = 0; i < count; ++i) {
                const bool on = i == selected;
                ClickableOptions click;
                click.role = Role::Tab;
                click.useLocalIndication = false;
                const auto source = RememberInteractionSource(rt::Key(i));
                click.interactionSource = source;
                Column(Selectable(Pressed(Weight(FillMax(Modifier{}, Axis::Vertical), 1), source, on ? Color::Transparent() : ink, Dp(28)), on,
                                  [now, i] { if (now->onSelect) now->onSelect(i); }, click),
                       Arrangement::Center(), AlignmentH::CenterHorizontally(), [tab = tabs[std::size_t(i)], tone = on ? accent : ink] {
                    if (tab.icon) tab.icon(tone);
                    Current().Provide(LocalGlassContentColor, tone, [tab] { GlassText(tab.label, 11, true); });
                }, rt::Key(i));
            }
        });
    }

    namespace {
        constexpr float kThumbWidth = 38, kThumbHeight = 24;

        void DrawThumb(DrawScope& d, Rect r, float lift, bool dark) {
            const float flat = 1 - std::clamp(lift, 0.0f, 1.0f), px = d.ToPx(Dp(1));
            if (flat > 0) {
                for (int i = 3; i > 0; --i)   // a soft shadow
                    d.DrawRoundRect(Color::Black().WithAlpha(0.045f * flat), { r.left - float(i) * px, r.top - float(i) * px + px }, { r.Width() + 2 * float(i) * px, r.Height() + 2 * float(i) * px },
                                    r.Height() / 2 + float(i) * px);
            }
            DrawDrop(d, r, lift, 7, dark);
            if (flat > 0) d.DrawRoundRect(Color::White().WithAlpha(flat), { r.left, r.top }, { r.Width(), r.Height() }, r.Height() / 2);
        }
    }

    void GlassSwitch(bool checked, kiln::Function<void(bool)> onCheckedChange, Modifier m, bool enabled) {
        auto& c = Current();
        const auto drop = RememberDrop(checked ? 1.0f : 0.0f);
        const auto source = RememberInteractionSource();
        const Color accent = c.Read(LocalGlassAccent), ink = Ink();
        const bool dark = IsGlassDark(), rtl = c.Read(LocalLayoutDirection) == LayoutDirection::Rtl;
        struct Now { bool checked = false, rtl = false, enabled = true; kiln::Function<void(bool)> onChange; };
        const auto now = Latest(Now{ checked, rtl, enabled, onCheckedChange });
        c.LaunchedEffect(rt::Keys{ checked }, [drop, checked]() -> rt::Task<> {
            if (drop->at.Target()[0] != float(checked)) Drop::Go(drop, checked ? 1.0f : 0.0f);
            co_return;
        });
        const bool pressed = source->IsPressed();
        c.LaunchedEffect(rt::Keys{ pressed }, [drop, pressed]() -> rt::Task<> {
            if (pressed) Drop::Lift(drop, 1);
            else if (!drop->held && !drop->at.IsRunning()) Drop::Lift(drop, 0);
            co_return;
        });
        ClickableOptions click;
        click.enabled = enabled;
        click.role = Role::Switch;
        click.interactionSource = source;
        click.useLocalIndication = false;
        m = Toggleable(SizeMod(std::move(m), Dp(64), Dp(48)), checked, onCheckedChange, click);
        struct Handled { std::shared_ptr<Drop> drop; std::shared_ptr<Now> now; };   // read anew: what is remembered moves with the order
        if (enabled)
            m = foundation::detail::PointerInputWithNewest(std::move(m), rt::Keys(std::string("GlassSwitch")), std::make_shared<Handled>(drop, now), [](PointerInputScope& s) -> rt::Task<> {
                DragCallbacks drag;
                drag.onDragStart = [&s](const PointerInputChange&, const PointerInputChange&, Offset) { const auto handled = foundation::detail::NewestOf<Handled>(s); const auto& drop = handled->drop; drop->held = true; Drop::Lift(drop, 1); };
                drag.onDrag = [&s](const PointerInputChange&, Offset by) {
                    const auto handled = foundation::detail::NewestOf<Handled>(s); const auto& drop = handled->drop; const auto& now = handled->now;
                    drop->Move(std::clamp(drop->at.Float() + by.x / s.GetDensity().ToPx(Dp(64 - kThumbWidth - 4)) * (now->rtl ? -1.0f : 1.0f), 0.0f, 1.0f));
                };
                const auto end = [&s](bool choose) {
                    const auto handled = foundation::detail::NewestOf<Handled>(s); const auto& drop = handled->drop; const auto& now = handled->now;
                    drop->held = false;
                    const bool to = drop->at.Float() > 0.5f, from = now->checked;
                    if (choose && to != from && now->onChange) now->onChange(to);
                    Drop::Go(drop, from ? 1.0f : 0.0f);
                    Drop::Lift(drop, 0);
                };
                drag.onDragEnd = [end](const PointerInputChange&) { end(true); };
                drag.onDragCancel = [end] { end(false); };
                co_await DetectHorizontalDragGestures(s, std::move(drag));
            });
        Canvas(m, [drop, accent, ink, dark, rtl, enabled, source](DrawScope& d) {
            const float px = d.ToPx(Dp(1)), at = drop->at.Float(), h = (kThumbHeight + 4) * px, top = (d.GetSize().height - h) / 2;
            const Color off = ink.WithAlpha(0.2f);
            Color track = Lerp(off, accent, std::clamp(at, 0.0f, 1.0f));
            if (!enabled) track = track.WithAlpha(track.Alpha() * 0.4f);
            d.DrawRoundRect(track, { 0, top }, { d.GetSize().width, h }, h / 2);
            if (source->IsFocused()) d.DrawRoundRect(ink.WithAlpha(0.12f), { 0, top }, { d.GetSize().width, h }, h / 2);
            const float x = 2 * px + (rtl ? 1 - at : at) * (d.GetSize().width - (kThumbWidth + 4) * px);
            DrawThumb(d, { x, top + 2 * px, x + kThumbWidth * px, top + (2 + kThumbHeight) * px }, drop->lift.Float(), dark);
        });
    }

    void GlassSlider(float value, kiln::Function<void(float)> onValueChange, Modifier m, GlassSliderOptions o) {
        auto& c = Current();
        const auto drop = RememberDrop(0);   // only its lift: the thumb is where the value is
        const auto source = RememberInteractionSource();
        const Color accent = c.Read(LocalGlassAccent), ink = Ink();
        const bool dark = IsGlassDark(), rtl = c.Read(LocalLayoutDirection) == LayoutDirection::Rtl;
        const float range = std::max(o.end - o.start, 1e-6f), fraction = std::clamp((value - o.start) / range, 0.0f, 1.0f);
        struct Now { float fraction = 0, start = 0, range = 1; bool rtl = false; kiln::Function<void(float)> onChange; kiln::Function<void()> finished; float drag = 0; };
        const auto current = c.Remember<std::shared_ptr<Now>>([] { return std::make_shared<Now>(); });
        const float drag = current->drag;
        *current = Now{ fraction, o.start, range, rtl, onValueChange, o.onValueChangeFinished, drag };
        m = Semantics(std::move(m), [current, value, o](SemanticsConfiguration& s) {
            if (!o.enabled) s.disabled = true;
            s.progressBarRangeInfo = ProgressBarRangeInfo{ std::clamp(value, o.start, o.end), o.start, o.end, 0 };
            s.setProgress = [current, value, o](float target) {
                target = std::clamp(target, o.start, o.end);
                if (!o.enabled || target == value) return false;
                if (current->onChange) current->onChange(target);
                if (current->finished) current->finished();
                return true;
            };
        });
        if (o.enabled) {
            m = Focusable(std::move(m), Focusability::Always, {}, source);
            m = OnKeyEvent(std::move(m), [current](const KeyEvent& e) {
                const bool up = e.keyCode == keys::DpadRight, down = e.keyCode == keys::DpadLeft;
                if (!up && !down) return false;
                if (e.type == KeyEventType::KeyUp) { if (current->finished) current->finished(); return true; }
                const float to = std::clamp(current->fraction + (up != current->rtl ? 0.01f : -0.01f), 0.0f, 1.0f);
                if (current->onChange) current->onChange(current->start + to * current->range);
                return true;
            });
        }
        m = Height(FillMax(std::move(m), Axis::Horizontal), Dp(48));
        struct Handled { std::shared_ptr<Drop> drop; std::shared_ptr<Now> now; };   // read anew: what is remembered moves with the order
        if (o.enabled)
            m = foundation::detail::PointerInputWithNewest(std::move(m), rt::Keys(std::string("GlassSlider")), std::make_shared<Handled>(drop, current), [](PointerInputScope& s) -> rt::Task<> {
                DragCallbacks drag;
                drag.onDragStart = [&s](const PointerInputChange&, const PointerInputChange&, Offset) {
                    const auto handled = foundation::detail::NewestOf<Handled>(s); const auto& drop = handled->drop; const auto& current = handled->now;
                    drop->held = true;
                    current->drag = current->fraction;
                    Drop::Lift(drop, 1);
                };
                drag.onDrag = [&s](const PointerInputChange&, Offset by) {
                    const auto handled = foundation::detail::NewestOf<Handled>(s); const auto& current = handled->now;
                    const float w = std::max(float(s.Size().width) - s.GetDensity().ToPx(Dp(kThumbWidth)), 1.0f);
                    current->drag += by.x / w * (current->rtl ? -1.0f : 1.0f);
                    if (current->onChange) current->onChange(current->start + std::clamp(current->drag, 0.0f, 1.0f) * current->range);
                };
                const auto end = [&s] {
                    const auto handled = foundation::detail::NewestOf<Handled>(s); const auto& drop = handled->drop; const auto& current = handled->now;
                    drop->held = false;
                    Drop::Lift(drop, 0);
                    if (current->finished) current->finished();
                };
                drag.onDragEnd = [end](const PointerInputChange&) { end(); };
                drag.onDragCancel = end;
                co_await DetectHorizontalDragGestures(s, std::move(drag));
            });
        Canvas(m, [drop, fraction, accent, ink, dark, rtl, source, enabled = o.enabled](DrawScope& d) {
            const float px = d.ToPx(Dp(1)), w = d.GetSize().width, y = d.GetSize().height / 2, h = 6 * px;
            const float x = (rtl ? 1 - fraction : fraction) * (w - kThumbWidth * px), middle = x + kThumbWidth * px / 2;
            d.DrawRoundRect(ink.WithAlpha(source->IsFocused() ? 0.3f : 0.18f), { 0, y - h / 2 }, { w, h }, h / 2);
            d.DrawRoundRect(enabled ? accent : ink.WithAlpha(0.3f), { rtl ? middle : 0, y - h / 2 }, { rtl ? w - middle : middle, h }, h / 2);
            DrawThumb(d, { x, y - kThumbHeight * px / 2, x + kThumbWidth * px, y + kThumbHeight * px / 2 }, drop->lift.Float(), dark);
        });
    }

    namespace {
        // A menu or sheet on its way in or out: 0 closed, 1 open.
        struct Opening {
            anim::Animatable open{ 0.0f };
            rt::State<bool> shown{ false };
            mutable Rect from;   // the anchor, in the menu's space

            static rt::Task<> Run(std::shared_ptr<Opening> s, bool on, anim::SpecPtr spec) {
                if (on) s->shown.Set(true);
                co_await s->open.AnimateTo(on ? 1.0f : 0.0f, std::move(spec));
                if (!on) s->shown.Set(false);
            }
        };
        std::shared_ptr<Opening> RememberOpening(bool on, anim::SpecPtr in, anim::SpecPtr out) {
            auto& c = Current();
            const auto s = c.Remember<std::shared_ptr<Opening>>([] { return std::make_shared<Opening>(); });
            c.LaunchedEffect(rt::Keys{ on }, [s, on, spec = on ? in : out]() -> rt::Task<> {
                if (on || s->shown.Peek()) co_await Opening::Run(s, on, spec);
            });
            return s;
        }

        // Over the anchor, growing down and towards the end where there is room.
        struct MenuPosition final : PopupPositionProvider {
            std::shared_ptr<Opening> opening;
            int margin = 0;
            MenuPosition(std::shared_ptr<Opening> o, int margin) : opening(std::move(o)), margin(margin) {}
            IntOffset CalculatePosition(IntRect a, IntSize window, LayoutDirection dir, IntSize size) const override {
                const bool right = a.left + size.width + margin <= window.width, left = a.right - size.width >= margin;
                const bool start = dir == LayoutDirection::Ltr ? right || !left : !(left || !right);
                int x = start ? a.left : a.right - size.width;
                int y = a.top + size.height + margin <= window.height || a.bottom - size.height < margin ? a.top : a.bottom - size.height;
                x = std::clamp(x, margin, std::max(margin, window.width - size.width - margin));
                y = std::clamp(y, margin, std::max(margin, window.height - size.height - margin));
                opening->from = { float(a.left - x), float(a.top - y), float(a.right - x), float(a.bottom - y) };
                return { x, y };
            }
        };
        float Mix(float a, float b, float t) { return a + (b - a) * t; }
        float Smooth(float from, float to, float x) {
            const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
            return t * t * (3 - 2 * t);
        }
    }

    void GlassMenu(bool expanded, kiln::Function<void()> onDismissRequest, kiln::Function<void()> anchor, kiln::Function<void()> content, Modifier m,
                   GlassMenuOptions o) {
        auto& c = Current();
        const auto opening = RememberOpening(expanded, anim::Spring(0.72f, 380.0f, 0.001f), anim::Spring(0.9f, 520.0f, 0.002f));
        const bool dark = IsGlassDark();
        const float strength = c.Read(LocalGlassStrength);
        o.style = PanelStyle(o.style);
        const GlassLook look = *o.style.look;
        const Density density = c.Read(LocalDensity);
        Box(m, Alignment::TopStart(), false, [=, anchor = std::move(anchor), content = std::move(content)] {
            // The button becomes the menu, so it is gone while that shows.
            Box(GraphicsLayer(Modifier{}, [opening](GraphicsLayerParams& p) { p.alpha = opening->shown.Get() ? 0.0f : 1.0f; }), Alignment::TopStart(), false, anchor);
            if (!opening->shown.Get()) return;
            PopupProperties properties;
            properties.focusable = expanded;
            properties.clippingEnabled = false;
            Popup(std::make_shared<MenuPosition>(opening, density.RoundToPx(Dp(8))), onDismissRequest, properties, [=] {
                auto body = DrawWithContent(Width(Modifier{}, o.width), [opening, o, look, dark, strength](ContentDrawScope& d) {
                    const float t = opening->open.Float();
                    const Size size = d.GetSize();
                    const Rect a = opening->from;
                    GlassPiece p;
                    p.rect = { Mix(a.left, 0, t), Mix(a.top, 0, t), Mix(a.right, size.width, t), Mix(a.bottom, size.height, t) };
                    const float half = std::max(std::min(p.rect.Width(), p.rect.Height()) / 2, 0.0f);
                    const float r = std::clamp(Mix(std::min(a.Width(), a.Height()) / 2, d.ToPx(o.corner), t), 0.0f, half);
                    p.radii = { r, r, r, r };
                    p.tint = o.style.tint.WithAlpha(o.style.tint.Alpha() * 0.86f);
                    const Density density = d;
                    d.Record([p, look, dark, strength, half, density](DrawScope& s) {
                        s.DrawGlass({ p }, GlassOpticsFor(look, dark, strength, s.HighContrastText(), 2 * half, density));
                    });
                    d.Save();
                    d.ClipRect(p.rect, r);
                    d.DrawContent();
                    d.Restore();
                });
                body = GraphicsLayer(std::move(body), [opening](GraphicsLayerParams& p) {
                    p.alpha = Smooth(0.25f, 0.85f, opening->open.Float());
                });
                body = Semantics(std::move(body), [](SemanticsConfiguration& s) { s.paneTitle = "Menu"; });
                const auto close = std::make_shared<const kiln::Function<void()>>(onDismissRequest);
                Current().Provide(LocalCloseMenu, close, [=] {
                    Current().Provide(LocalGlassContentColor, GlassContentColor(o.style), [=] {
                        Column(Padding(VerticalScroll(body, RememberScrollState()), Dp(8)), content);
                    });
                });
            });
        });
    }

    void GlassMenuItem(const std::string& text, kiln::Function<void()> onClick, kiln::Function<void(Color)> icon, bool destructive, bool enabled) {
        const auto close = Current().Read(LocalCloseMenu);
        const Color ink = destructive ? Color(IsGlassDark() ? 0xFFFF7A70u : 0xFFB3140Au) : Ink();
        const Color tone = enabled ? ink : ink.WithAlpha(0.38f);
        const auto source = RememberInteractionSource();
        ClickableOptions click;
        click.enabled = enabled;
        click.role = Role::Button;
        click.interactionSource = source;
        click.useLocalIndication = false;
        const auto m = Clickable(Pressed(DefaultMinSize(FillMax(Modifier{}, Axis::Horizontal), Dp(0), Dp(48)), source, ink, Dp(20)),
                                 [onClick, close] { if (onClick) onClick(); if (close && *close) (*close)(); }, click);
        Row(Padding(m, Dp(14), Dp(10)), Arrangement::SpacedBy(Dp(12)), AlignmentV::CenterVertically(), [icon = std::move(icon), tone, text] {
            if (icon) icon(tone);
            Current().Provide(LocalGlassContentColor, tone, [text] { GlassText(text, 16); });
        });
    }

    void GlassSheet(bool visible, kiln::Function<void()> onDismissRequest, kiln::Function<void()> content, GlassSheetOptions o) {
        auto& c = Current();
        const auto opening = RememberOpening(visible, anim::Spring(0.86f, 320.0f, 0.0005f), Calm());
        struct Pull { anim::Animatable by{ 0.0f }; rt::Job job; int height = 0; kiln::Function<void()> dismiss; };
        const auto pull = c.Remember<std::shared_ptr<Pull>>([] { return std::make_shared<Pull>(); });
        pull->dismiss = onDismissRequest;
        c.LaunchedEffect(rt::Keys{ visible }, [pull, visible]() -> rt::Task<> {
            if (visible) { pull->job = {}; pull->by.SnapTo(0.0f); }
            co_return;
        });
        if (!opening->shown.Get()) return;
        PopupProperties properties;
        properties.focusable = visible;
        properties.dismissOnClickOutside = false;   // the scrim takes those presses
        properties.clippingEnabled = false;         // under the system bars too
        o.style = PanelStyle(o.style);
        Popup(Alignment::TopStart(), {}, onDismissRequest, properties, [=, content = std::move(content)] {
            Box(FillMax(Modifier{}, Axis::Both), Alignment::BottomCenter(), false, [=] {
                auto scrim = DrawBehind(FillMax(Modifier{}, Axis::Both), [opening, amount = o.scrim](DrawScope& d) {
                    d.DrawRect(Color::Black().WithAlpha(amount * std::clamp(opening->open.Float(), 0.0f, 1.0f)), {}, d.GetSize());
                });
                Box(PointerInput(std::move(scrim), rt::Keys{ 0 }, [pull](PointerInputScope& s) -> rt::Task<> {
                    co_await DetectTapGestures(s, { .onTap = [pull](Offset) { if (pull->dismiss) pull->dismiss(); } });
                }));
                auto& drag = RememberDraggableState([pull](float by) {
                    // Up it only gives a little.
                    const float at = pull->by.Float();
                    pull->job = {};
                    pull->by.SnapTo(std::max(at + (at + by < 0 ? by * 0.25f : by), -40.0f));
                });
                DraggableOptions dragging;
                dragging.onDragStopped = [pull](float velocity) {
                    if ((pull->by.Float() > float(pull->height) * 0.35f || velocity > 1800) && velocity > -600 && pull->dismiss) pull->dismiss();
                    else pull->job = rt::Launch(rt::Dispatcher::Main(), To(&pull->by, 0, anim::Spring(0.8f, 380.0f, 0.5f)));
                };
                auto panel = SizeIn(NavigationBarsPadding(Modifier{}), Dp::Unspecified(), Dp::Unspecified(), Dp(640), Dp::Unspecified());
                panel = GraphicsLayer(std::move(panel), [opening, pull](GraphicsLayerParams& p) {
                    p.translationY = (1 - opening->open.Float()) * p.size.height * 1.25f + pull->by.Float();
                });
                panel = Glass(Padding(FillMax(std::move(panel), Axis::Horizontal), Dp(8)), o.style, CornerShape::Rounded(o.corner));
                panel = OnSizeChanged(std::move(panel), [pull](IntSize s) { pull->height = s.height; });
                panel = Draggable(std::move(panel), drag, Orientation::Vertical, dragging);
                panel = Semantics(std::move(panel), [onDismissRequest](SemanticsConfiguration& s) { s.paneTitle = "Sheet"; });
                const Color ink = GlassContentColor(o.style);
                Column(Padding(std::move(panel), Dp(20), Dp(10)), Arrangement::Top(), AlignmentH::CenterHorizontally(), [ink, content] {
                    Box(Background(SizeMod(Modifier{}, Dp(36), Dp(5)), ink.WithAlpha(0.3f), CornerShape::Pill()));
                    Spacer(Height(Modifier{}, Dp(10)));
                    Current().Provide(LocalGlassContentColor, ink, content);
                });
            });
        });
    }

}
