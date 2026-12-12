#include "Check.h"

#include "kiln/graphics/Path.h"

#include "kiln/animation/Animatable.h"

#include <cmath>

using namespace kiln;
using namespace kiln::anim;

TEST(EasingCurves) {
    CHECK(std::abs(FastOutSlowIn().Transform(0.5f) - 0.7743f) < 0.002f);
    CHECK_EQ(FastOutSlowIn().Transform(0.0f), 0.0f);
    CHECK_EQ(FastOutSlowIn().Transform(1.0f), 1.0f);
    CHECK(std::abs(LinearOutSlowIn().Transform(0.5f) - 0.8f) < 0.05f);   // decelerating: well above linear
    CHECK(FastOutLinearIn().Transform(0.5f) < 0.5f);                       // accelerating
}

TEST(SpringSettlesByItsEstimatedDuration) {
    auto spec = Spring(spring::DampingRatioNoBouncy, spring::StiffnessMedium, 0.01f);
    const Vec from{ 0 }, to{ 100 }, v0{ 0 };
    const std::int64_t d = spec->DurationNanos(from, to, v0, 1);
    CHECK(d > 100'000'000 && d < 600'000'000);                       // critically damped 1500: a few hundred ms
    const float atEnd = spec->ValueAt(d, from, to, v0, 1)[0];
    CHECK(std::abs(atEnd - 100) <= 0.011f);                         // within the visibility threshold
    const float half = spec->ValueAt(d / 4, from, to, v0, 1)[0];
    CHECK(half > 0 && half < 100);
    // An underdamped spring overshoots.
    auto bouncy = Spring(spring::DampingRatioHighBouncy, spring::StiffnessLow);
    float peak = 0;
    for (std::int64_t t = 0; t < 2'000'000'000; t += 4'000'000) peak = std::max(peak, bouncy->ValueAt(t, from, to, v0, 1)[0]);
    CHECK(peak > 140);
}

TEST(AnimatableInterruptsAndHonoursScale) {
    rt::Dispatcher d;
    Animatable a(0.0f);
    AnimationResult first{}, second{};
    auto runner = [&](float target, AnimationResult& out) -> rt::Task<> { out = co_await a.AnimateTo(target, Tween(100, 0, Linear())); };
    rt::Job j1 = rt::Launch(d, runner(100, first));
    d.RunFrame(0);
    d.RunFrame(50'000'000);
    CHECK(std::abs(a.Float() - 50) < 0.5f);
    rt::Job j2 = rt::Launch(d, runner(0, second));   // interrupts, starts from 50 at the 50 ms frame
    d.RunFrame(60'000'000);
    CHECK(first.reason == EndReason::Interrupted);
    d.RunFrame(110'000'000);
    CHECK(std::abs(a.Float() - 20) < 0.5f);          // 60 ms of 100 from 50 back to 0
    d.RunFrame(170'000'000);
    CHECK(second.reason == EndReason::Finished);
    CHECK_EQ(a.Float(), 0.0f);

    SetDurationScale(0);
    AnimationResult third{};
    rt::Job j3 = rt::Launch(d, runner(10, third));
    d.RunFrame(200'000'000);
    CHECK(third.reason == EndReason::Finished);
    CHECK_EQ(a.Float(), 10.0f);
    SetDurationScale(1);
}

TEST(AnimatableResetsVelocityAndRunningOnCallerCancellation) {
    rt::Dispatcher d;
    Animatable a(0.f);
    auto tween = [&]() -> rt::Task<> { co_await a.AnimateTo(10.f, Tween(100, 0, Linear())); };
    auto decay = [&]() -> rt::Task<> { co_await a.AnimateDecay(20, std::make_shared<ExponentialDecay>()); };
    auto first = rt::Launch(d, tween());
    d.RunFrame(0);
    d.RunFrame(50'000'000);
    CHECK(a.IsRunning());
    CHECK_NEAR(a.Velocity()[0], 100.f, .01f);

    auto next = rt::Launch(d, decay());
    first.Cancel();
    CHECK(a.IsRunning());
    CHECK_EQ(a.Velocity()[0], 20.f);
    next.Cancel();
    CHECK(!a.IsRunning());
    CHECK_EQ(a.Velocity()[0], 0.f);
    CHECK_NEAR(a.Float(), 5.f, 0.0001f);
    a.UpdateBounds(std::nullopt, Vec{2.f});
    CHECK_EQ(a.Float(), 2.f); // idle clamping works again after cancellation
}

TEST(AnimatableCanBeDestroyedWhileItsJobWaitsForAFrame) {
    rt::Dispatcher d;
    auto a = std::make_unique<Animatable>(2.f);
    auto pending = a->AnimateTo(5.f, Tween(100));
    AnimationResult result{};
    auto wait = [](rt::Task<AnimationResult> task, AnimationResult& result) -> rt::Task<> {
        result = co_await task;
    };
    auto job = rt::Launch(d, wait(std::move(pending), result));
    a.reset();
    d.RunFrame(16'000'000);
    CHECK(job.Done());
    CHECK_EQ(result.reason, EndReason::Interrupted);
    CHECK_EQ(result.endValue[0], 2.f);
}

TEST(AnimatableClampsIdleValuesAndReportsFinalFrameBounds) {
    rt::Dispatcher d;
    Animatable a(5.0f);
    a.UpdateBounds(Vec{-2}, Vec{3});
    CHECK_EQ(a.Float(), 3.f);
    CHECK_EQ(a.Target()[0], 5.f);
    CHECK_THROWS(a.UpdateBounds(Vec{4}, Vec{2}));
    CHECK_EQ((*a.UpperBound())[0], 3.f);

    a.SnapTo(0);
    AnimationResult result{};
    auto animation = [&]() -> rt::Task<> {
        result = co_await a.AnimateTo(10.f, Tween(100, 0, Linear()));
    };
    auto job = rt::Launch(d, animation());
    d.RunFrame(0);
    d.RunFrame(100'000'000); // the final sample is the first sample past the bound
    CHECK(job.Done());
    CHECK_EQ(result.reason, EndReason::BoundReached);
    CHECK_EQ(result.endValue[0], 3.f);
    CHECK_NEAR(result.endVelocity[0], 100.f, .01f);
    CHECK_EQ(a.Velocity()[0], 0.f);
    CHECK(!a.IsRunning());
}

TEST(AnimatableDecayReturnsTheVelocityAtTheReachedBound) {
    rt::Dispatcher d;
    Animatable a(0.f);
    a.UpdateBounds(std::nullopt, Vec{.25f});
    auto spec = std::make_shared<ExponentialDecay>();
    AnimationResult result{};
    auto animation = [&]() -> rt::Task<> { result = co_await a.AnimateDecay(100, spec); };
    auto job = rt::Launch(d, animation());
    d.RunFrame(0);
    d.RunFrame(16'000'000);
    CHECK(job.Done());
    CHECK_EQ(result.reason, EndReason::BoundReached);
    CHECK_EQ(result.endValue[0], .25f);
    CHECK_NEAR(result.endVelocity[0], spec->VelocityAt(16'000'000, 0, 100), .01f);
    CHECK_EQ(a.Velocity()[0], 0.f);
}

#include "kiln/foundation/Animate.h"
#include "kiln/ui/ColorSpace.h"

TEST(OklabRoundTripAndMidpoint) {
    for (std::uint32_t argb : { 0xFF6750A4u, 0xFFFFFFFFu, 0xFF000000u, 0x80123456u }) {
        auto lab = ui::ToOklab(ui::Color(argb));
        CHECK_EQ(ui::FromOklab(lab).argb, argb);
    }
    // White's Oklab lightness is 1 with no chroma.
    auto w = ui::ToOklab(ui::Color(0xFFFFFFFFu));
    CHECK(std::abs(w[1] - 1) < 1e-3f && std::abs(w[2]) < 1e-3f && std::abs(w[3]) < 1e-3f);
}

namespace {
    struct NullNode : rt::TreeNode { void SetChildren(std::vector<rt::TreeNode*>) override {} };
}

TEST(AnimateFloatAsStateFollowsTarget) {
    NullNode root;
    rt::Dispatcher d;
    rt::Composition c(root, d);
    rt::State<float> target(0);
    float seen = -1;
    c.SetContent([&] { seen = foundation::AnimateFloatAsState(target.Get(), Tween(100, 0, Linear())); });
    c.Recompose();
    CHECK_EQ(seen, 0.0f);
    target.Set(10);
    c.Recompose();
    d.RunFrame(0); c.Recompose();
    d.RunFrame(50'000'000); c.Recompose();
    CHECK(std::abs(seen - 5) < 0.1f);
    d.RunFrame(120'000'000); c.Recompose();
    CHECK_EQ(seen, 10.0f);
}

TEST(AnimateAsStateFinishedListenerAndIntTypes) {
    NullNode root;
    rt::Dispatcher d;
    rt::Composition c(root, d);
    rt::State<int> step(0);
    std::vector<ui::IntOffset> finished;
    ui::IntOffset seen{};
    ui::Rect rect{};
    c.SetContent([&] {
        const int s = step.Get();
        seen = foundation::AnimateIntOffsetAsState(ui::IntOffset{ s * 10, 0 }, Tween(100, 0, Linear()),
                                                   [&](ui::IntOffset v) { finished.push_back(v); });
        rect = foundation::AnimateRectAsState(ui::Rect{ 0, 0, float(s * 100), 10 }, Tween(100, 0, Linear()));
    });
    c.Recompose();
    step.Set(1);
    c.Recompose();
    d.RunFrame(0); c.Recompose();
    d.RunFrame(44'000'000); c.Recompose();
    CHECK(seen.x == 4);                            // 4.4 rounds to 4 (IntOffset rounds)
    CHECK(std::abs(rect.right - 44) < 0.5f);
    // Retargeting mid-way: the first animation never finishes, so it reports nothing.
    step.Set(2);
    c.Recompose();
    for (std::int64_t t = 50; t <= 400; t += 16) { d.RunFrame(t * 1'000'000); c.Recompose(); }
    CHECK_EQ(seen.x, 20);
    CHECK_EQ(finished.size(), std::size_t(1));
    CHECK_EQ(finished[0].x, 20);
}

// SingleValueAnimationTest: the consumer reads only the stable holder, not the
// request that changed the label or converter.
TEST(AnimateAsStateReplacementInvalidatesRenderedValue) {
    enum class Change { Label, LabelBeforeTarget, Converter };
    for (const auto change : { Change::Label, Change::LabelBeforeTarget, Change::Converter }) {
        rt::State<int> target(0);
        rt::State<bool> replace(false);
        auto converter = [] { return foundation::VectorConverter<int>{ 1, [](int x) { return Vec{ float(x) }; }, [](const Vec& v) { return int(v[0]); } }; };
        const auto first = converter(), second = converter();
        int rendered = -1, finished = -1, parentRuns = 0;
        NullNode root;
        rt::Dispatcher d;
        rt::Composition c(root, d);
        c.SetContent([&] {
            ++parentRuns;
            const bool changed = replace.Get();
            const auto& value = foundation::AnimateValueAsStateRef<int>(target.Get(), change == Change::Converter && changed ? second : first,
                Tween(100, 0, Linear()), [&](int x) { finished = x; }, {}, change != Change::Converter && changed ? "second" : "first");
            const rt::Keys stable(&value);
            c.Child([&] { rendered = value.Value(); }, {}, &stable);
        });
        c.Recompose();
        CHECK_EQ(rendered, 0);
        replace.Set(true);
        if (change == Change::LabelBeforeTarget) {
            c.Recompose();
            d.RunFrame(0); c.Recompose();
            d.RunFrame(16'000'000); c.Recompose();
            CHECK_EQ(finished, -1);
        }
        target.Set(100);
        c.Recompose();
        for (int i = 2; i <= 12; ++i) { d.RunFrame(i * 16'000'000LL); c.Recompose(); }
        CHECK_EQ(finished, 100);
        CHECK_EQ(rendered, 100);
        CHECK_EQ(parentRuns, change == Change::LabelBeforeTarget ? 3 : 2);
    }
}

TEST(AnimateAsStateUsesInterruptedSpecAndConvertsCurrentValueOnReplacement) {
    rt::State<int> target(0);
    const foundation::VectorConverter<int> doubled{ 1, [](int x) { return Vec{ float(x * 2) }; }, [](const Vec& v) { return int(v[0] / 2); } };
    for (bool label : { false, true }) {
        target.Set(0);
        int seen = -1;
        NullNode root;
        rt::Dispatcher d;
        rt::Composition c(root, d);
        c.SetContent([&] {
            const int x = target.Get();
            auto spec = InterruptionAware(Tween(1000, 0, Linear()), Tween(100, 0, Linear()));
            if (label) seen = foundation::AnimateIntAsState(x, spec, {}, {}, x == 200 ? "second" : "first");
            else seen = foundation::AnimateValueAsState(x, x == 200 ? doubled : foundation::converters::Int(), spec);
        });
        c.Recompose();
        target.Set(100); c.Recompose();
        d.RunFrame(0); c.Recompose();
        d.RunFrame(500'000'000); c.Recompose();
        CHECK_EQ(seen, 50);
        target.Set(200); c.Recompose();
        d.RunFrame(516'000'000); c.Recompose();
        CHECK_EQ(seen, 50);
        d.RunFrame(566'000'000); c.Recompose();
        CHECK_EQ(seen, 125);
        d.RunFrame(616'000'000); c.Recompose();
        CHECK_EQ(seen, 200);
    }
}

TEST(InterruptionAwareSpecPicksItsInterruptionSpec) {
    rt::Dispatcher d;
    Animatable a(0.0f);
    // Normally a 1 s linear tween; once interrupted, a 100 ms one.
    auto spec = InterruptionAware(Tween(1000, 0, Linear()), Tween(100, 0, Linear()));
    auto first = rt::Launch(d, [](Animatable& an, SpecPtr sp) -> rt::Task<> { co_await an.AnimateTo(Vec{ 100, 0, 0, 0 }, sp); }(a, spec));
    d.RunFrame(0);
    d.RunFrame(100'000'000);
    CHECK(std::abs(a.Float() - 10) < 0.5f);       // the normal spec
    auto second = rt::Launch(d, [](Animatable& an, SpecPtr sp) -> rt::Task<> { co_await an.AnimateTo(Vec{ 0, 0, 0, 0 }, sp); }(a, spec));
    d.RunFrame(200'000'000);
    d.RunFrame(300'000'000);
    CHECK(std::abs(a.Float()) < 0.01f);          // done within the short interruption spec
}

TEST(ArcAndSplineKeyframes) {
    // ArcBelow from (0, 0) to (100, 100): a quarter circle around (100, 0); halfway is at 45 degrees.
    auto arc = ArcAnimation(ArcMode::Below, 1000, 0, Linear());
    const Vec from{ 0, 0, 0, 0 }, to{ 100, 100, 0, 0 };
    const Vec mid = arc->ValueAt(500'000'000, from, to, {}, 2);
    CHECK(std::abs(mid[0] - 29.29f) < 0.3f);
    CHECK(std::abs(mid[1] - 70.71f) < 0.3f);
    CHECK(arc->ValueAt(0, from, to, {}, 2) == from);
    CHECK(arc->ValueAt(1'000'000'000, from, to, {}, 2) == to);
    // The arc moves at a steady speed along its length (quarter circle of radius 100 in 1 s).
    const Vec v = arc->VelocityAt(500'000'000, from, to, {}, 2);
    CHECK(std::abs(std::hypot(v[0], v[1]) - 157.08f) < 1.0f);
    // A one-component arc still runs (the pair is padded).
    CHECK(std::abs(arc->ValueAt(500'000'000, Vec{ 0, 0, 0, 0 }, Vec{ 10, 0, 0, 0 }, {}, 1)[0] - 5) < 0.01f);

    // keyframesWithSpline 0 -> 100 (at 500 ms) -> 0: flat at the peak, a cubic on the way down.
    auto spline = KeyframesWithSpline(1000, { Keyframe{ 500, Vec{ 100, 0, 0, 0 } } });
    const Vec zero{ 0, 0, 0, 0 };
    CHECK_EQ(spline->ValueAt(500'000'000, zero, zero, {}, 1)[0], 100.0f);
    CHECK(std::abs(spline->ValueAt(750'000'000, zero, zero, {}, 1)[0] - 62.5f) < 0.01f);
    CHECK(std::abs(spline->VelocityAt(500'000'000, zero, zero, {}, 1)[0]) < 0.01f);
    // Plain keyframes stay straight.
    auto straight = Keyframes(1000, { Keyframe{ 500, Vec{ 100, 0, 0, 0 } } });
    CHECK(std::abs(straight->ValueAt(750'000'000, zero, zero, {}, 1)[0] - 50) < 0.01f);
}

TEST(CssEasingsAndBounce) {
    using namespace kiln::anim::easing;
    CHECK(std::abs(EaseInOut().Transform(0.5f) - 0.5f) < 1e-3f);           // symmetric
    CHECK(EaseInBack().Transform(0.2f) < 0);                                // anticipates below 0
    CHECK(EaseOutBack().Transform(0.6f) > 1);                               // overshoots
    CHECK(std::abs(EaseOutBounce().Transform(1) - 1) < 1e-6f);
    CHECK(std::abs(EaseOutBounce().Transform(1 / 2.75f) - 1) < 1e-4f);     // first bounce touches 1
    CHECK_EQ(EaseInElastic().Transform(0), 0.0f);
}

TEST(PathEasingFollowsThePath) {
    kiln::gfx::Path p;
    p.MoveTo(0, 0);
    p.LineTo(0.5f, 0.8f);
    p.LineTo(1, 1);
    const auto e = kiln::anim::PathEasing(p);
    CHECK(std::abs(e.Transform(0.25f) - 0.4f) < 1e-3f);
    CHECK(std::abs(e.Transform(0.75f) - 0.9f) < 1e-3f);
}

TEST(InfiniteReverseRunsTimeBackwards) {
    // Reverse mirrors time (E(1 - x)), not the endpoints (1 - E(x)).
    auto spec = kiln::anim::InfiniteRepeatable(kiln::anim::Tween(100, 0, kiln::anim::easing::EaseInQuad()), kiln::anim::RepeatMode::Reverse);
    const float at125 = spec->ValueAt(125'000'000, {}, { 1, 0, 0, 0 }, {}, 1)[0];
    CHECK(std::abs(at125 - kiln::anim::easing::EaseInQuad().Transform(0.75f)) < 1e-4f);
    // A Delay start offset holds the first frame.
    auto delayed = kiln::anim::InfiniteRepeatable(kiln::anim::Tween(100, 0, kiln::anim::Linear()), kiln::anim::RepeatMode::Restart,
                                                  kiln::anim::StartOffset(50));
    CHECK_EQ(delayed->ValueAt(30'000'000, {}, { 1, 0, 0, 0 }, {}, 1)[0], 0.0f);
}
