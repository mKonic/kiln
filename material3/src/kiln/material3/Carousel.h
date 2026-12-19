#pragma once

// Carousel (carousel/*.kt): a pager of same-size items that are masked and moved as they scroll
// so they grow and shrink between keylines: multi-browse (large, medium and small items),
// uncontained (full-size items with one cut off at the end) and centred hero (a large item
// between small ones). carouselParallaxScrollEffect gives lazy lists and grids of items of any
// size the look of an uncontained multi-aspect carousel.

#include "kiln/foundation/Border.h"
#include <kiln/Function.h>
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/Pager.h"
#include "kiln/runtime/Saveable.h"
#include "kiln/runtime/State.h"
#include "kiln/runtime/Task.h"
#include "kiln/ui/Modifier.h"

#include <functional>
#include <memory>
#include <optional>

namespace kiln::material3 {

    class CarouselState {
    public:
        // currentItemOffsetFraction: -0.5..0.5, how far from its snapped position the current
        // item starts.
        CarouselState(int currentItem, float currentItemOffsetFraction, kiln::Function<int()> itemCount);
        CarouselState(const CarouselState&) = delete;
        CarouselState& operator=(const CarouselState&) = delete;

        // Saves the current item, offset fraction and item count. A standalone restore uses
        // the saved count until the caller supplies a new provider through the pager.
        static rt::Saver<std::shared_ptr<CarouselState>> Saver();

        // The item closest to its snapped position (observable).
        int CurrentItem() const { return m_Pager.CurrentPage(); }
        bool IsScrollInProgress() const { return m_Pager.IsScrollInProgress(); }
        void ScrollToItem(int item) { m_Pager.ScrollToPage(item, 0); }
        // dispatchRawDelta: scrolls by `delta` px outside a scroll; returns what it used.
        float DispatchRawDelta(float delta) { return m_Pager.ConsumeScrollDelta(delta); }
        // scroll(priority): the same pager session used by carousels' gestures and animations.
        rt::Task<> Scroll(kiln::Function<rt::Task<>(const foundation::ScrollScope&)> block,
                          foundation::MutatePriority priority = foundation::MutatePriority::Default) {
            return m_Pager.Scroll(std::move(block), priority);
        }
        // Animates to the item's own snapped position (items near the ends snap elsewhere),
        // jumping close first when it is far.
        rt::Task<> AnimateScrollToItem(int item, anim::SpecPtr animationSpec = anim::Spring());

        foundation::PagerState& PagerState() { return m_Pager; }
        const foundation::PagerState& PagerState() const { return m_Pager; }

    private:
        foundation::PagerState m_Pager;
    };

    // rememberCarouselState: the current item and its offset survive re-creation; the count is
    // read from itemCount (refreshed every composition).
    std::shared_ptr<CarouselState> RememberCarouselState(int initialItem, kiln::Function<int()> itemCount, rt::Key key = {});
    inline std::shared_ptr<CarouselState> RememberCarouselState(kiln::Function<int()> itemCount, rt::Key key = {}) {
        return RememberCarouselState(0, std::move(itemCount), key);
    }

    // CarouselItemDrawInfo: an item's current size along the scroll axis, the smallest and
    // largest it gets, and the rect (in the item's own bounds) it is masked to. Updated on every
    // scroll: read it while drawing or in a layer, not in composition.
    class CarouselItemDrawInfo {
    public:
        float Size() const { return m_Size.Get(); }
        float MinSize() const { return m_MinSize.Get(); }
        float MaxSize() const { return m_MaxSize.Get(); }
        ui::Rect MaskRect() const { return { m_MaskLeft.Get(), m_MaskTop.Get(), m_MaskRight.Get(), m_MaskBottom.Get() }; }

        // Internal.
        void Set(float size, float minSize, float maxSize, ui::Rect mask);

    private:
        rt::State<float> m_Size{ 0 }, m_MinSize{ 0 }, m_MaxSize{ 0 };
        rt::State<float> m_MaskLeft{ 0 }, m_MaskTop{ 0 }, m_MaskRight{ 0 }, m_MaskBottom{ 0 };
    };

    class CarouselItemScope {
    public:
        explicit CarouselItemScope(std::shared_ptr<CarouselItemDrawInfo> info) : m_Info(std::move(info)) {}
        const CarouselItemDrawInfo& DrawInfo() const { return *m_Info; }
        // Clips to `shape` fitted to the mask (the item's cross-axis size and its mask along the
        // scroll axis); maskBorder draws a border on that same shape.
        ui::Modifier MaskClip(ui::Modifier m, foundation::ShapePtr shape) const;
        ui::Modifier MaskBorder(ui::Modifier m, const foundation::BorderStroke& border, foundation::ShapePtr shape) const;
        // `shape` laid out in the intersection of the mask and the bounds it is drawn at.
        foundation::ShapePtr MaskShape(foundation::ShapePtr shape) const;

    private:
        std::shared_ptr<CarouselItemDrawInfo> m_Info;
    };

    using CarouselContent = kiln::Function<void(const CarouselItemScope&, int itemIndex)>;

    namespace CarouselDefaults {
        inline constexpr ui::Dp MinSmallItemSize{ 40 }, MaxSmallItemSize{ 56 }, ItemSpacing{ 0 };
        inline constexpr foundation::PaddingValues ContentPadding{};
        // One item per fling (PagerSnapDistance.atMost(1)), then snap to it.
        foundation::FlingBehavior singleAdvanceFlingBehavior(CarouselState& state);
        foundation::TargetedFlingBehavior singleAdvanceFlingBehavior(CarouselState& state, anim::SpecPtr snapAnimationSpec);
        // As far as the fling's decay goes, then a snap to the item there.
        foundation::FlingBehavior multiBrowseFlingBehavior(CarouselState& state);
        foundation::TargetedFlingBehavior multiBrowseFlingBehavior(CarouselState& state, std::shared_ptr<const anim::DecaySpec> decayAnimationSpec,
                                                                   anim::SpecPtr snapAnimationSpec = {});
        // A decay that does not snap.
        foundation::FlingBehavior noSnapFlingBehavior();
        foundation::TargetedFlingBehavior targetedNoSnapFlingBehavior();
    }

    struct CarouselOptions {
        ui::Dp itemSpacing = CarouselDefaults::ItemSpacing;
        foundation::FlingBehavior flingBehavior;   // null: the carousel's default
        bool userScrollEnabled = true;
        // Main-axis padding is applied by the keylines (inside the mask); cross-axis by the pager.
        foundation::PaddingValues contentPadding = CarouselDefaults::ContentPadding;
    };

    // Large items aim for preferredItemWidth; medium and small ones fill the rest (small between
    // minSmallItemWidth and maxSmallItemWidth). Default fling: singleAdvanceFlingBehavior.
    void HorizontalMultiBrowseCarousel(CarouselState& state, ui::Dp preferredItemWidth, const ui::Modifier& modifier,
                                       CarouselContent content, CarouselOptions options = {},
                                       ui::Dp minSmallItemWidth = CarouselDefaults::MinSmallItemSize,
                                       ui::Dp maxSmallItemWidth = CarouselDefaults::MaxSmallItemSize);
    // Items of itemWidth, with one cut off at the end. Default fling: noSnapFlingBehavior.
    void HorizontalUncontainedCarousel(CarouselState& state, ui::Dp itemWidth, const ui::Modifier& modifier,
                                       CarouselContent content, CarouselOptions options = {});
    // A large item centred between two small ones (start- and end-aligned at the list's ends).
    // preferredItemWidth unset: the large item takes the viewport less the small items.
    void HorizontalCenteredHeroCarousel(CarouselState& state, const ui::Modifier& modifier, CarouselContent content,
                                        CarouselOptions options = {}, std::optional<ui::Dp> preferredItemWidth = std::nullopt,
                                        ui::Dp minSmallItemWidth = CarouselDefaults::MinSmallItemSize,
                                        ui::Dp maxSmallItemWidth = CarouselDefaults::MaxSmallItemSize);

    // --- carouselParallaxScrollEffect ------------------------------------------------------------

    // Where a scrolling container's items are, for carouselParallaxScrollEffect: lazy lists and
    // grids have one below; another layout can give its own.
    class CarouselParallaxScrollEffectLayoutInfoProvider {
    public:
        virtual ~CarouselParallaxScrollEffectLayoutInfoProvider() = default;
        // Both are read while drawing, and observed there.
        virtual ui::Size ViewportSize() const = 0;
        // The item's start and top from the viewport's start (the right in RTL) and top, px;
        // nothing when it isn't laid out. An axis that doesn't scroll is 0.
        virtual std::optional<ui::Offset> GetItemOffset(int index) const = 0;
    };
    std::shared_ptr<CarouselParallaxScrollEffectLayoutInfoProvider> MakeCarouselParallaxScrollEffectLayoutInfoProvider(foundation::LazyListState& state);
    std::shared_ptr<CarouselParallaxScrollEffectLayoutInfoProvider> MakeCarouselParallaxScrollEffectLayoutInfoProvider(foundation::LazyGridState& state);

    // The item at `index` is clipped to `shape` over a part that shrinks as it enters or leaves the
    // viewport, along either axis, and its content moves against the scroll. One larger than the
    // viewport stays whole while it covers it.
    ui::Modifier CarouselParallaxScrollEffect(ui::Modifier m, int index, std::shared_ptr<CarouselParallaxScrollEffectLayoutInfoProvider> layoutInfoProvider,
                                              foundation::ShapePtr shape, std::optional<foundation::BorderStroke> border = std::nullopt);

    namespace internal {
        // calculateMaskRect, calculateTranslation and calculateMainAxisOffset.
        ui::Rect CalculateMaskRect(std::optional<ui::Offset> itemOffset, ui::Size itemSize, ui::Size viewportSize, ui::LayoutDirection layoutDirection);
        ui::Offset CalculateMaskTranslation(std::optional<ui::Offset> itemOffset, ui::Size itemSize, ui::Size viewportSize, ui::LayoutDirection layoutDirection);
        float CalculateMainAxisOffset(int itemOffset, int itemSize, int viewportSize, int beforeContentPadding, bool reverseLayout);
    }

}
