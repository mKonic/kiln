#include "kiln/foundation/CallbackScrolling.h"

#include "kiln/animation/Animatable.h"

#include <cmath>
#include <utility>

namespace kiln::foundation {

    using ui::ModifierNode;

    // --- Flings ---------------------------------------------------------------------------------------

    namespace {
        // Free coroutines: what a coroutine lambda captured would be gone when it goes on.
        rt::Task<float> RunFling(std::shared_ptr<const kiln::Function<bool(FlingRun&)>> onFrame, kiln::Function<float(float)> scrollBy, float velocity) {
            FlingRun run(scrollBy, velocity);
            const std::int64_t start = co_await rt::NextFrame{};
            for (std::int64_t now = start; (*onFrame)(run); now = co_await rt::NextFrame{}, run.At(float(double(now - start) / 1e6))) {}
            co_return run.Left();
        }
        rt::Task<float> RunDecay(DecayPtr decay, kiln::Function<float(float)> scrollBy, float velocity) {
            if (std::abs(velocity) <= 1) co_return velocity;     // DefaultFlingBehavior: too slow to go anywhere
            anim::Animatable a(0.0f);
            float last = 0, left = velocity;
            co_await a.AnimateDecay(velocity, std::move(decay), [&](float value) {
                const float delta = value - last;
                last = value;
                const float consumed = scrollBy(delta);
                left = a.Velocity()[0];
                if (std::abs(delta - consumed) > 0.5f) a.Stop();     // at an end
            });
            co_return left;
        }

        struct SnapBy final : SnapLayoutInfoProvider {
            kiln::Function<float(float, float)> approach;
            kiln::Function<float(float)> snap;
            float CalculateApproachOffset(float velocity, float decayOffset) override { return approach ? approach(velocity, decayOffset) : decayOffset; }
            float CalculateSnapOffset(float velocity) override { return snap ? snap(velocity) : 0; }
        };
    }

    FlingBehavior FlingBy(kiln::Function<bool(FlingRun&)> onFrame) {
        if (!onFrame) return {};
        auto shared = std::make_shared<const kiln::Function<bool(FlingRun&)>>(std::move(onFrame));
        return [shared](kiln::Function<float(float)> scrollBy, float velocity) { return RunFling(shared, std::move(scrollBy), velocity); };
    }
    FlingBehavior FlingDecaying(DecayPtr decay) {
        if (!decay) return {};
        return [decay](kiln::Function<float(float)> scrollBy, float velocity) { return RunDecay(decay, std::move(scrollBy), velocity); };
    }
    std::shared_ptr<SnapLayoutInfoProvider> SnapInfoBy(kiln::Function<float(float, float)> approachOffset, kiln::Function<float(float)> snapOffset) {
        auto s = std::make_shared<SnapBy>();
        s->approach = std::move(approachOffset);
        s->snap = std::move(snapOffset);
        return s;
    }

    // --- The stretch at an end ----------------------------------------------------------------------------

    namespace {
        struct FactoryBy final : OverscrollFactory {
            kiln::Function<std::shared_ptr<OverscrollEffect>()> create;
            std::shared_ptr<OverscrollEffect> CreateOverscrollEffect() const override { return create ? create() : nullptr; }
        };
    }
    std::shared_ptr<OverscrollEffect> StretchOverscroll() { return StretchOverscrollFactory().CreateOverscrollEffect(); }
    std::shared_ptr<const OverscrollFactory> OverscrollFactoryBy(kiln::Function<std::shared_ptr<OverscrollEffect>()> create) {
        auto f = std::make_shared<FactoryBy>();
        f->create = std::move(create);
        return f;
    }
    std::shared_ptr<const OverscrollFactory> StretchOverscrollFactoryOf() { return std::make_shared<StretchOverscrollFactory>(); }
    EdgeEffect& RememberEdgeEffect(rt::Key key) { return rt::Composition::Current()->RememberNew<EdgeEffect>({}, key); }

    // --- Bringing into view --------------------------------------------------------------------------------

    namespace {
        struct SpecBy final : BringIntoViewSpec {
            kiln::Function<float(float, float, float)> distance;
            float CalculateScrollDistance(float offset, float size, float containerSize) const override {
                return distance ? distance(offset, size, containerSize) : DefaultCalculateScrollDistance(offset, size, containerSize);
            }
        };

        struct ResponderParams {
            kiln::Function<void(ui::Rect)> bring;
            kiln::Function<ui::Rect(ui::Rect)> placeAfter;
            bool operator==(const ResponderParams&) const { return false; }     // the newest ones
        };
        struct ResponderNode final : ModifierNode, ui::LayoutModifier, ui::BringIntoViewResponder {
            ResponderParams params;
            explicit ResponderNode(ResponderParams p) : params(std::move(p)) {}
            void OnParamsChanged() {}
            ui::LayoutModifier* AsLayout() override { return this; }
            ui::BringIntoViewResponder* AsBringIntoViewResponder() override { return this; }
            ui::MeasureResult Measure(ui::MeasureScope& scope, ui::Measurable& wrapped, const ui::Constraints& c) override {
                ui::Placeable& p = wrapped.Measure(c);
                return scope.Layout(p.Width(), p.Height(), [&p](ui::PlacementScope& s) { s.Place(p, 0, 0); });
            }
            ui::Rect CalculateRectForParent(ui::Rect r) override { return params.placeAfter ? params.placeAfter(r) : r; }
            void BringChildIntoView(kiln::Function<std::optional<ui::Rect>()> place) override {
                const auto r = place();
                if (r && params.bring) params.bring(*r);
            }
        };
    }
    std::shared_ptr<const BringIntoViewSpec> BringIntoViewSpecBy(kiln::Function<float(float, float, float)> distance) {
        auto s = std::make_shared<SpecBy>();
        s->distance = std::move(distance);
        return s;
    }
    BringIntoViewRequester& RememberBringIntoViewRequester(rt::Key key) { return rt::Composition::Current()->RememberNew<BringIntoViewRequester>({}, key); }
    Modifier BringsIntoView(Modifier m, kiln::Function<void(ui::Rect)> bring, kiln::Function<ui::Rect(ui::Rect)> placeAfter) {
        return m.With<ResponderNode>(ResponderParams{ std::move(bring), std::move(placeAfter) });
    }

    // --- What is kept ready ------------------------------------------------------------------------------------

    namespace {
        struct WindowBy final : LazyLayoutCacheWindow {
            kiln::Function<int(int)> ahead, behind;
            bool resting = true;
            bool IsNonScrollCachingEnabled() const override { return resting; }
            int CalculateAheadWindow(const ui::Density&, int viewport) const override { return ahead ? ahead(viewport) : 0; }
            int CalculateBehindWindow(const ui::Density&, int viewport) const override { return behind ? behind(viewport) : 0; }
        };
    }
    LazyLayoutCacheWindowPtr LazyCacheWindow(ui::Dp ahead, ui::Dp behind, bool whileResting) { return MakeLazyLayoutCacheWindow(ahead, behind, whileResting); }
    LazyLayoutCacheWindowPtr LazyCacheWindowFraction(float ahead, float behind, bool whileResting) { return MakeLazyLayoutCacheWindowFraction(ahead, behind, whileResting); }
    LazyLayoutCacheWindowPtr LazyCacheWindowBy(kiln::Function<int(int)> ahead, kiln::Function<int(int)> behind, bool whileResting) {
        auto w = std::make_shared<WindowBy>();
        w->ahead = std::move(ahead);
        w->behind = std::move(behind);
        w->resting = whileResting;
        return w;
    }

    // --- What a scroll state says ---------------------------------------------------------------------------------

    bool IsScrolling(const ScrollableState& s) { return s.IsScrollInProgress(); }
    bool CanScrollForward(const ScrollableState& s) { return s.CanScrollForward(); }
    bool CanScrollBackward(const ScrollableState& s) { return s.CanScrollBackward(); }
    bool LastScrolledForward(const ScrollableState& s) { return s.LastScrolledForward(); }
    bool LastScrolledBackward(const ScrollableState& s) { return s.LastScrolledBackward(); }
    float ScrollRaw(ScrollableState& s, float pixels) { return s.ConsumeScrollDelta(pixels); }
    void StopScrolling(ScrollableState& s) { s.StopScroll(); }

    void RequestScrollToItem(LazyListState& s, int index, int offset) { s.RequestScrollToItem(index, offset); }
    void RequestScrollToItem(LazyGridState& s, int index, int offset) { s.RequestScrollToItem(index, offset); }
    void RequestScrollToItem(LazyStaggeredGridState& s, int index, int offset) { s.RequestScrollToItem(index, offset); }

    FlingBehavior PagerFlingBy(PagerState& state, kiln::Function<int(const PagerFling&)> targetPage, DecayPtr decay, anim::SpecPtr snap, float threshold) {
        PagerSnapDistance distance = targetPage ? PagerSnapDistance{ [f = std::move(targetPage)](int start, int suggested, float velocity, int size, int spacing) {
            return f({ start, suggested, velocity, size, spacing });
        } } : PagerSnapDistance::AtMost(1);
        if (!decay && !snap) return PagerFlingBehavior(state, std::move(distance), threshold);
        return [fling = PagerFlingBehavior(state, std::move(distance), std::move(decay), std::move(snap), threshold)](kiln::Function<float(float)> scrollBy, float velocity) {
            return fling(std::move(scrollBy), velocity, {});
        };
    }
    ScrollableState& ScrollableOf(PagerState& s) { return s; }
    int PagerTargetPage(const PagerState& s) { return s.TargetPage(); }
    float PagerDistanceTo(const PagerState& s, int page) { return s.GetOffsetDistanceInPages(page); }
    void RequestScrollToPage(PagerState& s, int page, float offsetFraction) { s.RequestScrollToPage(page, offsetFraction); }
    void ScrollToPagePart(PagerState& s, int page, float offsetFraction) { s.ScrollToPage(page, offsetFraction); }

}
