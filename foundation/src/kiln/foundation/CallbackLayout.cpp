#include "kiln/foundation/CallbackLayout.h"

#include "kiln/foundation/AnimateBounds.h"

#include <algorithm>
#include <any>
#include <map>
#include <unordered_map>
#include <utility>

namespace kiln::foundation {


    // --- Measuring ----------------------------------------------------------------------------------

    namespace {
        // The newest rules of a call; the policy is new each time, so changed ones measure again.
        class RulesPolicy final : public ui::MeasurePolicy {
        public:
            explicit RulesPolicy(LayoutRules rules) : m_Rules(std::move(rules)) {}
            using Children = std::span<Measurable* const>;
            MeasureResult Measure(MeasureScope& scope, Children children, const Constraints& c) override {
                if (!m_Rules.measure) return scope.Layout(c.minWidth, c.minHeight);
                Measurables items = Of(children);
                return m_Rules.measure(scope, items, c);
            }
            int MinIntrinsicWidth(MeasureScope& s, Children children, int height) override {
                return m_Rules.minIntrinsicWidth ? Ask(m_Rules.minIntrinsicWidth, children, height) : MeasurePolicy::MinIntrinsicWidth(s, children, height);
            }
            int MaxIntrinsicWidth(MeasureScope& s, Children children, int height) override {
                return m_Rules.maxIntrinsicWidth ? Ask(m_Rules.maxIntrinsicWidth, children, height) : MeasurePolicy::MaxIntrinsicWidth(s, children, height);
            }
            int MinIntrinsicHeight(MeasureScope& s, Children children, int width) override {
                return m_Rules.minIntrinsicHeight ? Ask(m_Rules.minIntrinsicHeight, children, width) : MeasurePolicy::MinIntrinsicHeight(s, children, width);
            }
            int MaxIntrinsicHeight(MeasureScope& s, Children children, int width) override {
                return m_Rules.maxIntrinsicHeight ? Ask(m_Rules.maxIntrinsicHeight, children, width) : MeasurePolicy::MaxIntrinsicHeight(s, children, width);
            }
        private:
            static Measurables Of(Children children) { return Measurables({ children.begin(), children.end() }); }
            static int Ask(const kiln::Function<int(Measurables&, int)>& f, Children children, int other) {
                Measurables items = Of(children);
                return f(items, other);
            }
            LayoutRules m_Rules;
        };

        using Numbers = std::map<std::string, float>;
        struct NumberParams {
            std::string name;
            float value = 0;
            bool operator==(const NumberParams&) const = default;
        };
        struct NumberNode final : ui::ModifierNode, ui::ParentDataModifier {
            NumberParams params;
            explicit NumberNode(NumberParams p) : params(std::move(p)) {}
            void OnParamsChanged() { if (Owner() && Owner()->Parent()) Owner()->Parent()->RequestRemeasure(); }
            ui::ParentDataModifier* AsParentData() override { return this; }
            void ModifyParentData(ui::ParentData& d) const override {
                if (!std::any_cast<Numbers>(&d.extra)) d.extra = Numbers{};
                std::any_cast<Numbers&>(d.extra)[params.name] = params.value;
            }
        };
    }

    void LayoutBy(const Modifier& modifier, LayoutRules rules, kiln::Function<void()> content, rt::Key key) {
        if (!content) content = [] {};
        Layout(modifier, std::make_shared<RulesPolicy>(std::move(rules)), std::move(content), key);
    }

    Modifier LayoutNumber(Modifier m, std::string name, float value) { return m.With<NumberNode>(NumberParams{ std::move(name), value }); }
    std::optional<float> LayoutNumberOf(const Measurable& measurable, const std::string& name) {
        const auto* numbers = std::any_cast<Numbers>(&measurable.GetParentData().extra);
        if (!numbers) return std::nullopt;
        const auto it = numbers->find(name);
        return it == numbers->end() ? std::nullopt : std::optional(it->second);
    }

    Modifier AlignByPosition(Modifier m, kiln::Function<int(ui::Placeable&)> position) { return AlignBy(std::move(m), std::move(position)); }

    void PlaceWithLayer(ui::PlacementScope& scope, ui::Placeable& placeable, int x, int y, kiln::Function<void(GraphicsLayerParams&)> block, float z) {
        GraphicsLayerParams p;
        if (block) block(p);
        scope.PlaceWithLayer(placeable, x, y, PlacementLayer(p), z);
    }

    // --- Content composed while measuring -----------------------------------------------------------

    Measurables& SlotScope::Compose(rt::Key slot, kiln::Function<void()> content) {
        return m_Slots.emplace_back(m_Scope->Subcompose(slot, content ? std::move(content) : kiln::Function<void()>([] {})));
    }
    void SlotState::Prepare(rt::Key slot, kiln::Function<void()> content) {
        Drop(slot);
        m_Prepared.emplace_back(slot, m_State.Precompose(slot, std::move(content)));
    }
    void SlotState::Drop(rt::Key slot) {
        const auto it = std::find_if(m_Prepared.begin(), m_Prepared.end(), [&](const auto& p) { return p.first == slot; });
        if (it == m_Prepared.end()) return;
        auto handle = std::move(it->second);
        m_Prepared.erase(it);
        handle.Dispose();
    }
    SlotState& RememberSlotState(int reused, rt::Key key) { return rt::Composition::Current()->RememberNew<SlotState>(rt::Keys(reused), key, std::max(0, reused)); }

    namespace {
        SubcomposeMeasure Slots(SlotMeasure measure) {
            return [measure = std::move(measure)](SubcomposeMeasureScope& s, const Constraints& c) {
                if (!measure) return s.Layout(c.minWidth, c.minHeight);
                SlotScope slots(s);
                return measure(s, slots, c);
            };
        }
    }
    void SubcomposeBy(const Modifier& modifier, SlotMeasure measure, rt::Key key) { SubcomposeLayout(modifier, Slots(std::move(measure)), key); }
    void SubcomposeBy(const Modifier& modifier, SlotState& state, SlotMeasure measure, rt::Key key) {
        rt::Composition::Current()->Section([&] { SubcomposeLayout(state.State(), modifier, Slots(std::move(measure))); }, key);
    }

    // --- Lazy layouts -------------------------------------------------------------------------------

    Measurables& LazyMeasure::Compose(int index) {
        for (auto& [i, m] : m_Items) if (i == index) return m;
        return m_Items.emplace_back(index, Measurables(m_Scope->Compose(index))).second;
    }

    void LazyExtras::Keep(int index, LazyLayoutPrefetchState::PrefetchHandle handle) {
        CancelPrefetch(index);
        m_Handles.emplace_back(index, std::move(handle));
        // Those of long ago are either used or not needed any more; a list that scrolls on forever asks for many.
        if (m_Handles.size() > 64) m_Handles.erase(m_Handles.begin());
    }
    void LazyExtras::Prefetch(int index) { Keep(index, m_State.SchedulePrecomposition(index)); }
    void LazyExtras::Prefetch(int index, Constraints constraints) { Keep(index, m_State.SchedulePrecompositionAndPremeasure(index, constraints)); }
    void LazyExtras::CancelPrefetch(int index) {
        const auto it = std::find_if(m_Handles.begin(), m_Handles.end(), [&](const auto& h) { return h.first == index; });
        if (it == m_Handles.end()) return;
        auto handle = std::move(it->second);
        m_Handles.erase(it);
        handle.Cancel();
    }
    LazyExtras& RememberLazyExtras(rt::Key key) { return rt::Composition::Current()->RememberNew<LazyExtras>({}, key); }

    namespace {
        class ItemsProvider final : public LazyLayoutItemProvider {
        public:
            ItemsProvider(LazyItems items, LazyExtras* extras) : m_Items(std::move(items)), m_Extras(extras) {}
            int ItemCount() const override { return std::max(0, m_Items.count); }
            rt::Key GetKey(int index) const override { return m_Items.itemKey ? m_Items.itemKey(index) : DefaultLazyLayoutKey(index); }
            std::size_t GetContentType(int index) const override { return m_Items.contentType ? std::size_t(m_Items.contentType(index)) : 0; }
            int GetIndex(const rt::Key& key) const override {
                if (m_Indices.empty()) for (int i = 0; i < ItemCount(); ++i) m_Indices.emplace(GetKey(i).value, i);
                const auto it = m_Indices.find(key.value);
                return it == m_Indices.end() ? -1 : it->second;
            }
            void Item(int index, const rt::Key& key) override {
                if (!m_Items.item) return;
                if (m_Extras) LazyLayoutPinnableItem(key, index, m_Extras->Pinned(), [item = m_Items.item, index] { item(index); });
                else m_Items.item(index);
            }
        private:
            LazyItems m_Items;
            LazyExtras* m_Extras;
            mutable std::unordered_map<std::uint64_t, int> m_Indices;   // made when an item has moved
        };

        void LazyLayoutWith(const Modifier& modifier, LazyItems items, LazyExtras* extras, LazyMeasurePolicy measure, rt::Key key) {
            // State: the items that are shown read the newest ones, as a rememberUpdatedState would.
            using Current = rt::State<LazyLayoutItemProviderPtr, rt::NeverEqual>;
            auto* c = rt::Composition::Current();
            c->Section([&] {
                auto current = c->Remember<std::shared_ptr<Current>>([] { return std::make_shared<Current>(nullptr); });
                current->Set(std::make_shared<ItemsProvider>(std::move(items), extras));
                LazyLayout([current] { return current->Get(); }, modifier, extras ? &extras->State() : nullptr,
                           [measure = std::move(measure)](LazyLayoutMeasureScope& s, const Constraints& k) {
                               if (!measure) return s.Layout(k.minWidth, k.minHeight);
                               LazyMeasure lazy(s);
                               return measure(s, lazy, k);
                           });
            }, key);
        }
    }
    void LazyLayoutBy(const Modifier& modifier, LazyItems items, LazyMeasurePolicy measure, rt::Key key) {
        LazyLayoutWith(modifier, std::move(items), nullptr, std::move(measure), key);
    }
    void LazyLayoutBy(const Modifier& modifier, LazyItems items, LazyExtras& extras, LazyMeasurePolicy measure, rt::Key key) {
        LazyLayoutWith(modifier, std::move(items), &extras, std::move(measure), key);
    }

    // --- On the way to where it is going --------------------------------------------------------------

    std::optional<Offset> LookaheadArea::TargetPosition(ui::PlacementScope& scope) const {
        const auto* at = scope.Coordinates();
        if (!at) return std::nullopt;
        return m_Scope->LocalLookaheadPositionOf(m_Scope->LookaheadScopeCoordinates(scope), *at);
    }
    std::optional<Offset> LookaheadArea::CurrentPosition(ui::PlacementScope& scope) const {
        const auto* at = scope.Coordinates();
        if (!at) return std::nullopt;
        return m_Scope->LookaheadScopeCoordinates(scope).LocalPositionOf(*at);
    }
    void LookaheadLayout(kiln::Function<void(LookaheadArea&)> content, rt::Key key) {
        LookaheadScope([content = std::move(content)](ui::LookaheadScope& s) {
            if (content) content(rt::Composition::Current()->RememberNew<LookaheadArea>(rt::Keys(&s), {}, s));
        }, key);
    }
    Modifier ApproachBy(Modifier m, LookaheadArea& area, Approach approach) {
        ui::LookaheadScope* scope = &area.Scope();
        auto isMeasuring = std::move(approach.isMeasuring);
        if (!isMeasuring) isMeasuring = [](ui::IntSize) { return false; };
        kiln::Function<bool(ui::PlacementScope&, const ui::LayoutCoordinates&)> isPlacing;
        if (approach.isPlacing)
            isPlacing = [scope, f = std::move(approach.isPlacing)](ui::PlacementScope& p, const ui::LayoutCoordinates& lookahead) {
                return f(scope->LocalLookaheadPositionOf(scope->LookaheadScopeCoordinates(p), lookahead));
            };
        return ApproachLayout(std::move(m), std::move(isMeasuring), std::move(isPlacing),
                              [f = std::move(approach.measure)](ui::ApproachMeasureScope& s, Measurable& what, const Constraints& c) {
                                  if (f) return f(s, what, c, s.lookaheadConstraints, s.lookaheadSize);
                                  ui::Placeable& p = what.Measure(c);
                                  return s.Layout(p.Width(), p.Height(), [&p](ui::PlacementScope& ps) { ps.Place(p, 0, 0); });
                              });
    }
    Modifier AnimateBoundsIn(Modifier m, LookaheadArea& area, Modifier inner, kiln::Function<anim::SpecPtr(ui::Rect, ui::Rect)> boundsTransform, bool animateMotionFrameOfReference) {
        BoundsTransform transform;
        if (boundsTransform) transform = [f = std::move(boundsTransform)](const ui::Rect& a, const ui::Rect& b) { return f(a, b); };
        return AnimateBounds(std::move(m), area.Scope(), std::move(inner), std::move(transform), animateMotionFrameOfReference);
    }

    anim::DeferredTargetAnimation& MovingTarget::Of(int dims) {
        if (m_Dims != dims) {
            if (m_Dims) throw std::logic_error("A deferred animation moves one kind of value");
            m_Animation.emplace(dims);
            m_Dims = dims;
        }
        return *m_Animation;
    }
    float MovingTarget::Number(float target, anim::SpecPtr spec) { return Of(1).UpdateTarget(target, std::move(spec)); }
    Offset MovingTarget::Position(Offset target, anim::SpecPtr spec) {
        const anim::Vec v = Of(2).UpdateTarget(anim::Vec{ target.x, target.y }, std::move(spec));
        return { v[0], v[1] };
    }
    ui::IntSize MovingTarget::Dimensions(ui::IntSize target, anim::SpecPtr spec) {
        const anim::Vec v = Of(2).UpdateTarget(anim::Vec{ float(target.width), float(target.height) }, std::move(spec));
        return { std::max(0, int(std::lround(v[0]))), std::max(0, int(std::lround(v[1]))) };
    }
    MovingTarget& RememberMovingTarget(rt::Key key) { return rt::Composition::Current()->RememberNew<MovingTarget>({}, key); }

    // --- Where it is on the screen ---------------------------------------------------------------------

    ui::Rect RectOnScreen::InWindow() const { return ui::ToRect(m_Bounds.BoundsInWindow()); }
    ui::Rect RectOnScreen::InScreen() const { return ui::ToRect(m_Bounds.BoundsInScreen()); }
    float RectOnScreen::VisibleFractionIn(ui::Rect part) const {
        return m_Bounds.FractionVisibleInRect(int(std::lround(part.left)), int(std::lround(part.top)), int(std::lround(part.right)), int(std::lround(part.bottom)));
    }
    const std::vector<ui::IntRect>& RectOnScreen::Covers() const {
        if (!m_Covers) m_Covers = m_Bounds.CalculateOcclusions();
        return *m_Covers;
    }
    ui::Rect RectOnScreen::Covered(int which) const { return ui::ToRect(Covers().at(std::size_t(which))); }
    Modifier OnRectChanged(Modifier m, kiln::Function<void(RectOnScreen&)> callback, std::int64_t throttleMillis, std::int64_t debounceMillis) {
        return OnLayoutRectChanged(std::move(m), [callback = std::move(callback)](const ui::RelativeLayoutBounds& b) {
            RectOnScreen r(b);
            if (callback) callback(r);
        }, throttleMillis, debounceMillis);
    }

    std::optional<ui::Rect> Viewport::InWindow() const {
        const auto& b = m_Holder.Bounds();
        if (!b) return std::nullopt;
        return ui::ToRect(b->BoundsInWindow());
    }
    Viewport& RememberViewport(rt::Key key) { return rt::Composition::Current()->RememberNew<Viewport>({}, key); }
    Modifier StandsFor(Modifier m, Viewport& viewport) { return LayoutBounds(std::move(m), viewport.Holder()); }
    Modifier OnVisibleWithin(Modifier m, Viewport& viewport, kiln::Function<void(bool)> callback, std::int64_t minDurationMillis, float minFraction) {
        return OnVisibilityChanged(std::move(m), std::move(callback), minDurationMillis, minFraction, &viewport.Holder());
    }

    Offset LocalToWindow(const ui::LayoutCoordinates& of, Offset p) { return of.LocalToWindow(p); }
    Offset WindowToLocal(const ui::LayoutCoordinates& of, Offset p) { return of.WindowToLocal(p); }
    Offset LocalToScreen(const ui::LayoutCoordinates& of, Offset p) { return of.LocalToScreen(p); }
    Offset ScreenToLocal(const ui::LayoutCoordinates& of, Offset p) { return of.ScreenToLocal(p); }
    IntSize ParentSizeOf(const ui::LayoutCoordinates& of) { return of.ParentSize(); }
    ui::LayoutCoordinates ParentOf(const ui::LayoutCoordinates& of) { return of.ParentCoordinates().value_or(of); }
    ui::LayoutCoordinates RootOf(const ui::LayoutCoordinates& of) { return of.FindRootCoordinates(); }

    namespace {
        struct PositionBy final : PopupPositionProvider {
            kiln::Function<IntOffset(ui::Rect, IntSize, IntSize, bool)> position;
            IntOffset CalculatePosition(ui::IntRect anchor, IntSize window, ui::LayoutDirection dir, IntSize popup) const override {
                return position(ui::ToRect(anchor), window, popup, dir == ui::LayoutDirection::Rtl);
            }
        };
    }
    std::shared_ptr<const PopupPositionProvider> PopupPositionBy(kiln::Function<IntOffset(ui::Rect, IntSize, IntSize, bool)> position) {
        if (!position) return std::make_shared<AlignmentOffsetPositionProvider>(Alignment::TopStart(), IntOffset{});
        auto p = std::make_shared<PositionBy>();
        p->position = std::move(position);
        return p;
    }

    namespace {
        // What a list, grid and pager say alike.
        template<typename Info> LazyListLayoutInfo About(const Info& i) {
            LazyListLayoutInfo about;
            about.viewportStartOffset = i.viewportStartOffset;
            about.viewportEndOffset = i.viewportEndOffset;
            about.viewportSize = i.viewportSize;
            about.orientation = i.orientation;
            about.beforeContentPadding = i.beforeContentPadding;
            about.afterContentPadding = i.afterContentPadding;
            about.reverseLayout = i.reverseLayout;
            return about;
        }
        // Along the way it scrolls, and as wide as the list.
        ShownItems::One Along(const LazyListLayoutInfo& about, int index, int at, int length) {
            if (about.orientation == Orientation::Vertical) return { index, { 0, at }, { about.viewportSize.width, length } };
            return { index, { at, 0 }, { length, about.viewportSize.height } };
        }
        ShownItems InGrid(const LazyGridLayoutInfo& info) {
            LazyListLayoutInfo about = About(info);
            about.totalItemsCount = info.totalItemsCount;
            about.mainAxisItemSpacing = info.mainAxisItemSpacing;
            std::vector<ShownItems::One> items;
            for (const auto& i : info.visibleItemsInfo) items.push_back({ i.index, i.offset, i.size, i.row, i.column });
            return { std::move(items), about };
        }
    }
    ShownItems ShownInList(const LazyListState& state) {
        const auto& info = state.LayoutInfo();
        LazyListLayoutInfo about = About(info);
        about.totalItemsCount = info.totalItemsCount;
        about.mainAxisItemSpacing = info.mainAxisItemSpacing;
        std::vector<ShownItems::One> items;
        for (const auto& i : info.visibleItemsInfo) items.push_back(Along(about, i.index, i.offset, i.size));
        return { std::move(items), about };
    }
    ShownItems ShownInGrid(const LazyGridState& state) { return InGrid(state.LayoutInfo()); }
    ShownItems ShownInStaggeredGrid(const LazyStaggeredGridState& state) { return InGrid(state.LayoutInfo()); }
    ShownItems ShownInPager(const PagerState& state) {
        const auto& info = state.LayoutInfo();
        LazyListLayoutInfo about = About(info);
        about.totalItemsCount = state.PageCount();
        about.mainAxisItemSpacing = info.pageSpacing;
        std::vector<ShownItems::One> items;
        for (const auto& i : info.visiblePagesInfo) items.push_back(Along(about, i.index, i.offset, info.pageSize));
        return { std::move(items), about };
    }

}
