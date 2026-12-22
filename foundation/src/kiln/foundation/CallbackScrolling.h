#pragma once

// How things scroll, as callbacks and values, for languages without C++'s classes and coroutines (the C API,
// kiln++ and Rust): flings, snapping, the stretch at an end and what is brought into view, each by rules of
// the app's own; what is kept ready beside a list; and what a scroll state says. C++ apps implement
// FlingBehavior, SnapLayoutInfoProvider, OverscrollFactory, BringIntoViewSpec and LazyLayoutCacheWindow.
//
// Distances are px and speeds px a second, along the way it scrolls.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/foundation/BringIntoView.h"
#include "kiln/foundation/CallbackTransition.h"
#include "kiln/foundation/EdgeEffect.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/LazyLayout.h"
#include "kiln/foundation/Overscroll.h"
#include "kiln/foundation/Pager.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Snapping.h"

#include <cstdint>
#include <memory>

namespace kiln::foundation {

    // --- Flings ---------------------------------------------------------------------------------------

    // One fling, from the finger letting go until it rests.
    class FlingRun {
    public:
        KILN_INTERNAL FlingRun(const kiln::Function<float(float)>& scrollBy, float velocity) : m_ScrollBy(scrollBy), m_Velocity(velocity) {}
        // How fast it was let go.
        float StartVelocity() const { return m_Velocity; }
        // Since then: 0 in the first frame.
        float ElapsedMillis() const { return m_Elapsed; }
        // Scrolls on by so much; gives how much of it could be scrolled, less at an end.
        float ScrollBy(float pixels) { return m_ScrollBy(pixels); }
        // The speed that is left, for what is around it and for the stretch at the end. 0 unless it is said.
        void SetVelocityLeft(float velocity) { m_Left = velocity; }
        KILN_INTERNAL void At(float elapsedMillis) { m_Elapsed = elapsedMillis; }
        KILN_INTERNAL float Left() const { return m_Left; }
    private:
        const kiln::Function<float(float)>& m_ScrollBy;
        float m_Velocity, m_Elapsed = 0, m_Left = 0;
    };
    // A fling of your own: `onFrame` runs each frame and scrolls on, until it says false.
    FlingBehavior FlingBy(kiln::Function<bool(FlingRun& fling)> onFrame);
    // One that slows down as `decay` says.
    FlingBehavior FlingDecaying(DecayPtr decay);

    // Where a fling comes to rest, for SnapFlingBehavior: how far to go on before snapping, from the speed and
    // how far it would go by itself (unset: that far); and from there, how far the place to rest is.
    std::shared_ptr<SnapLayoutInfoProvider> SnapInfoBy(kiln::Function<float(float velocity, float decayOffset)> approachOffset, kiln::Function<float(float velocity)> snapOffset);

    // --- The stretch at an end ----------------------------------------------------------------------------

    // Android's stretch, for a scrollable, a list or an Overscroll setting.
    std::shared_ptr<OverscrollEffect> StretchOverscroll();
    // What makes the effects of the scrollables below, for LocalOverscrollFactory; null from `create`: none.
    std::shared_ptr<const OverscrollFactory> OverscrollFactoryBy(kiln::Function<std::shared_ptr<OverscrollEffect>()> create);
    std::shared_ptr<const OverscrollFactory> StretchOverscrollFactoryOf();
    // The stretch by itself, to pull, let go and draw it yourself.
    EdgeEffect& RememberEdgeEffect(rt::Key key = {});

    // --- Bringing into view --------------------------------------------------------------------------------

    // How far to scroll to show something: from where it starts in the container, its size and the
    // container's. Asked each frame until it says 0.
    std::shared_ptr<const BringIntoViewSpec> BringIntoViewSpecBy(kiln::Function<float(float offset, float size, float containerSize)> distance);
    // Asks for the element that is given it (its bring_into_view_requester setting) to be seen.
    BringIntoViewRequester& RememberBringIntoViewRequester(rt::Key key = {});
    // A container of your own that moves what is inside it: `bring` when something in it asks to be seen, with
    // where that is, px in the container; `placeAfter` says where it will be then, for the containers around this one.
    Modifier BringsIntoView(Modifier m, kiln::Function<void(ui::Rect place)> bring, kiln::Function<ui::Rect(ui::Rect place)> placeAfter = {});

    // --- What is kept ready ------------------------------------------------------------------------------------

    // How far beyond its ends a lazy layout keeps items ready: the way it scrolls, and behind. In dp, in parts of
    // what is visible, or px from the visible length. whileResting: also before the first scroll.
    LazyLayoutCacheWindowPtr LazyCacheWindow(ui::Dp ahead, ui::Dp behind = ui::Dp(0), bool whileResting = true);
    LazyLayoutCacheWindowPtr LazyCacheWindowFraction(float ahead, float behind = 0, bool whileResting = true);
    LazyLayoutCacheWindowPtr LazyCacheWindowBy(kiln::Function<int(int visible)> ahead, kiln::Function<int(int visible)> behind = {}, bool whileResting = true);

    // --- What a scroll state says ---------------------------------------------------------------------------------

    // Content that asks runs again when the answer changes.
    bool IsScrolling(const ScrollableState& state);
    bool CanScrollForward(const ScrollableState& state);
    bool CanScrollBackward(const ScrollableState& state);
    // The way the running scroll goes, or the last one went.
    bool LastScrolledForward(const ScrollableState& state);
    bool LastScrolledBackward(const ScrollableState& state);
    // Moves it at once, outside of any scroll; gives how much of it was used.
    float ScrollRaw(ScrollableState& state, float pixels);
    void StopScrolling(ScrollableState& state);

    // At the next layout the item is first, and stays so by its index though items are put in before it.
    void RequestScrollToItem(LazyListState& state, int index, int offset = 0);
    void RequestScrollToItem(LazyGridState& state, int index, int offset = 0);
    void RequestScrollToItem(LazyStaggeredGridState& state, int index, int offset = 0);

    // A pager's fling onto a page of your choice, from the page it started at and the one it would reach by
    // itself, with the speed and the px a page and the space between them take; for a pager's fling setting.
    // threshold: the part of a page a slow drag must pass to go on.
    struct PagerFling {
        int startPage = 0, suggestedPage = 0;
        float velocity = 0.f;       // px a second
        int pageSize = 0, pageSpacing = 0;
    };
    FlingBehavior PagerFlingBy(PagerState& state, kiln::Function<int(const PagerFling& fling)> targetPage,
                               DecayPtr decay = {}, anim::SpecPtr snap = {}, float threshold = 0.5f);
    ScrollableState& ScrollableOf(PagerState& state);
    // The page it is on its way to.
    int PagerTargetPage(const PagerState& state);
    // How many pages `page` is away from where it is now.
    float PagerDistanceTo(const PagerState& state, int page);
    // To a page and so much of one further, -0.5 to 0.5; at the next layout, or now.
    void RequestScrollToPage(PagerState& state, int page, float offsetFraction = 0);
    void ScrollToPagePart(PagerState& state, int page, float offsetFraction);

}
