#pragma once

// Layouts of an app's own as callbacks and values, for languages without C++'s classes and templates (the C
// API, kiln++ and Rust): measuring with intrinsic sizes, content composed while measuring, lazy layouts,
// and layouts that move to where they are going. C++ has Layout, SubcomposeLayout, LazyLayout and
// ApproachLayout.
//
// Sizes and positions are px. What a callback is given lives until it returns; what was measured also in
// the placing of the same measure.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/animation/Animation.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/CallbackTransition.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/LazyLayout.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Pager.h"
#include "kiln/foundation/Popup.h"
#include "kiln/foundation/Subcompose.h"
#include "kiln/ui/RectCallbacks.h"

#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation {

    // --- Measuring ----------------------------------------------------------------------------------

    // Elements to measure, in order.
    class Measurables {
    public:
        KILN_INTERNAL explicit Measurables(std::vector<Measurable*> items) : m_Items(std::move(items)) {}
        int Count() const { return int(m_Items.size()); }
        Measurable& At(int index) const { return *m_Items.at(std::size_t(index)); }
    private:
        std::vector<Measurable*> m_Items;
    };

    // A layout's rules. The four sizes are how small or big it wants to be when the other side is so long,
    // for parents that ask (a Row as high as its highest child wants); without one it is worked out by
    // measuring.
    struct LayoutRules {
        kiln::Function<MeasureResult(MeasureScope& scope, Measurables& children, Constraints constraints)> measure;
        kiln::Function<int(Measurables& children, int height)> minIntrinsicWidth;
        kiln::Function<int(Measurables& children, int height)> maxIntrinsicWidth;
        kiln::Function<int(Measurables& children, int width)> minIntrinsicHeight;
        kiln::Function<int(Measurables& children, int width)> maxIntrinsicHeight;
    };
    void LayoutBy(const Modifier& modifier, LayoutRules rules, kiln::Function<void()> content, rt::Key key = {});

    // A number the element's parent reads while measuring, by name (kiln_measurable_layout_float): what a
    // layout of your own lets its children say, as Row does with weight.
    Modifier LayoutNumber(Modifier m, std::string name, float value);
    KILN_INTERNAL std::optional<float> LayoutNumberOf(const Measurable& measurable, const std::string& name);

    // Row and Column: the position in the element, px, that lines up with that of its neighbours that say one.
    Modifier AlignByPosition(Modifier m, kiln::Function<int(ui::Placeable& measured)> position);

    // Places it in a layer of its own: turned, faded, scaled. When what `block` reads changes, it is placed
    // again without being measured again.
    void PlaceWithLayer(ui::PlacementScope& scope, ui::Placeable& placeable, int x, int y, kiln::Function<void(GraphicsLayerParams&)> block, float z = 0);

    // --- Content composed while measuring -----------------------------------------------------------

    // SubcomposeLayout: content that depends on the space there is, or on how big something else turned out.
    class SlotScope {
    public:
        KILN_INTERNAL explicit SlotScope(SubcomposeMeasureScope& scope) : m_Scope(&scope) {}
        // The content for `slot`, once for each slot and measure. It keeps its state as long as each measure asks for it.
        Measurables& Compose(rt::Key slot, kiln::Function<void()> content);
    private:
        SubcomposeMeasureScope* m_Scope;
        std::deque<Measurables> m_Slots;
    };
    // Slots composed before a measure needs them, and kept for reuse after.
    class SlotState : public LongLived {
    public:
        KILN_INTERNAL explicit SlotState(int reused) : m_State(MakeSubcomposeSlotReusePolicy(reused)) {}
        // Composes it now; it stays until a measure asks for the slot, or until Drop. Nothing before the layout is there.
        void Prepare(rt::Key slot, kiln::Function<void()> content);
        void Drop(rt::Key slot);
        KILN_INTERNAL SubcomposeLayoutState& State() { return m_State; }
    private:
        SubcomposeLayoutState m_State;
        std::vector<std::pair<rt::Key, SubcomposeLayoutState::PrecomposedSlotHandle>> m_Prepared;
    };
    // reused: how many slots that are not shown any more are kept, to be used for new ones.
    SlotState& RememberSlotState(int reused = 0, rt::Key key = {});
    using SlotMeasure = kiln::Function<MeasureResult(MeasureScope& scope, SlotScope& slots, Constraints constraints)>;
    void SubcomposeBy(const Modifier& modifier, SlotMeasure measure, rt::Key key = {});
    void SubcomposeBy(const Modifier& modifier, SlotState& state, SlotMeasure measure, rt::Key key = {});

    // --- Lazy layouts -------------------------------------------------------------------------------

    // The items of a lazy layout.
    struct LazyItems {
        int count = 0;
        kiln::Function<void(int index)> item;
        kiln::Function<rt::Key(int index)> itemKey;    // what keeps an item's state when it moves; unset: its index
        kiln::Function<int(int index)> contentType;    // items that look alike
    };
    // Composes the items a measure asks for, and no others.
    class LazyMeasure {
    public:
        KILN_INTERNAL explicit LazyMeasure(LazyLayoutMeasureScope& scope) : m_Scope(&scope) {}
        // The elements of an item, usually one. Once for each item and measure.
        Measurables& Compose(int index);
    private:
        LazyLayoutMeasureScope* m_Scope;
        std::deque<std::pair<int, Measurables>> m_Items;
    };
    // What is composed although no measure asks for it.
    class LazyExtras : public LongLived {
    public:
        // Composes an item in idle time, before it is needed, and measures it when `constraints` are given.
        void Prefetch(int index);
        void Prefetch(int index, Constraints constraints);
        // Not needed after all.
        void CancelPrefetch(int index);
        // Items that asked to stay (one with the text field that has the focus): measure these too, wherever they are.
        // Reading them in a measure runs it again when they change.
        int PinnedCount() const { return m_Pinned.Size(); }
        int PinnedIndex(int which) const { return m_Pinned.Items().at(std::size_t(which))->index; }
        KILN_INTERNAL LazyLayoutPrefetchState& State() { return m_State; }
        KILN_INTERNAL LazyLayoutPinnedItemList& Pinned() { return m_Pinned; }
    private:
        void Keep(int index, LazyLayoutPrefetchState::PrefetchHandle handle);
        LazyLayoutPrefetchState m_State;
        LazyLayoutPinnedItemList m_Pinned;
        std::vector<std::pair<int, LazyLayoutPrefetchState::PrefetchHandle>> m_Handles;
    };
    LazyExtras& RememberLazyExtras(rt::Key key = {});
    using LazyMeasurePolicy = kiln::Function<MeasureResult(MeasureScope& scope, LazyMeasure& items, Constraints constraints)>;
    void LazyLayoutBy(const Modifier& modifier, LazyItems items, LazyMeasurePolicy measure, rt::Key key = {});
    void LazyLayoutBy(const Modifier& modifier, LazyItems items, LazyExtras& extras, LazyMeasurePolicy measure, rt::Key key = {});

    // --- On the way to where it is going --------------------------------------------------------------

    // An area that is laid out twice when something changes: first as it will be, then as it is on the way there.
    class LookaheadArea : public LongLived {
    public:
        KILN_INTERNAL explicit LookaheadArea(ui::LookaheadScope& scope) : m_Scope(&scope) {}
        // In a placement: where the element will be in the area, and where it would be put now. Unset while
        // the area is not laid out yet.
        std::optional<Offset> TargetPosition(ui::PlacementScope& scope) const;
        std::optional<Offset> CurrentPosition(ui::PlacementScope& scope) const;
        KILN_INTERNAL ui::LookaheadScope& Scope() const { return *m_Scope; }
    private:
        ui::LookaheadScope* m_Scope;
    };
    void LookaheadLayout(kiln::Function<void(LookaheadArea&)> content, rt::Key key = {});
    // approachLayout: how an element gets from the size and place it had to the ones it will have. While
    // isMeasuring or isPlacing says it is on the way, `measure` decides the size and place it has now.
    struct Approach {
        kiln::Function<bool(ui::IntSize target)> isMeasuring;
        kiln::Function<bool(Offset target)> isPlacing;       // the target in the area
        kiln::Function<MeasureResult(MeasureScope& scope, Measurable& measurable, Constraints constraints, Constraints targetConstraints, ui::IntSize target)> measure;
    };
    Modifier ApproachBy(Modifier m, LookaheadArea& area, Approach approach);
    // Moves to where the layout puts it, and to its size, instead of jumping (as animate_bounds in a shared area).
    Modifier AnimateBoundsIn(Modifier m, LookaheadArea& area, Modifier inner = {}, kiln::Function<anim::SpecPtr(ui::Rect, ui::Rect)> boundsTransform = {},
                             bool animateMotionFrameOfReference = false);

    // An animation whose target is only known while measuring or placing. The first target is where it starts;
    // each gives the value now. One of them moves one kind of value.
    class MovingTarget : public LongLived {
    public:
        float Number(float target, anim::SpecPtr spec = anim::Spring());
        Offset Position(Offset target, anim::SpecPtr spec = anim::Spring());
        ui::IntSize Dimensions(ui::IntSize target, anim::SpecPtr spec = anim::Spring());
        // There, and staying. Without a target yet: true.
        bool IsIdle() const { return !m_Animation || m_Animation->IsIdle(); }
    private:
        anim::DeferredTargetAnimation& Of(int dims);
        std::optional<anim::DeferredTargetAnimation> m_Animation;
        int m_Dims = 0;
    };
    MovingTarget& RememberMovingTarget(rt::Key key = {});

    // --- Where it is on the screen ---------------------------------------------------------------------

    class RectOnScreen {
    public:
        KILN_INTERNAL explicit RectOnScreen(const ui::RelativeLayoutBounds& bounds) : m_Bounds(bounds) {}
        ui::Rect InWindow() const;
        ui::Rect InScreen() const;
        // How much of it is in the window, or in part of the window: 0 to 1.
        float VisibleFraction() const { return m_Bounds.FractionVisibleInWindow(); }
        float VisibleFractionIn(ui::Rect part) const;
        // The parts of it that elements drawn after it cover, in the window.
        int CoveredCount() const { return int(Covers().size()); }
        ui::Rect Covered(int which) const;
    private:
        const std::vector<ui::IntRect>& Covers() const;
        ui::RelativeLayoutBounds m_Bounds;
        mutable std::optional<std::vector<ui::IntRect>> m_Covers;
    };
    // After it moved or changed size: at most once each throttleMillis, and once it has rested for debounceMillis.
    Modifier OnRectChanged(Modifier m, kiln::Function<void(RectOnScreen&)> callback, std::int64_t throttleMillis = 0, std::int64_t debounceMillis = 64);

    // An element's place, for others to know of: it has it by StandsFor, they by OnVisibleWithin.
    class Viewport : public LongLived {
    public:
        // Where it is in the window; unset while it is not laid out. Content that asks runs again when it moves.
        std::optional<ui::Rect> InWindow() const;
        KILN_INTERNAL LayoutBoundsHolder& Holder() { return m_Holder; }
    private:
        LayoutBoundsHolder m_Holder;
    };
    Viewport& RememberViewport(rt::Key key = {});
    Modifier StandsFor(Modifier m, Viewport& viewport);
    // true once at least minFraction of it is inside `viewport` for minDurationMillis, false when that stops.
    Modifier OnVisibleWithin(Modifier m, Viewport& viewport, kiln::Function<void(bool visible)> callback, std::int64_t minDurationMillis = 0, float minFraction = 1.0f);

    // From an element's own space to the window's and the screen's, and back.
    Offset LocalToWindow(const ui::LayoutCoordinates& of, Offset position);
    Offset WindowToLocal(const ui::LayoutCoordinates& of, Offset position);
    Offset LocalToScreen(const ui::LayoutCoordinates& of, Offset position);
    Offset ScreenToLocal(const ui::LayoutCoordinates& of, Offset position);
    IntSize ParentSizeOf(const ui::LayoutCoordinates& of);
    // The layer it is placed in (itself for the outermost), and the outermost of its window.
    ui::LayoutCoordinates ParentOf(const ui::LayoutCoordinates& of);
    ui::LayoutCoordinates RootOf(const ui::LayoutCoordinates& of);

    // Where a popup goes, px in the window: from where what it belongs to is, how big the window and the popup are.
    struct PopupPlace {
        ui::Rect anchor;
        IntSize window, popup;
        bool rtl = false;
    };
    std::shared_ptr<const PopupPositionProvider> PopupPositionBy(kiln::Function<IntOffset(const PopupPlace& place)> position);

    // --- What a lazy list shows ----------------------------------------------------------------------

    // The items a list, grid or pager has on the screen, first to last, as it was last laid out; content that
    // asks runs again when they change. Positions are px from where the content starts: 0 is the start of the
    // first item while nothing is scrolled.
    class ShownItems {
    public:
        struct One {
            int index = 0;
            IntOffset position;
            IntSize size;
            int row = 0, column = 0;
        };
        KILN_INTERNAL ShownItems(std::vector<One> items, const LazyListLayoutInfo& about) : m_Items(std::move(items)), m_About(about) {}
        int Count() const { return int(m_Items.size()); }
        int Index(int which) const { return m_Items.at(std::size_t(which)).index; }      // among all of them
        IntOffset Position(int which) const { return m_Items.at(std::size_t(which)).position; }
        // Along the way it scrolls; across it, a list or pager gives its own size, not the item's.
        IntSize SizeOf(int which) const { return m_Items.at(std::size_t(which)).size; }
        int Row(int which) const { return m_Items.at(std::size_t(which)).row; }          // of a grid
        int Column(int which) const { return m_Items.at(std::size_t(which)).column; }
        int Total() const { return m_About.totalItemsCount; }                            // shown or not
        // What the list shows of its content along the way it scrolls, its padding included.
        int ViewportStart() const { return m_About.viewportStartOffset; }
        int ViewportEnd() const { return m_About.viewportEndOffset; }
        IntSize ViewportSize() const { return m_About.viewportSize; }
        int PaddingBefore() const { return m_About.beforeContentPadding; }
        int PaddingAfter() const { return m_About.afterContentPadding; }
        int Spacing() const { return m_About.mainAxisItemSpacing; }
        bool IsVertical() const { return m_About.orientation == Orientation::Vertical; }
        bool IsReversed() const { return m_About.reverseLayout; }
    private:
        std::vector<One> m_Items;
        LazyListLayoutInfo m_About;
    };
    ShownItems ShownInList(const LazyListState& state);
    ShownItems ShownInGrid(const LazyGridState& state);
    ShownItems ShownInStaggeredGrid(const LazyStaggeredGridState& state);
    ShownItems ShownInPager(const PagerState& state);

}
