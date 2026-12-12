// compose animation's DeferredSharedElementTest, ported on ComposeUiTest (density 1, so upstream's
// px-sized dp are plain dp). Upstream finds the red pixels of a captured "scope" node; here the
// red boxes record where they draw (their rect through the transform they replay under, in a
// draw of the whole tree into no target), unioned per draw: clips and alpha are not counted.
#include "Check.h"

#include "kiln/animation/Easing.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/SharedTransition.h"
#include "kiln/foundation/Transition.h"
#include "kiln/foundation/detail/SharedMutableTransformState.h"
#include "kiln/test/ComposeUiTest.h"

#include <algorithm>
#include <cmath>
#include <optional>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::Color;
using ui::Dp;
using ui::Modifier;

namespace {
    constexpr std::uint64_t A = 1, B = 2;
    struct IRect {
        int left = 0, top = 0, right = 0, bottom = 0;
        int Width() const { return right - left; }
        int Height() const { return bottom - top; }
        bool operator==(const IRect&) const = default;
    };
    // Where the red boxes drew in the last draw (empty: none).
    struct RedInk {
        bool any = false;
        float l = 0, t = 0, r = 0, b = 0;
        void Add(ui::Offset p0, ui::Offset p1) {
            const float x0 = std::min(p0.x, p1.x), x1 = std::max(p0.x, p1.x), y0 = std::min(p0.y, p1.y), y1 = std::max(p0.y, p1.y);
            if (!any) { l = x0; t = y0; r = x1; b = y1; any = true; return; }
            l = std::min(l, x0); t = std::min(t, y0); r = std::max(r, x1); b = std::max(b, y1);
        }
    };
    RedInk& Ink() { static RedInk ink; return ink; }
    // .background(Color.Red), recording its drawn rect.
    Modifier Red(Modifier m) {
        return DrawBehind(std::move(m), [](ui::DrawScope& s) {
            const ui::Size size = s.GetSize();
            s.DrawRect(Color::Red(), {}, size);
            s.Record([size](ui::DrawScope& d) {
                const gfx::Matrix& mx = d.CurrentTransform();
                Ink().Add(mx.Map({ 0, 0 }), mx.Map({ size.width, size.height }));
            });
        });
    }
    struct DeferredRule : ComposeUiTest {
        DeferredRule() { kiln::foundation::detail::TestTimeSource() = [this] { return MainClock().CurrentTime(); }; }
        ~DeferredRule() { kiln::foundation::detail::TestTimeSource() = {}; }
        // getBounds(): the red ink's bounds now, rounded out to pixels.
        IRect Bounds() {
            Ink() = {};
            Owner().Draw(ui::DrawTarget{});
            const RedInk ink = Ink();
            if (!ink.any || ink.r <= ink.l || ink.b <= ink.t) return {};
            const IRect r{ int(std::floor(ink.l + 0.01f)), int(std::floor(ink.t + 0.01f)), int(std::ceil(ink.r - 0.01f)), int(std::ceil(ink.b - 0.01f)) };
            return r;
        }
    };
    using Scope = AnimatedContentTransitionScope;
    ContentTransform Fade(int ms) { return TogetherWith(FadeIn(anim::Tween(ms)), FadeOut(anim::Tween(ms))); }
    std::shared_ptr<MutableContentTransform> Initial(kiln::Function<void(TransformScope&, IntSize)> block) {
        auto m = std::make_shared<MutableContentTransform>();
        m->InitialContentTransform(std::move(block));
        return m;
    }
    // Box(Modifier.size(300).testTag("scope").background(White)) { SharedTransitionLayout { ... } }
    void Scope300(float size, kiln::Function<void(SharedTransitionScope&)> content) {
        SharedTransitionLayout(TestTag(SizeMod(Modifier{}, Dp(size), Dp(size)), "scope"), std::move(content));
    }
    // Box(fillMaxSize) { Box(sharedBounds(...).size(px).background(Red)) }
    void SharedRed(SharedTransitionScope& s, float px, std::optional<SharedContentConfig> config = std::nullopt, Modifier before = {}) {
        auto& scope = *rt::Composition::Current()->Read(LocalAnimatedVisibilityScope);
        Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&s, &scope, px, config, before] {
            auto& st = s.RememberSharedContentState(rt::Key("shared"), config);
            Box(Red(SizeMod(s.SharedBounds(before, st, scope), Dp(px), Dp(px))));
        });
    }
}

TEST(DeferredSharedElementDetachedPreview) {
    DeferredTransitionState<std::uint64_t>* myState = nullptr;
    rt::State<float> previewScale(1);
    DeferredRule rule;
    rule.SetContent([&] {
        Scope300(300, [&](SharedTransitionScope& s) {
            auto& state = rt::Composition::Current()->Remember<std::shared_ptr<DeferredTransitionState<std::uint64_t>>>(
                [] { return std::make_shared<DeferredTransitionState<std::uint64_t>>(B); });
            myState = state.get();
            auto& t = RememberDeferredTransition(*state);
            auto st = state;
            auto& transform = rt::Composition::Current()->Remember<std::shared_ptr<MutableContentTransform>>([&previewScale, st] {
                return Initial([&previewScale, st](TransformScope& ts, IntSize) { if (st->PendingTargetState()) ts.SetScale(previewScale.Get()); });
            });
            auto m = transform;
            DeferredAnimatedContent(t, Modifier{}, [&s](rt::Key k) {
                SharedRed(s, k.value == A ? 100 : 200, SharedTransitionScope::MakeSharedContentConfig(DeferredTransitionBehavior::Static));
            }, [](Scope&) { return Fade(100); }, Alignment::TopStart(), [m](Scope&) { return m; });
        });
    });
    rule.WaitForIdle();
    myState->Defer(A);
    previewScale.Set(0.5f);
    rule.WaitForIdle();
    // Detached: not scaled by its container, still drawn at its 200 x 200.
    CHECK(rule.Bounds() == (IRect{ 0, 0, 200, 200 }));
}

namespace {
    // The attached preview cases: the outgoing content scaled (and moved) by hand.
    struct AttachedCase {
        DeferredTransitionState<std::uint64_t>* state = nullptr;
        rt::State<float> previewScale{ 1 };
        rt::State<int> offsetX{ 0 }, offsetY{ 0 };
        TransformOrigin origin{ 0.5f, 0.5f };
        void Compose(SharedTransitionScope& s, int fadeMs, float sizeA, float sizeB, Modifier sharedBefore = {}) {
            auto& c = *rt::Composition::Current();
            auto& st = c.Remember<std::shared_ptr<DeferredTransitionState<std::uint64_t>>>([] { return std::make_shared<DeferredTransitionState<std::uint64_t>>(B); });
            state = st.get();
            auto& t = RememberDeferredTransition(*st);
            auto self = this;
            auto stp = st;
            auto& transform = c.Remember<std::shared_ptr<MutableContentTransform>>([self, stp] {
                return Initial([self, stp](TransformScope& ts, IntSize) {
                    if (!stp->PendingTargetState()) return;
                    ts.SetTransformOrigin(self->origin);
                    ts.SetScale(self->previewScale.Get());
                    if (self->offsetX.Get() || self->offsetY.Get()) ts.SetOffset({ self->offsetX.Get(), self->offsetY.Get() });
                });
            });
            auto m = transform;
            DeferredAnimatedContent(t, Modifier{}, [&s, sizeA, sizeB, sharedBefore](rt::Key k) { SharedRed(s, k.value == A ? sizeA : sizeB, std::nullopt, sharedBefore); },
                                    [fadeMs](Scope&) { return Fade(fadeMs); }, Alignment::TopStart(), [m](Scope&) { return m; });
        }
    };
}

TEST(DeferredSharedElementAttachedPreview) {
    AttachedCase k;
    DeferredRule rule;
    rule.SetContent([&] { Scope300(300, [&](SharedTransitionScope& s) { k.Compose(s, 100, 100, 200); }); });
    rule.WaitForIdle();
    k.state->Defer(A);
    k.previewScale.Set(0.5f);
    k.offsetX.Set(10);
    k.offsetY.Set(20);
    rule.WaitForIdle();
    // Scale 0.5 around (150, 150): (75, 75)-(175, 175), then offset (10, 20).
    CHECK(rule.Bounds() == (IRect{ 85, 95, 185, 195 }));
}

TEST(DeferredSharedElementAttachedPreviewWithOffCenterOrigin) {
    AttachedCase k;
    k.origin = TransformOrigin{ 1, 1 };
    DeferredRule rule;
    rule.SetContent([&] { Scope300(300, [&](SharedTransitionScope& s) { k.Compose(s, 100, 100, 200); }); });
    rule.WaitForIdle();
    k.state->Defer(A);
    k.previewScale.Set(0.5f);
    rule.WaitForIdle();
    // Scale 0.5 around (300, 300): (150, 150)-(250, 250).
    CHECK(rule.Bounds() == (IRect{ 150, 150, 250, 250 }));
}

TEST(DeferredSharedElementHandoffPreview) {
    AttachedCase k;
    DeferredRule rule;
    rule.SetContent([&] { Scope300(300, [&](SharedTransitionScope& s) { k.Compose(s, 1000, 100, 200); }); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] {
        k.state->Defer(A);
        k.previewScale.Set(0.5f);
    });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 75, 75, 175, 175 }));
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { k.state->AnimateTo(k.state->PendingTargetState() ? *k.state->PendingTargetState() : k.state->TargetState()); });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    // The hand-off frame: still where the preview put it.
    const IRect handoff = rule.Bounds();
    CHECK(handoff == (IRect{ 75, 75, 175, 175 }));
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const IRect t1 = rule.Bounds();
    CHECK(t1.left < handoff.left && t1.top < handoff.top && t1.left >= 0 && t1.top >= 0);
    rule.MainClock().AdvanceTimeByFrame();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const IRect t3 = rule.Bounds();
    CHECK(t3.left < t1.left && t3.top < t1.top && t3.left >= 0 && t3.top >= 0);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 100, 100 }));
}

TEST(DeferredSharedElementSimpleAttachedPreview) {
    DeferredTransitionState<std::uint64_t>* myState = nullptr;
    DeferredRule rule;
    rule.SetContent([&] {
        Scope300(300, [&](SharedTransitionScope& s) {
            auto& state = rt::Composition::Current()->Remember<std::shared_ptr<DeferredTransitionState<std::uint64_t>>>(
                [] { return std::make_shared<DeferredTransitionState<std::uint64_t>>(B); });
            myState = state.get();
            auto& t = RememberDeferredTransition(*state);
            DeferredAnimatedContent(t, Modifier{}, [&s](rt::Key) { SharedRed(s, 200); });
        });
    });
    rule.WaitForIdle();
    myState->Defer(A);
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 200, 200 }));
}

TEST(DeferredSharedElementAttachedPreviewWithOffset) {
    AttachedCase k;
    DeferredRule rule;
    rule.SetContent([&] { Scope300(400, [&](SharedTransitionScope& s) { k.Compose(s, 100, 100, 100, OffsetMod(Modifier{}, Dp(50), Dp(50))); }); });
    rule.WaitForIdle();
    k.state->Defer(A);
    k.previewScale.Set(0.5f);
    rule.WaitForIdle();
    // (50, 50)-(150, 150) scaled 0.5 around the 400 x 400 parent's centre: (125, 125)-(175, 175).
    CHECK(rule.Bounds() == (IRect{ 125, 125, 175, 175 }));
}

namespace {
    using State = DeferredTransitionState<std::uint64_t>;
    // remember { DeferredTransitionState(initial) }, published through *out.
    State& RememberState(std::uint64_t initial, State** out) {
        auto& st = rt::Composition::Current()->Remember<std::shared_ptr<State>>([initial] { return std::make_shared<State>(initial); });
        if (out) *out = st.get();
        return *st;
    }
    std::shared_ptr<State> RememberStatePtr(std::uint64_t initial, State** out) {
        auto& st = rt::Composition::Current()->Remember<std::shared_ptr<State>>([initial] { return std::make_shared<State>(initial); });
        if (out) *out = st.get();
        return st;
    }
    const AnimatedVisibilityScope& AvScope() { return *rt::Composition::Current()->Read(LocalAnimatedVisibilityScope); }
    Transition<EnterExitState>& ScopeTransition() { return *AvScope().transition; }
    SharedContentConfig Behavior(DeferredTransitionBehavior b) { return SharedTransitionScope::MakeSharedContentConfig(b); }
    std::shared_ptr<MutableContentTransform> Rememberd(kiln::Function<std::shared_ptr<MutableContentTransform>()> make) {
        return rt::Composition::Current()->Remember<std::shared_ptr<MutableContentTransform>>([&] { return make(); });
    }
    bool Near(float a, float b, float delta) { return std::abs(a - b) <= delta; }
    ui::Rect NodeBounds(ComposeUiTest& rule, const std::string& tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; }
}

TEST(DeferredSharedElementHandoffVelocity) {
    State* myState = nullptr;
    rt::State<float> previewScale(1);
    DeferredRule rule;
    rule.SetContent([&] {
        Scope300(300, [&](SharedTransitionScope& s) {
            auto st = RememberStatePtr(B, &myState);
            auto& t = RememberDeferredTransition(*st);
            auto m = Rememberd([&] {
                return Initial([&previewScale, st](TransformScope& ts, IntSize) { if (st->PendingTargetState()) ts.SetScale(previewScale.Get()); });
            });
            DeferredAnimatedContent(t, Modifier{}, [&s](rt::Key k) { SharedRed(s, k.value == A ? 100 : 200); }, [](Scope&) {
                return TogetherWith(FadeIn(anim::Tween(1000)), FadeOut(anim::Spring(1.0f, anim::spring::StiffnessVeryLow)));
            }, Alignment::TopStart(), [m](Scope&) { return m; });
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    const auto simulateGesture = [&](bool fast) {
        rule.RunOnIdle([&] { myState->Defer(A); });
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        const std::vector<float> steps = fast ? std::vector<float>{ 0.9f, 0.7f, 0.5f } : std::vector<float>{ 0.9f, 0.8f, 0.7f, 0.6f, 0.5f };
        for (float v : steps) {
            rule.MainClock().AdvanceTimeByFrame();
            rule.RunOnIdle([&] { previewScale.Set(v); });
            rule.WaitForIdle();
        }
        rule.RunOnIdle([&] { myState->AnimateTo(A); });
        for (int i = 0; i < 3; ++i) rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        return rule.Bounds();
    };
    const IRect slow = simulateGesture(false);
    rule.MainClock().autoAdvance = true;
    rule.RunOnIdle([&] {
        previewScale.Set(1);
        myState->AnimateTo(B);
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    const IRect fast = simulateGesture(true);
    CHECK(fast.Width() < slow.Width() && fast.Height() < slow.Height());
}

TEST(DeferredSharedElementCancelDeferredPhaseDoesNotJumpToIncomingState) {
    State* myState = nullptr;
    rt::State<float> previewScale(1);
    DeferredRule rule;
    rule.SetContent([&] {
        Scope300(300, [&](SharedTransitionScope& s) {
            auto st = RememberStatePtr(A, &myState);
            auto& t = RememberDeferredTransition(*st);
            auto m = Rememberd([&] {
                return Initial([&previewScale, st](TransformScope& ts, IntSize) {
                    if (!st->PendingTargetState()) return;
                    ts.SetTransformOrigin({ 0.5f, 0.5f });
                    ts.SetScale(previewScale.Get());
                });
            });
            DeferredAnimatedContent(t, Modifier{}, [&s](rt::Key k) {
                const bool a = k.value == A;
                Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&s, a] {
                    auto& st2 = s.RememberSharedContentState(rt::Key("shared"));
                    Modifier mm = s.SharedBounds(Modifier{}, st2, AvScope());
                    if (a) mm = TestTag(std::move(mm), "shared");
                    Box(Red(SizeMod(std::move(mm), Dp(200), Dp(200))));
                });
            }, [](Scope& sc) {
                if (sc.targetState.value == B) return TogetherWith(SlideInHorizontally([](int w) { return w; }), FadeOut(anim::Tween(100)));
                return TogetherWith(FadeIn(anim::Tween(100)), SlideOutHorizontally([](int w) { return w; }));
            }, Alignment::TopStart(), [m](Scope&) { return m; });
        });
    });
    rule.WaitForIdle();
    myState->Defer(B);
    previewScale.Set(0.5f);
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    myState->AnimateTo(A);   // cancel
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(NodeBounds(rule, "shared").left < 150);   // not at B's slid-in bounds
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
}

namespace {
    // A at (0, 0), B at (200, 200), both 100 x 100, sliding by half widths; the outgoing
    // content offset by hand when going back to A.
    void SlidingPair(SharedTransitionScope& s, State** out, rt::State<IntOffset>& previewOffset, int ms) {
        auto st = RememberStatePtr(A, out);
        auto& t = RememberDeferredTransition(*st);
        auto m = Rememberd([&previewOffset, st] {
            return Initial([&previewOffset, st](TransformScope& ts, IntSize) { if (st->PendingTargetState() == A) ts.SetOffset(previewOffset.Get()); });
        });
        DeferredAnimatedContent(t, Modifier{}, [&s](rt::Key k) {
            const bool a = k.value == A;
            Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&s, a] {
                auto& st2 = s.RememberSharedContentState(rt::Key("shared"));
                Modifier before = a ? Modifier{} : OffsetMod(Modifier{}, Dp(200), Dp(200));
                Box(Red(SizeMod(s.SharedBounds(before, st2, AvScope()), Dp(100), Dp(100))));
            });
        }, [ms](Scope&) {
            return TogetherWith(SlideInHorizontally([](int w) { return -w / 2; }, anim::Tween(ms)), SlideOutHorizontally([](int w) { return w / 2; }, anim::Tween(ms)));
        }, Alignment::TopStart(), [m](Scope&) { return m; });
    }
}

TEST(DeferredSharedElementInterruptionHandoffNoJump) {
    State* myState = nullptr;
    rt::State<IntOffset> previewOffset(IntOffset{});
    DeferredRule rule;
    rule.SetContent([&] { Scope300(400, [&](SharedTransitionScope& s) { SlidingPair(s, &myState, previewOffset, 2000); }); });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    myState->AnimateTo(B);
    rule.MainClock().AdvanceTimeBy(500);
    rule.WaitForIdle();
    myState->Defer(A);   // back gesture mid-flight
    previewOffset.Set({ 100, 100 });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const IRect during = rule.Bounds();
    myState->AnimateTo(A);
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(rule.Bounds() == during);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
}

namespace {
    // Shared bounds at offset (50, 50), 100 (A) / 200 (B), drawn in place; the outgoing content
    // scaled by hand around its top start.
    void InPlacePair(SharedTransitionScope& s, State** out, rt::State<float>& previewScale, int ms, std::optional<SharedContentConfig> config) {
        auto st = RememberStatePtr(B, out);
        auto& t = RememberDeferredTransition(*st);
        auto m = Rememberd([&previewScale, st] {
            return Initial([&previewScale, st](TransformScope& ts, IntSize) {
                if (!st->PendingTargetState()) return;
                ts.SetTransformOrigin({ 0, 0 });
                ts.SetScale(previewScale.Get());
            });
        });
        DeferredAnimatedContent(t, Modifier{}, [&s, config](rt::Key k) {
            const float px = k.value == A ? 100 : 200;
            Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&s, config, px] {
                auto& st2 = s.RememberSharedContentState(rt::Key("shared"), config);
                Box(Red(SizeMod(s.SharedBounds(OffsetMod(Modifier{}, Dp(50), Dp(50)), st2, AvScope(), std::nullopt, std::nullopt, {}, std::nullopt,
                                               PlaceholderSize::ContentSize(), /*renderInOverlayDuringTransition=*/false),
                                Dp(px), Dp(px))));
            });
        }, [ms](Scope&) { return Fade(ms); }, Alignment::TopStart(), [m](Scope&) { return m; });
    }
}

TEST(DeferredSharedElementDeferredTransitionWithRenderInOverlayFalseScalesWithParent) {
    State* myState = nullptr;
    rt::State<float> previewScale(1);
    DeferredRule rule;
    rule.SetContent([&] { Scope300(300, [&](SharedTransitionScope& s) { InPlacePair(s, &myState, previewScale, 100, Behavior(DeferredTransitionBehavior::Static)); }); });
    rule.WaitForIdle();
    myState->Defer(A);
    previewScale.Set(0.5f);
    rule.WaitForIdle();
    // In place it scales with its container even when Static: (50, 50)-(250, 250) halved.
    CHECK(rule.Bounds() == (IRect{ 25, 25, 125, 125 }));
}

TEST(DeferredSharedElementDeferredHandoffWithRenderInOverlayFalseDoesNotJump) {
    State* myState = nullptr;
    rt::State<float> previewScale(1);
    DeferredRule rule;
    rule.SetContent([&] { Scope300(300, [&](SharedTransitionScope& s) { InPlacePair(s, &myState, previewScale, 1000, std::nullopt); }); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] {
        myState->Defer(A);
        previewScale.Set(0.5f);
    });
    rule.WaitForIdle();
    const IRect handoff = rule.Bounds();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { myState->AnimateTo(A); });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(rule.Bounds() == handoff);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 50, 50, 150, 150 }));
}

TEST(DeferredSharedElementIncomingElementAlignsWithOutgoingWhenRenderingInPlaceAtDeferredHandoff) {
    State* myState = nullptr;
    rt::State<float> previewScale(1);
    DeferredRule rule;
    rule.SetContent([&] {
        SharedTransitionLayout(SizeMod(Modifier{}, Dp(300), Dp(300)), [&](SharedTransitionScope& s) {
            auto st = RememberStatePtr(B, &myState);
            auto& t = RememberDeferredTransition(*st);
            auto m = Rememberd([&previewScale, st] {
                return Initial([&previewScale, st](TransformScope& ts, IntSize) {
                    if (!st->PendingTargetState()) return;
                    ts.SetTransformOrigin({ 0, 0 });
                    ts.SetScale(previewScale.Get());
                });
            });
            DeferredAnimatedContent(t, Modifier{}, [&s](rt::Key k) {
                const bool a = k.value == A;
                Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&s, a] {
                    auto& st2 = s.RememberSharedContentState(rt::Key("shared"));
                    if (a) {
                        Box(SizeMod(TestTag(s.SharedBounds(Modifier{}, st2, AvScope(), std::nullopt, std::nullopt, {}, std::nullopt, PlaceholderSize::ContentSize(), false),
                                            "incoming"), Dp(100), Dp(100)));
                    } else {
                        Box(SizeMod(TestTag(s.SharedBounds(Modifier{}, st2, AvScope()), "outgoing"), Dp(200), Dp(200)));
                    }
                });
            }, [](Scope&) { return Fade(100); }, Alignment::TopStart(), [m](Scope&) { return m; });
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { myState->Defer(A); });
    rule.MainClock().AdvanceTimeByFrame();
    previewScale.Set(0.5f);
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    rule.RunOnIdle([&] { myState->AnimateTo(A); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const ui::Rect incoming = NodeBounds(rule, "incoming");
    CHECK(Near(incoming.Width(), 100, 0.01f));   // half the outgoing 200 at the hand-off
    CHECK(Near(incoming.left, 0, 0.01f) && Near(incoming.top, 0, 0.01f));
}

TEST(DeferredSharedElementDeferredTransitionCancellationDoesNotJump) {
    constexpr std::uint64_t Detail = 10, Main = 11;
    State* myState = nullptr;
    DeferredRule rule;
    rule.SetContent([&] {
        Scope300(300, [&](SharedTransitionScope& s) {
            auto& state = RememberState(Detail, &myState);
            auto& t = RememberDeferredTransition(state);
            auto m = Rememberd([] {
                auto x = std::make_shared<MutableContentTransform>();
                x->InitialContentTransform([](TransformScope& ts, IntSize) { ts.SetOffset({}); });   // detail
                x->TargetContentTransform([](TransformScope& ts, IntSize) { ts.SetOffset({ 50, 0 }); });   // main's parallax
                return x;
            });
            DeferredAnimatedContent(t, Modifier{}, [&s](rt::Key) { SharedRed(s, 100); }, [](Scope&) { return Fade(100); }, Alignment::TopStart(), [m](Scope&) { return m; });
        });
    });
    rule.WaitForIdle();
    myState->Defer(Main);
    rule.WaitForIdle();
    const IRect before = rule.Bounds();
    CHECK_EQ(before.Width(), 100);
    CHECK_EQ(before.left, 0);
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { myState->AnimateTo(Detail); });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK_EQ(rule.Bounds().left, 0);   // not at main's parallax
}

namespace {
    // The nested cases: a 40 x 40 shared element at (20, 60) in A and (60, 100) in B, under
    // `wrap` (an animateEnterExit or a sharedBounds), the outgoing content scaled by hand.
    void NestedCase(State& state, rt::State<float>& scale, bool underSharedBounds, kiln::Function<void(std::uint64_t, const LayoutCoordinates&)> placed = {}) {
        auto& t = RememberDeferredTransition(state);
        SharedTransitionLayout(SizeMod(Modifier{}, Dp(200), Dp(200)), [&t, &scale, underSharedBounds, placed](SharedTransitionScope& s) {
            DeferredAnimatedContent(t, Modifier{}, [&s, underSharedBounds, placed](rt::Key k) {
                const std::uint64_t target = k.value;
                auto inner = [&s, target, placed] {
                    auto& st = s.RememberSharedContentState(rt::Key("shared"));
                    const bool a = target == A;
                    Modifier m = s.SharedElement(OffsetMod(Modifier{}, Dp(a ? 20 : 60), Dp(a ? 60 : 100)), st, AvScope(),
                                                 [](const ui::Rect&, const ui::Rect&) { return anim::Tween(300); });
                    if (placed) m = OnPlaced(std::move(m), [placed, target](const LayoutCoordinates& c) { placed(target, c); });
                    Box(TestTag(SizeMod(std::move(m), Dp(40), Dp(40)), a ? "shared-A" : "shared-B"));
                };
                if (underSharedBounds) {
                    auto& bst = s.RememberSharedContentState(rt::Key("bounds"));
                    Box(s.SharedBounds(FillMax(Modifier{}, Axis::Both), bst, AvScope(), FadeIn(anim::Tween(300)), FadeOut(anim::Tween(300)), {},
                                       ResizeMode::RemeasureToBounds()),
                        Alignment::TopStart(), false, inner);
                } else if (placed) {
                    Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, inner);
                } else {
                    AnimateEnterExit(FillMax(Modifier{}, Axis::Both), [inner] { Box(Modifier{}, Alignment::TopStart(), false, inner); },
                                     FadeIn(anim::Tween(300)), FadeOut(anim::Tween(300)));
                }
            }, [](Scope&) { return TogetherWith(EnterTransition::None(), ExitTransition::None()); }, Alignment::TopStart(), [&scale](Scope&) {
                return Initial([&scale](TransformScope& ts, IntSize) { ts.SetScale(scale.Get()); });
            });
        });
    }
    void CheckNestedHandoff(DeferredRule& rule, State& state, rt::State<float>& scale) {
        rule.WaitForIdle();
        rule.MainClock().autoAdvance = false;
        // Scaled 0.5 around (100, 100): A's (20, 60) 40 x 40 lands at (60, 80) 20 x 20.
        rule.RunOnIdle([&] {
            state.Defer(B);
            scale.Set(0.5f);
        });
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        const ui::Rect da = NodeBounds(rule, "shared-A");
        CHECK(Near(da.left, 60, 1) && Near(da.top, 80, 1) && Near(da.Width(), 20, 1));
        // The hand-off starts from there, not from the unscaled (20, 60) 40 x 40.
        rule.RunOnIdle([&] { state.AnimateTo(B); });
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        const ui::Rect ca = NodeBounds(rule, "shared-A"), cb = NodeBounds(rule, "shared-B");
        CHECK(Near(ca.left, 60, 1) && Near(ca.top, 80, 1) && Near(ca.Width(), 20, 1));
        CHECK(Near(cb.left, 60, 1) && Near(cb.top, 80, 1) && Near(cb.Width(), 20, 1));
    }
}

TEST(DeferredSharedElementNestedUnderAnimateEnterExitPreservesDeferredTransformAtHandoff) {
    State state(A);
    rt::State<float> scale(1);
    DeferredRule rule;
    rule.SetContent([&] { NestedCase(state, scale, false); });
    CheckNestedHandoff(rule, state, scale);
}

TEST(DeferredSharedElementNestedUnderSharedBoundsPreservesDeferredTransformAtHandoff) {
    State state(A);
    rt::State<float> scale(1);
    DeferredRule rule;
    rule.SetContent([&] { NestedCase(state, scale, true); });
    CheckNestedHandoff(rule, state, scale);
}

namespace {
    // setUpIncomingMovableContent: B -> A; the shared element is 100 x 100 at x 100..200 in B
    // and 50 x 50 at 0..50 in A (then "sibling-A"); its red content is movable and composed only
    // in the incoming (or visible) content; it is Static in the deferred phase.
    struct MovableCase {
        State* state = nullptr;
        rt::State<bool> useMutableTransform{ false };
        rt::State<float> previewScale{ 1 };
        bool isTransitionActive = false;
        void Compose() {
            auto self = this;
            auto& c = *rt::Composition::Current();
            auto& movable = c.Remember<std::shared_ptr<rt::MovableContent<>>>([] {
                return std::make_shared<rt::MovableContent<>>(rt::MovableContentOf<>(kiln::Function<void()>([] { Box(Red(FillMax(Modifier{}, Axis::Both))); })));
            });
            auto mv = movable;
            Scope300(300, [self, mv](SharedTransitionScope& s) {
                auto st = RememberStatePtr(B, &self->state);
                auto& t = RememberDeferredTransition(*st);
                self->isTransitionActive = s.IsTransitionActive();
                auto m = Rememberd([self, st] {
                    return Initial([self, st](TransformScope& ts, IntSize) { if (st->PendingTargetState()) ts.SetScale(self->previewScale.Get()); });
                });
                DeferredAnimatedContent(t, Modifier{}, [&s, mv](rt::Key k) {
                    const std::uint64_t target = k.value;
                    auto& sc = ScopeTransition();
                    const EnterExitState now = sc.PendingTargetState().value_or(sc.TargetState());
                    const bool incomingOrVisible = now == EnterExitState::Visible;
                    Row(FillMax(Modifier{}, Axis::Both), [&s, mv, target, incomingOrVisible] {
                        if (target == B) Box(SizeMod(Modifier{}, Dp(100), Dp(100)));
                        auto& st2 = s.RememberSharedContentState(rt::Key("shared"), Behavior(DeferredTransitionBehavior::Static));
                        const float px = target == B ? 100 : 50;
                        Box(SizeMod(s.SharedElement(Modifier{}, st2, AvScope()), Dp(px), Dp(px)), Alignment::TopStart(), false,
                            [mv, incomingOrVisible] { if (incomingOrVisible) (*mv)(); });
                        if (target == A) Box(TestTag(FillMax(Weight(Modifier{}, 1), Axis::Both), "sibling-A"));
                    });
                }, [](Scope&) { return Fade(100); }, Alignment::TopStart(), [self, m](Scope&) -> std::shared_ptr<MutableContentTransform> {
                    return self->useMutableTransform.Get() ? m : nullptr;
                });
            });
        }
    };
}

TEST(DeferredSharedElementDeferredPhaseDoesNotActivateTransitionScope) {
    MovableCase k;
    DeferredRule rule;
    rule.SetContent([&] { k.Compose(); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { k.state->Defer(A); });
    rule.WaitForIdle();
    CHECK(!k.isTransitionActive);   // no mutableTransformSpec
    rule.RunOnIdle([&] {
        k.useMutableTransform.Set(true);
        k.previewScale.Set(0.5f);
    });
    rule.WaitForIdle();
    CHECK(!k.isTransitionActive);   // Static
}

TEST(DeferredSharedElementRendersIncomingMovableContentAtOutgoingBoundsDuringDeferredPhase) {
    MovableCase k;
    DeferredRule rule;
    rule.SetContent([&] { k.Compose(); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { k.state->Defer(A); });
    rule.WaitForIdle();
    // The incoming sibling is laid out beside A's 50 px placeholder already.
    const ui::Rect sibling = NodeBounds(rule, "sibling-A");
    CHECK(Near(sibling.left, 50, 1) && Near(sibling.Width(), 250, 1));
    // The incoming content draws in the overlay at the outgoing B's bounds.
    CHECK(rule.Bounds() == (IRect{ 100, 0, 200, 100 }));
    rule.RunOnIdle([&] {
        k.useMutableTransform.Set(true);
        k.previewScale.Set(0.5f);
    });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 100, 0, 200, 100 }));   // unscaled
    rule.RunOnIdle([&] { k.state->AnimateTo(A); });
    rule.WaitForIdle();
    const ui::Rect after = NodeBounds(rule, "sibling-A");
    CHECK(Near(after.left, 50, 1) && Near(after.Width(), 250, 1));
    CHECK(rule.Bounds() == (IRect{ 0, 0, 50, 50 }));
}

TEST(DeferredSharedElementInterruptionHandoffHoldUntilForwardFinishesAndRepeatNoJump) {
    State* myState = nullptr;
    rt::State<IntOffset> previewOffset(IntOffset{});
    DeferredRule rule;
    rule.SetContent([&] { Scope300(400, [&](SharedTransitionScope& s) { SlidingPair(s, &myState, previewOffset, 300); }); });
    rule.WaitForIdle();
    // A first cycle, so B is disposed.
    rule.RunOnIdle([&] { myState->AnimateTo(B); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] {
        myState->Defer(A);
        previewOffset.Set({ 50, 50 });
    });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { myState->AnimateTo(A); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { previewOffset.Set({}); });
    // Forward, interrupted by the gesture, held until the forward transition ends.
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { myState->AnimateTo(B); });
    rule.MainClock().AdvanceTimeBy(100);
    rule.WaitForIdle();
    rule.RunOnIdle([&] {
        myState->Defer(A);
        previewOffset.Set({ 100, 100 });
    });
    rule.MainClock().AdvanceTimeBy(2000);
    rule.WaitForIdle();
    const IRect held = rule.Bounds();
    CHECK(held == (IRect{ 300, 300, 400, 400 }));
    rule.RunOnIdle([&] { myState->AnimateTo(A); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(rule.Bounds() == held);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 100, 100 }));
}

TEST(DeferredSharedElementVerticalScrollDuringDeferredPhaseAndCancelTracksMfrOffset) {
    State* myState = nullptr;
    ScrollState* scrollState = nullptr;
    rt::State<IntOffset> previewOffset(IntOffset{});
    DeferredRule rule;
    rule.SetContent([&] {
        auto& scroll = RememberScrollState(40);
        scrollState = &scroll;
        Scope300(400, [&](SharedTransitionScope& s) {
            auto st = RememberStatePtr(B, &myState);
            auto& t = RememberDeferredTransition(*st);
            auto m = Rememberd([&previewOffset, st] {
                return Initial([&previewOffset, st](TransformScope& ts, IntSize) { if (st->PendingTargetState() == A) ts.SetOffset(previewOffset.Get()); });
            });
            ScrollState* sp = &scroll;
            DeferredAnimatedContent(t, Modifier{}, [&s, sp](rt::Key k) {
                auto shared = [&s] {
                    auto& st2 = s.RememberSharedContentState(rt::Key("shared"));
                    Box(Red(SizeMod(s.SharedElement(Modifier{}, st2, AvScope()), Dp(100), Dp(100))));
                };
                if (k.value == B) {
                    Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), *sp), [shared] {
                        Spacer(SizeMod(Modifier{}, Dp(200), Dp(200)));
                        shared();
                        Spacer(SizeMod(Modifier{}, Dp(600), Dp(600)));
                    });
                } else {
                    Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, shared);
                }
            }, [](Scope&) { return Fade(300); }, Alignment::TopStart(), [m](Scope&) { return m; });
        });
    });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 160, 100, 260 }));   // 200 - 40
    rule.RunOnIdle([&] {
        myState->Defer(A);
        previewOffset.Set({ 20, 0 });
    });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 20, 160, 120, 260 }));
    rule.RunOnIdle([&] { scrollState->ConsumeScrollDelta(50); });
    rule.WaitForIdle();
    CHECK_EQ(scrollState->Value(), 90);
    CHECK(rule.Bounds() == (IRect{ 20, 110, 120, 210 }));   // follows the scroll
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { myState->AnimateTo(B); });   // cancel
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const IRect onCancel = rule.Bounds();
    CHECK_EQ(onCancel.top, 110);
    CHECK_EQ(onCancel.bottom, 210);
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 110, 100, 210 }));
    // Again, scrolling in the phase, then committed: the delta is not applied twice.
    rule.RunOnIdle([&] {
        myState->Defer(A);
        previewOffset.Set({ 20, 0 });
    });
    rule.WaitForIdle();
    rule.RunOnIdle([&] { scrollState->ConsumeScrollDelta(50); });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 20, 60, 120, 160 }));
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { myState->AnimateTo(A); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 20, 60, 120, 160 }));
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 100, 100 }));
}

namespace {
    // The seeking cases: shared content (bounds or element) of 100 at `aAt` in A and 200 at
    // `bAt` in B; the outgoing content scaled 0.5 (when `scaleOut`), the shared content's
    // progress given by hand.
    void SeekingCase(SharedTransitionScope& s, State** out, rt::State<float>& progress, DeferredTransitionBehavior behavior, bool element, float aAt, float bAt,
                     bool scaleOut, kiln::Function<ContentTransform()> spec) {
        auto st = RememberStatePtr(B, out);
        auto& t = RememberDeferredTransition(*st);
        auto m = Rememberd([&progress, st, scaleOut] {
            auto x = std::make_shared<MutableContentTransform>();
            x->SharedElementProgress([&progress] { return progress.Get(); });
            if (scaleOut) x->InitialContentTransform([st](TransformScope& ts, IntSize) { if (st->PendingTargetState()) ts.SetScale(0.5f); });
            return x;
        });
        DeferredAnimatedContent(t, Modifier{}, [&s, behavior, element, aAt, bAt](rt::Key k) {
            const bool a = k.value == A;
            Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&s, behavior, element, a, aAt, bAt] {
                auto& st2 = s.RememberSharedContentState(rt::Key("shared"), Behavior(behavior));
                const float at = a ? aAt : bAt, px = a ? 100 : 200;
                Modifier before = OffsetMod(Modifier{}, Dp(at), Dp(at));
                Modifier shared = element ? s.SharedElement(before, st2, AvScope()) : s.SharedBounds(before, st2, AvScope());
                Box(Red(SizeMod(std::move(shared), Dp(px), Dp(px))));
            });
        }, [spec](Scope&) { return spec(); }, Alignment::TopStart(), [m](Scope&) { return m; });
    }
}

TEST(DeferredSharedElementDetachedSeekingWithProgress) {
    State* myState = nullptr;
    rt::State<float> progress(0);
    DeferredRule rule;
    rule.SetContent([&] { Scope300(300, [&](SharedTransitionScope& s) { SeekingCase(s, &myState, progress, DeferredTransitionBehavior::SeekToTarget, false, 0, 0, true, [] { return Fade(300); }); }); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] {
        myState->Defer(A);
        progress.Set(0.25f);
    });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 175, 175 }));
    rule.RunOnIdle([&] { progress.Set(0.5f); });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 150, 150 }));   // not compounded
    rule.RunOnIdle([&] { myState->AnimateTo(B); });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 200, 200 }));
    rule.RunOnIdle([&] {
        myState->Defer(A);
        progress.Set(0.5f);
    });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 150, 150 }));
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { myState->AnimateTo(A); });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 150, 150 }));   // the hand-off starts there
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 100, 100 }));
}

TEST(DeferredSharedElementStaticBehaviorIgnoresSharedElementProgress) {
    State* myState = nullptr;
    rt::State<float> progress(0);
    DeferredRule rule;
    rule.SetContent([&] { Scope300(300, [&](SharedTransitionScope& s) { SeekingCase(s, &myState, progress, DeferredTransitionBehavior::Static, false, 0, 0, true, [] { return Fade(300); }); }); });
    rule.WaitForIdle();
    rule.RunOnIdle([&] {
        myState->Defer(A);
        progress.Set(0.5f);
    });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 200, 200 }));
}

TEST(DeferredSharedElementSeekingChangesBothSizeAndPosition) {
    State* myState = nullptr;
    rt::State<float> progress(0);
    DeferredRule rule;
    rule.SetContent([&] { Scope300(300, [&](SharedTransitionScope& s) { SeekingCase(s, &myState, progress, DeferredTransitionBehavior::SeekToTarget, true, 100, 0, true, [] { return Fade(300); }); }); });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 200, 200 }));
    rule.RunOnIdle([&] {
        myState->Defer(A);
        progress.Set(0.25f);
    });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 25, 25, 200, 200 }));
    rule.RunOnIdle([&] { progress.Set(0.5f); });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 50, 50, 200, 200 }));
    rule.RunOnIdle([&] { myState->AnimateTo(B); });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 200, 200 }));
    rule.RunOnIdle([&] {
        myState->Defer(A);
        progress.Set(0.5f);
    });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 50, 50, 200, 200 }));
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { myState->AnimateTo(A); });
    rule.WaitForIdle();
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 50, 50, 200, 200 }));
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 100, 100, 200, 200 }));
}

TEST(DeferredSharedElementDetachedSeekingHandoffVelocity) {
    State* myState = nullptr;
    rt::State<float> progress(0);
    DeferredRule rule;
    rule.SetContent([&] {
        Scope300(300, [&](SharedTransitionScope& s) {
            SeekingCase(s, &myState, progress, DeferredTransitionBehavior::SeekToTarget, false, 50, 0, false, [] {
                return TogetherWith(FadeIn(anim::Tween(1000)), FadeOut(anim::Spring(1.0f, anim::spring::StiffnessVeryLow)));
            });
        });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    const auto simulateSeek = [&](bool fast) {
        rule.RunOnIdle([&] { myState->Defer(A); });
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        const std::vector<float> steps = fast ? std::vector<float>{ 0.1f, 0.3f, 0.5f } : std::vector<float>{ 0.1f, 0.2f, 0.3f, 0.4f, 0.5f };
        for (float p : steps) {
            progress.Set(p);
            rule.MainClock().AdvanceTimeByFrame();
            rule.WaitForIdle();
        }
        rule.RunOnIdle([&] { myState->AnimateTo(A); });
        for (int i = 0; i < 3; ++i) rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        return rule.Bounds();
    };
    const IRect slow = simulateSeek(false);
    rule.MainClock().autoAdvance = true;
    rule.RunOnIdle([&] { myState->AnimateTo(B); });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    progress.Set(0);
    const IRect fast = simulateSeek(true);
    // Further towards A's (50, 50, 150, 150) on every edge.
    CHECK(fast.left > slow.left && fast.top > slow.top && fast.right < slow.right && fast.bottom < slow.bottom);
    rule.MainClock().autoAdvance = true;
}

TEST(DeferredSharedElementInPlaceDeferredScaleUpdateDoesNotDoubleApplyTransform) {
    State state(A);
    rt::State<float> scale(1);
    std::vector<ui::Offset> placed;
    DeferredRule rule;
    rule.SetContent([&] {
        NestedCase(state, scale, false, [&placed](std::uint64_t target, const LayoutCoordinates& c) { if (target == A) placed.push_back(c.PositionInParent()); });
    });
    rule.WaitForIdle();
    rule.MainClock().autoAdvance = false;
    placed.clear();
    rule.RunOnIdle([&] {
        state.Defer(B);
        scale.Set(0.5f);
    });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    // In place in the 0.5 container: placed at (20, 60) locally every pass, scaled once by it.
    CHECK(!placed.empty());
    for (const ui::Offset& p : placed) CHECK(Near(p.x, 20, 1) && Near(p.y, 60, 1));
    const ui::Rect b = NodeBounds(rule, "shared-A");
    CHECK(Near(b.left, 60, 1) && Near(b.top, 80, 1) && Near(b.Width(), 20, 1));
}

namespace {
    using BehaviorMode = DeferredTransitionBehavior;
    void AsymmetricPreview(BehaviorMode exiting, BehaviorMode entering, IRect expected, bool enteringOnly = false) {
        State state(B);
        rt::State<float> progress(0);
        auto gesture = [&](TransformScope& s, IntSize) {
            s.SetOffset(progress.Get() > 0 ? IntOffset{ 80, 80 } : IntOffset{});
            s.SetScale(1 - progress.Get());
        };
        auto transform = Initial(gesture);
        transform->TargetContentTransform(gesture);
        transform->SharedElementProgress([&] { return progress.Get(); });
        DeferredRule rule;
        rule.SetContent([&] {
            Scope300(300, [&](SharedTransitionScope& s) {
                auto& t = RememberDeferredTransition(state);
                auto item = [&](bool leaving) {
                    Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&, leaving, av = AvScope()] {
                        auto& st = s.RememberSharedContentState("shared", Behavior(leaving ? exiting : entering));
                        const Dp at(leaving ? 0 : 100), size(leaving ? 200 : 100);
                        Box(Red(SizeMod(s.SharedElement(OffsetMod({}, at, at), st, av), size, size)));
                    });
                };
                if (enteringOnly) {
                    Box(FillMax({}, Axis::Both), Alignment::TopStart(), false, [&, item] {
                        DeferredAnimatedVisibility<std::uint64_t>(t, [](auto k) { return k == B; }, {}, [item] { item(true); },
                                                                  FadeIn(anim::Tween(1000)), FadeOut(anim::Tween(1000)));
                        DeferredAnimatedVisibility<std::uint64_t>(t, [](auto k) { return k == A; }, {}, [item] { item(false); },
                                                                  FadeIn(anim::Tween(1000)), FadeOut(anim::Tween(1000)), transform->targetTransform);
                    });
                } else {
                    DeferredAnimatedContent(t, {}, [item](rt::Key k) { item(k.value == B); }, [](Scope&) { return Fade(1000); },
                                            Alignment::TopStart(), [transform](Scope&) { return transform; });
                }
            });
        });
        CHECK(rule.Bounds() == (IRect{ 0, 0, 200, 200 }));
        rule.MainClock().autoAdvance = false;
        state.Defer(A);
        progress.Set(.5f);
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        CHECK(rule.Bounds() == expected);
        state.AnimateTo(A);
        rule.MainClock().AdvanceTimeByFrame();
        rule.WaitForIdle();
        const auto handoff = rule.Bounds();
        CHECK_NEAR(handoff.left, expected.left, 5);
        CHECK_NEAR(handoff.top, expected.top, 5);
        CHECK_NEAR(handoff.Width(), expected.Width(), 5);
        CHECK_NEAR(handoff.Height(), expected.Height(), 5);
    }
}

TEST(DeferredSharedElementAsymmetricSeekToTargetExiting) {
    AsymmetricPreview(BehaviorMode::SeekToTarget, BehaviorMode::FollowContainer, { 50, 50, 200, 200 });
}
TEST(DeferredSharedElementAsymmetricFollowContainerExiting) {
    AsymmetricPreview(BehaviorMode::FollowContainer, BehaviorMode::SeekToTarget, { 155, 155, 255, 255 });
}
TEST(DeferredSharedElementAsymmetricStaticExiting) {
    AsymmetricPreview(BehaviorMode::Static, BehaviorMode::FollowContainer, { 0, 0, 200, 200 });
}
TEST(DeferredSharedElementAsymmetricFollowContainerExitingStaticEntering) {
    AsymmetricPreview(BehaviorMode::FollowContainer, BehaviorMode::Static, { 155, 155, 255, 255 });
}
TEST(DeferredSharedElementEnteringOnlyMutableTransformDoesNotJumpAtHandoff) {
    AsymmetricPreview(BehaviorMode::FollowContainer, BehaviorMode::FollowContainer, { 0, 0, 200, 200 }, true);
}

TEST(DeferredSharedElementInterruptedDeferralToUnmatchedStateRemainsVisible) {
    constexpr std::uint64_t C = 3;
    State* deferredState = nullptr;
    DeferredRule rule;
    rule.SetContent([&] {
        Scope300(300, [&](SharedTransitionScope& s) {
            auto& state = RememberState(A, &deferredState);
            auto& t = RememberDeferredTransition(state);
            DeferredAnimatedContent(t, Modifier{}, [&s](rt::Key k) {
                const std::uint64_t target = k.value;
                Box(FillMax(Modifier{}, Axis::Both), Alignment::TopStart(), false, [&s, target] {
                    if (target == C) return;   // no matching shared element
                    const float at = target == B ? 200 : 0;
                    auto& st2 = s.RememberSharedContentState(rt::Key("shared"));
                    Box(Red(SizeMod(s.SharedElement(OffsetMod(Modifier{}, Dp(at), Dp(at)), st2, AvScope()), Dp(100), Dp(100))));
                });
            }, [](Scope&) { return Fade(1000); });
        });
    });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 0, 0, 100, 100 }));
    rule.MainClock().autoAdvance = false;
    rule.RunOnIdle([&] { deferredState->AnimateTo(B); });
    rule.MainClock().AdvanceTimeBy(100);
    rule.WaitForIdle();
    const IRect mid = rule.Bounds();
    CHECK(mid.left >= 1 && mid.left <= 199);
    rule.RunOnIdle([&] { deferredState->Defer(C); });
    rule.MainClock().AdvanceTimeByFrame();
    rule.WaitForIdle();
    const IRect during = rule.Bounds();
    CHECK(!(during == IRect{}) && during.left >= mid.left && during.left <= 199);
    rule.MainClock().AdvanceTimeBy(100);
    rule.WaitForIdle();
    const IRect later = rule.Bounds();
    CHECK(later.left > during.left && later.top > during.top);
    rule.MainClock().autoAdvance = true;
    rule.RunOnIdle([&] { deferredState->AnimateTo(B); });
    rule.WaitForIdle();
    CHECK(rule.Bounds() == (IRect{ 200, 200, 300, 300 }));
}
