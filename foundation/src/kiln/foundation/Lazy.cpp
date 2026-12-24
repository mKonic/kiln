#include "kiln/animation/Animation.h"
#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/LazyLayout.h"
#include <kiln/Function.h>
#include "kiln/foundation/Overscroll.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/StaggeredLaneInfo.h"
#include "kiln/foundation/Draw.h"
#include "kiln/runtime/Saveable.h"
#include "kiln/ui/Locals.h"
#include "kiln/foundation/detail/LazyPrefetch.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <cmath>
#include <limits>
#include <deque>
#include <map>
#include <tuple>
#include <set>
#include <unordered_map>

namespace kiln::foundation {

    // --- scopes ---------------------------------------------------------------------------------

    namespace {
        kiln::Function<rt::Key(int)> Constant(rt::Key k) {
            return k.value ? kiln::Function<rt::Key(int)>([k](int) { return k; }) : nullptr;
        }
        // MutableIntervalList.addInterval: requirePrecondition(size >= 0).
        int RequireCount(int count) {
            if (count < 0) throw std::invalid_argument("size should be >=0, but was " + std::to_string(count));
            return count;
        }
    }

    void LazyListScope::Item(kiln::Function<void()> content, rt::Key key, rt::Key contentType) {
        auto c = std::make_shared<kiln::Function<void()>>(std::move(content));
        LazyInterval iv{ 1, [c](int) { (*c)(); }, Constant(key) };
        iv.contentType = Constant(contentType);
        intervals.push_back(std::move(iv));
    }
    void LazyListScope::StickyHeader(kiln::Function<void(int)> content, rt::Key key, rt::Key contentType) {
        // The content gets the global index (filled in by the core).
        LazyInterval iv{ 1, std::move(content), Constant(key), true };
        iv.contentType = Constant(contentType);
        intervals.push_back(std::move(iv));
    }
    void LazyListScope::Items(int count, kiln::Function<void(int)> content, kiln::Function<rt::Key(int)> key,
                              kiln::Function<rt::Key(int)> contentType) {
        LazyInterval iv{ RequireCount(count), std::move(content), std::move(key) };
        iv.contentType = std::move(contentType);
        intervals.push_back(std::move(iv));
    }

    void LazyGridScope::Item(kiln::Function<void()> content, rt::Key key, kiln::Function<int(const GridItemSpanScope&)> span,
                             rt::Key contentType) {
        auto c = std::make_shared<kiln::Function<void()>>(std::move(content));
        LazyInterval iv{ 1, [c](int) { (*c)(); }, Constant(key) };
        if (span) iv.span = [span](int, int cur, int max) { return span({ cur, max }); };
        iv.contentType = Constant(contentType);
        intervals.push_back(std::move(iv));
    }
    void LazyGridScope::Items(int count, kiln::Function<void(int)> content, kiln::Function<rt::Key(int)> key, GridSpan span,
                              kiln::Function<rt::Key(int)> contentType) {
        LazyInterval iv{ RequireCount(count), std::move(content), std::move(key) };
        if (span) iv.span = [span](int i, int cur, int max) { return span({ cur, max }, i); };
        iv.contentType = std::move(contentType);
        intervals.push_back(std::move(iv));
    }
    void LazyGridScope::StickyHeader(kiln::Function<void(int)> content, rt::Key key, rt::Key contentType) {
        LazyInterval iv{ 1, std::move(content), Constant(key), true };
        iv.contentType = Constant(contentType);
        intervals.push_back(std::move(iv));
    }

    void LazyStaggeredGridScope::Item(kiln::Function<void()> content, rt::Key key, bool fullLine, rt::Key contentType) {
        auto c = std::make_shared<kiln::Function<void()>>(std::move(content));
        LazyInterval iv{ 1, [c](int) { (*c)(); }, Constant(key) };
        if (fullLine) iv.span = [](int, int, int max) { return max; };
        iv.contentType = Constant(contentType);
        intervals.push_back(std::move(iv));
    }
    void LazyStaggeredGridScope::Items(int count, kiln::Function<void(int)> content, kiln::Function<rt::Key(int)> key,
                                       kiln::Function<bool(int)> fullLine, kiln::Function<rt::Key(int)> contentType) {
        LazyInterval iv{ RequireCount(count), std::move(content), std::move(key) };
        if (fullLine) iv.span = [fullLine](int i, int, int max) { return fullLine(i) ? max : 1; };
        iv.contentType = std::move(contentType);
        intervals.push_back(std::move(iv));
    }

    // GridCells.calculateCrossAxisCellSizes (LazyGridDsl.kt).
    std::vector<int> GridCells::CellSizes(const Density& d, int available, int spacing) const {
        auto split = [&](int slots) {
            const int without = available - spacing * (slots - 1);
            const int slot = without / slots, remaining = without % slots;
            std::vector<int> out(std::size_t(slots), slot);
            for (int i = 0; i < remaining; ++i) ++out[std::size_t(i)];
            return out;
        };
        switch (kind) {
            case Kind::Fixed: return split(count);
            case Kind::Adaptive: return split(std::max((available + spacing) / (d.RoundToPx(size) + spacing), 1));
            case Kind::FixedSize: {
                const int cell = d.RoundToPx(size);
                if (cell + spacing < available + spacing) return std::vector<int>(std::size_t((available + spacing) / (cell + spacing)), cell);
                return { available };
            }
        }
        return { available };
    }

    // --- the measure-time core ------------------------------------------------------------------

    namespace {
        // How an item's top-level children share its holder: one after another along the main
        // axis, each aligned across it (LazyListMeasuredItem, MeasuredPage), or all at the
        // origin (LazyGridMeasuredItem, LazyStaggeredGridMeasuredItem).
        struct HolderLayout {
            bool stack = false, vertical = true, reverse = false;
            AlignmentH horizontal = AlignmentH::Start();
            AlignmentV verticalAlign = AlignmentV::Top();
            bool operator==(const HolderLayout& o) const {
                return stack == o.stack && vertical == o.vertical && reverse == o.reverse && horizontal.bias == o.horizontal.bias && horizontal.absolute == o.horizontal.absolute &&
                       verticalAlign.bias == o.verticalAlign.bias;
            }
        };
        // LazyLayoutItemAnimation's placement state belongs to a placeable, not to the
        // key's holder. Siblings can have different offsets and different animation specs.
        struct ChildPlacement {
            anim::SpecPtr spec;
            std::optional<IntOffset> target;   // last measured target in placement coordinates
            int mainSize = 0, targetLayoutSize = 0;
            bool placing = false, movingAway = false;
            rt::State<IntOffset> delta{ IntOffset{} };
            anim::AnimationState animation{ anim::Vec{}, {}, 2 };
            anim::Vec animationTarget{};
            rt::Job job;

            void AnimateDelta(IntOffset d, const kiln::Function<void()>& onMovedAway) {
                const bool running = placing;
                anim::Vec current;
                rt::Observation::Untracked([&] { current = animation.Value(); });
                anim::SpecPtr chosen = spec;
                // Upstream keeps a spring's velocity; interrupted duration-based specs switch
                // to the medium-low spring rather than restarting the duration.
                const IntOffset total{ delta.Peek().x - d.x, delta.Peek().y - d.y };
                if (running) {
                    if (!anim::detail::IsSpringSpec(spec)) chosen = anim::Spring(1, anim::spring::StiffnessMediumLow, 1);
                    animationTarget = { current[0] - float(total.x), current[1] - float(total.y), 0, 0 };
                } else {
                    animation.Set({ float(total.x), float(total.y), 0, 0 }, {});
                    animationTarget = {};
                }
                delta.Set(total);
                placing = true;
                movingAway = bool(onMovedAway);
                rt::Observation::Untracked([&] {
                    job = rt::Launch(rt::Dispatcher::Main(), Run(animationTarget, std::move(chosen), running, onMovedAway));
                });
            }
            void SetDelta(const anim::Vec& value) {
                delta.Set({ RoundJava(value[0] - animationTarget[0]), RoundJava(value[1] - animationTarget[1]) });
            }
            rt::Task<> Run(anim::Vec to, anim::SpecPtr spec, bool interrupted, kiln::Function<void()> onMovedAway) {
                co_await anim::AnimateTo(animation, to, std::move(spec), interrupted, [this](anim::AnimationScope& frame) { SetDelta(frame.value); });
                if (animationTarget != to) co_return;
                placing = movingAway = false;
                if (onMovedAway) {
                    // Publish the settled placement first. The slot can leave the layout on
                    // the next frame, even if nothing else would request a remeasure.
                    co_await rt::NextFrame{};
                    onMovedAway();
                }
            }
            void Release() {
                job.Cancel();
                animationTarget = {};
                animation.Set(animationTarget, {});
                animation.SetFrameTimes(-1, -1);
                animation.SetRunning(false);
                delta.Set(IntOffset{});
                target.reset();
                placing = movingAway = false;
            }
        };
        struct MeasuredChild {
            std::shared_ptr<ChildPlacement> placement;
            IntOffset offset;   // within the holder, in the same coordinate space as the holder
            int mainSize;
        };
        // Holder node of one item. Keep the measured offsets for the animator to compare at the
        // end of the list's measure; only the placement closure observes the animated delta.
        struct HolderPolicy final : MeasurePolicy {
            kiln::Function<HolderLayout()> layout;
            HolderLayout laidOut;
            std::vector<MeasuredChild> measured, lookaheadMeasured;
            struct ApproachSpace {
                IntOffset base;
                int layoutMainSize;
                bool operator==(const ApproachSpace&) const = default;
            };
            std::optional<ApproachSpace> approachSpace;
            const std::vector<MeasuredChild>& Measured(bool lookahead) const { return lookahead ? lookaheadMeasured : measured; }
            MeasureResult Measure(MeasureScope& s, std::span<Measurable* const> ch, const Constraints& c) override {
                const HolderLayout l = layout ? layout() : HolderLayout{};
                std::vector<Placeable*> ps;
                int main = 0, cross = 0;
                for (Measurable* m : ch) {
                    Placeable& p = m->Measure(c);
                    const int pm = l.vertical ? p.Height() : p.Width(), pc = l.vertical ? p.Width() : p.Height();
                    main = l.stack ? main + pm : std::max(main, pm);
                    cross = std::max(cross, pc);
                    ps.push_back(&p);
                }
                const int w = c.ConstrainWidth(l.vertical ? cross : main), h = c.ConstrainHeight(l.vertical ? main : cross);
                const bool relative = !l.vertical || !l.stack;
                const bool animated = !s.IsLookingAhead();
                std::vector<MeasuredChild> children;
                children.reserve(ps.size());
                int offset = 0;
                for (std::size_t i = 0; i < ps.size(); ++i) {
                    Placeable& p = *ps[i];
                    const int pm = l.vertical ? p.Height() : p.Width();
                    IntOffset at{};
                    if (!l.stack && l.reverse) {
                        // Grid cells: each node ends where the item ends (LazyGridMeasuredItem.place).
                        const int m = (l.vertical ? h : w) - pm;
                        at = l.vertical ? IntOffset{ 0, m } : IntOffset{ m, 0 };
                    }
                    if (l.stack) {
                        // reverseLayout mirrors each child within the item (MeasuredItem.place).
                        const int m = l.reverse ? (l.vertical ? h : w) - offset - pm : offset;
                        at = l.vertical ? IntOffset{ l.horizontal.Align(p.Width(), w, s.Direction()), m }
                                        : IntOffset{ m, l.verticalAlign.Align(p.Height(), h) };
                        offset += pm;
                    }
                    const auto* data = std::any_cast<std::shared_ptr<ChildPlacement>>(&ch[i]->GetParentData().extra);
                    children.push_back({ data ? *data : nullptr, at, pm });
                }
                (animated ? measured : lookaheadMeasured) = children;
                return s.Layout(w, h, [this, ps = std::move(ps), children = std::move(children), relative, animated, l](PlacementScope& place) {
                    for (std::size_t i = 0; i < ps.size(); ++i) {
                        const auto& child = children[i];
                        IntOffset at = child.offset;
                        if (animated && child.placement) {
                            const ChildPlacement& p = *child.placement;
                            if (approachSpace && p.target) {
                                // The approach holder can have different bounds from lookahead.
                                // Place this child at its lookahead target relative to this holder.
                                at = { p.target->x - approachSpace->base.x, p.target->y - approachSpace->base.y };
                                if (l.reverse) (l.vertical ? at.y : at.x) +=
                                    approachSpace->layoutMainSize - p.targetLayoutSize + p.mainSize - child.mainSize;
                            }
                            const auto d = p.delta.Get();
                            at.x += d.x;
                            at.y += d.y;
                        }
                        const int x = at.x, y = at.y;
                        if (relative) place.PlaceRelative(*ps[i], x, y);
                        else place.Place(*ps[i], x, y);
                    }
                });
            }
        };
        // LazyLayoutPinnableItem: an item's pin. Pinning it pins the item around the layout too.
        struct PinItem final : ui::PinnableContainer {
            PinItem(std::weak_ptr<LazyCore> c, rt::Key k) : core(std::move(c)), key(k) {}
            void Pin() override;
            void Release() override;
            void Dispose();
            void Unpin(bool remeasure);
            // parentPinnableContainer's setter: a pinned item moves its pin to the new parent.
            void SetParent(std::shared_ptr<ui::PinnableContainer> p) {
                if (p == parent) return;
                parent = std::move(p);
                if (count > 0) {
                    if (parentHandle) parentHandle->Release();
                    parentHandle = parent;
                    if (parentHandle) parentHandle->Pin();
                }
            }
            std::weak_ptr<LazyCore> core;
            rt::Key key;
            std::shared_ptr<ui::PinnableContainer> parent, parentHandle;
            int count = 0;
            bool disposed = false;
        };
        struct Slot {
            std::shared_ptr<PinItem> pin;            // its LocalPinnableContainer
            HolderPolicy* policy = nullptr;         // owned by holder
            // Destroyed in reverse: the composition first (its disposers unregister from the
            // registry and it unhooks its nodes from the holder).
            std::unique_ptr<LayoutNode> holder;
            std::shared_ptr<rt::SaveableStateRegistry> registry;   // the item's rememberSaveable values
            std::unique_ptr<rt::Composition> composition;
            int index = -1;
            std::uint64_t contentVersion = 0;
            std::uint64_t contentType = 0;
        };
        // LazyLayoutItemReusePolicy: items kept for reuse per content type (RecyclerView's 5
        // scrap + 2 cache).
        constexpr std::size_t kMaxItemsToRetainForReuse = 7;
        constexpr int kNone = std::numeric_limits<int>::min();

        // State shared by the placeables of one key (LazyLayoutItemAnimator.ItemInfo).
        struct ItemAnim {
            LazyItemAnimationSpecs specs;
            bool has = false;
            bool targetSet = false;
            IntOffset target;   // the holder's last layout offset
            int startBound = 0, endBound = 0;   // frozen during a move away, in content direction
            int lane = 0, span = 1;              // the item's lanes as last placed (LazyLayoutItemAnimator's info)
            std::vector<MeasuredChild> children;
            anim::Animatable fade{ 1.0f };
            bool appearing = false, disappearing = false, disappeared = false;
            Constraints constraints;
            int mainSize = 0, targetLayoutSize = 0;
            rt::Job fadeJob;

            void UpdateChildren(const std::vector<MeasuredChild>& measured) {
                for (const auto& c : children)
                    if (c.placement && std::none_of(measured.begin(), measured.end(), [&](const auto& m) { return m.placement == c.placement; }))
                        c.placement->Release();
                children = measured;
            }
            void PositionChildren(IntOffset base, IntOffset shift, bool vertical, bool reverse,
                                  int oldLayoutSize, int newLayoutSize, const kiln::Function<void()>& onMovedAway = {}) {
                for (auto& child : children) {
                    if (!child.placement) continue;
                    ChildPlacement& p = *child.placement;
                    const IntOffset at{ base.x + child.offset.x, base.y + child.offset.y };
                    if (p.target && p.spec) {
                        const IntOffset old{ p.target->x + shift.x, p.target->y + shift.y };
                        IntOffset d{ at.x - old.x, at.y - old.y };
                        if (reverse && oldLayoutSize >= 0) {
                            // Only compare offsets before the mirror. If the content offset
                            // changed, animate the actual on-screen movement, not the resize.
                            const int oldOff = oldLayoutSize - (vertical ? old.y : old.x) - p.mainSize;
                            const int newOff = newLayoutSize - (vertical ? at.y : at.x) - child.mainSize;
                            if (oldOff == newOff) (vertical ? d.y : d.x) = 0;
                        }
                        if (d != IntOffset{}) p.AnimateDelta(d, onMovedAway);
                    }
                    p.target = at;
                    p.mainSize = child.mainSize;
                    p.targetLayoutSize = newLayoutSize;
                }
            }
            bool Placing() const {
                return std::any_of(children.begin(), children.end(), [](const auto& c) { return c.placement && c.placement->placing; });
            }
            bool MovingAway() const {
                return std::any_of(children.begin(), children.end(), [](const auto& c) { return c.placement && c.placement->movingAway; });
            }
            void FadeIn() {
                if (!specs.fadeIn) return;
                appearing = true;
                fade.SnapTo(0.0f);
                fadeJob = rt::Launch(rt::Dispatcher::Main(), RunFade(1.0f, specs.fadeIn));
            }
            void FadeOut() {
                disappearing = true;
                fadeJob = rt::Launch(rt::Dispatcher::Main(), RunFade(0.0f, specs.fadeOut));
            }
            rt::Task<> RunFade(float to, anim::SpecPtr spec) {
                co_await fade.AnimateTo(to, std::move(spec));
                if (to == 0 && fade.Float() == 0) { disappeared = true; if (onDisappeared) onDisappeared(); }
                if (to == 1) appearing = false;
            }
            // ItemInfo's animations release(): stop, drop the offset and fade, start over.
            void Release() {
                for (auto& child : children) if (child.placement) child.placement->Release();
                children.clear();
                fadeJob.Cancel();
                fade.SnapTo(1.0f);
                targetSet = appearing = disappearing = disappeared = false;
            }
            kiln::Function<void()> onDisappeared;   // the layout drops it then
            bool Busy() const { return Placing() || appearing || (disappearing && !disappeared); }
        };

        struct ItemAnimDataNode final : ModifierNode, ParentDataModifier {
            anim::SpecPtr params;
            std::shared_ptr<ChildPlacement> placement = std::make_shared<ChildPlacement>();
            explicit ItemAnimDataNode(anim::SpecPtr p) : params(std::move(p)) { OnParamsChanged(); }
            void OnParamsChanged() {
                placement->spec = params;
                if (!params) placement->Release();
            }
            void OnReset() override { placement->Release(); }
            ParentDataModifier* AsParentData() override { return this; }
            void ModifyParentData(ParentData& d) const override { d.extra = placement; }
        };

        rt::Local<ItemAnim*> LocalItemAnim{ nullptr };
        // LazyItemScopeImpl's max size: the layout's content constraints (less content padding).
        rt::Local<const rt::State<IntSize>*> LocalItemParentSize{ nullptr };
    }

    kiln::Function<float()> LazyItemFadeReader() {
        ItemAnim* a = rt::Composition::Current() ? rt::Composition::Here().Read(LocalItemAnim) : nullptr;
        if (!a) return nullptr;
        return [a] { return a->has ? a->fade.Float() : 1.0f; };
    }

    Modifier AnimateItem(Modifier m, LazyItemAnimationSpecs specs) {
        ItemAnim* a = rt::Composition::Current() ? rt::Composition::Here().Read(LocalItemAnim) : nullptr;
        if (!a) return m;   // not in a lazy item
        a->specs = std::move(specs);
        a->has = true;
        m = m.With<ItemAnimDataNode>(a->specs.placement);
        // The fade, read at draw time (graphicsLayer { alpha }).
        return DrawWithContent(std::move(m), [a](ContentDrawScope& d) {
            const float alpha = a->fade.Float();
            if (alpha >= 1) { d.DrawContent(); return; }
            const Size sz = d.GetSize();
            d.BeginLayer({ 0, 0, sz.width, sz.height }, alpha);
            d.DrawContent();
            d.EndLayer();
        });
    }

    namespace {
        std::int64_t ListAverage(const LazyListLayoutInfo& info);
        int DynamicCacheAhead(int viewport, std::int64_t average) {
            if (viewport <= 0 || average == 0) return 0;
            return int(std::clamp<std::int64_t>(average, viewport / 10, viewport / 2));
        }
        int GridLinesAverage(const LazyGridLayoutInfo& info);
        int StaggeredAverage(const LazyGridLayoutInfo& info);
    }

    struct LazyCore : std::enable_shared_from_this<LazyCore> {
        // setMaxSize: what fillParentMax* items fill (Infinity on an unbounded axis).
        rt::State<IntSize> parentMaxSize{ IntSize{ Constraints::Infinity, Constraints::Infinity } };
        // stickyHeadersEnabled: off while a scroll capture runs (the header would repeat in
        // every captured tile).
        bool stickyHeadersEnabled = true;
        // LazyLayoutPinnedItemList: keys of items pinned now (kept composed and laid out).
        std::map<std::uint64_t, rt::Key> pinned;
        std::shared_ptr<ui::PinnableContainer> parentPin;   // the item around this layout, if any
        void RequestRemeasure() { if (state && state->m_Node) state->m_Node->RequestRemeasure(); }
        void RemeasureNow() { if (state && state->m_Node) state->m_Node->ForceRemeasure(); }
        bool HasVisible() const { return state && !state->m_Lines.empty(); }
        int FirstPlaced() const { return state->m_Index.Peek(); }
        int LastPlaced() const { return state->LastVisibleIndex(); }
        std::int64_t AverageLineSize() const {
            if (listState) return ListAverage(listState->LayoutInfo());
            if (gridState) return GridLinesAverage(gridState->LayoutInfo());
            if (stagState) return StaggeredAverage(stagState->LayoutInfo());
            const auto& axis = state->m_Axis.Get();
            return std::int64_t(axis.pageSize) + axis.spacing;
        }
        // LazyLayoutBeyondBoundsInfo: items laid out past the edge for a focus search.
        std::optional<std::pair<int, int>> beyondInterval;
        bool vertical = true;
        bool grid = false;
        LazyStateBase* state = nullptr;
        LazyListState* listState = nullptr;
        LazyGridState* gridState = nullptr;
        PaddingValues contentPadding;
        Dp mainSpacing{ 0 };
        std::optional<Arrangement> mainArrangement;   // lists: placement of short content
        bool reverse = false;
        AlignmentH horizontalAlignment = AlignmentH::Start();   // list cross alignment
        AlignmentV verticalAlignment = AlignmentV::Top();
        Arrangement crossArrangement = Arrangement::Start();    // grid slots
        GridCells cells;
        bool pager = false;
        int beyondCount = 0;   // pager: beyondViewportPageCount
        kiln::Function<int(int, int, int, int, int, int)> pageSnap;   // pager: SnapPosition
        int stickingSize = 0;   // the header sticking to the start (stickingItemsCombinedSize)
        // Staggered grids: positions of the items measured so far (a prefix from item 0).
        bool staggered = false;
        LazyStaggeredGridState* stagState = nullptr;
        StaggeredLaneInfo stagLaneInfo;
        std::vector<int> stagIndices, stagOffsets;   // per lane: the first item and its offset
        std::vector<int> stagLaneSizes;
        std::map<int, int> stagVisibleOffsets;       // last measure: visible item -> main offset
        MeasureResult MeasureStaggered(LayoutNode& self, MeasureScope& s, const Constraints& c);
        // LazyLayoutItemAnimator, shared by every mode. AnimBegin: which items appear, leave the
        // data or move out of view; AnimPlace: placement deltas, fades and edge slides for the
        // items placed now (screen positions), plus what is fading or moving away.
        struct AnimFrame {
            bool animating = false;
            std::set<std::uint64_t> placedKeys;
            std::vector<std::pair<std::uint64_t, std::shared_ptr<ItemAnim>>> disappearing;
            struct Away { std::uint64_t key; std::shared_ptr<ItemAnim> anim; int index; };
            std::vector<Away> movingAway;
        };
        // Lookahead sets the targets; approach remeasures the offscreen slots needed to draw
        // them. These keys are kept alongside the visible slots until the next lookahead.
        AnimFrame lookaheadAnimations;
        struct PassInfo { bool lookingAhead = false, approach = false, inScope = false; };
        struct AnimItem { int index; IntOffset cur; int size; int lane; Constraints constraints; int span = 1; };
        AnimFrame AnimBegin(const std::vector<int>& placedIndices);
        // itemAnimator.onMeasured with no items: the (empty) key map is the previous one now, so
        // items added next fade in.
        void NoteEmptyLayout() {
            prevKeyIndex.clear();
            keyIndex.clear();
            keyIndexVersion = version;
            hadLayout = true;
        }
        // LazyLayoutItemAnimator.reset after a jump: the next layout places items as a first one.
        void ResetItemAnimations(LazyStateBase& st) {
            if (!st.m_ResetItemAnimations) return;
            st.m_ResetItemAnimations = false;
            for (auto& [k, a] : anims) a->Release();
            hadLayout = false;
            animMainSize = -1;
        }
        // startBound / endBound: the screen leading edges (in content direction) that items
        // moving in from or away past an edge stack from (layoutMinOffset / layoutMaxOffset).
        void AnimPlace(LayoutNode& self, AnimFrame& f, const std::vector<AnimItem>& items, IntOffset shift, int mainMax, bool reverse,
                       int spacing, int firstIndex, int startBound, int endBound,
                       const PassInfo& pass, int lookaheadStartBound,
                       std::vector<std::pair<Placeable*, std::shared_ptr<ItemAnim>>>& fading);
        void MeasureApproachAnimations(const AnimFrame& f,
                                       std::vector<std::pair<Placeable*, std::shared_ptr<ItemAnim>>>& fading) {
            for (auto& [k, a] : f.disappearing)
                fading.emplace_back(&slots.at(k).holder->AsMeasurable().Measure(a->constraints), a);
            for (auto& m : f.movingAway)
                fading.emplace_back(&slots.at(m.key).holder->AsMeasurable().Measure(m.anim->constraints), m.anim);
        }
        void CacheLookaheadAnimations(AnimFrame& f) {
            lookaheadAnimations.animating = f.animating;
            lookaheadAnimations.disappearing = std::move(f.disappearing);
            lookaheadAnimations.movingAway = std::move(f.movingAway);
        }
        kiln::Function<int(const Density&, int, int)> pageSize;
        std::vector<LazyInterval> intervals;
        std::uint64_t version = 0;
        struct CachedKey { rt::Key key; bool user; };
        mutable std::unordered_map<int, CachedKey> keyCache;
        mutable std::uint64_t keyCacheVersion = ~std::uint64_t(0);
        std::map<std::uint64_t, Slot> slots;     // by item key value
        // In a lookahead scope: the slots each pass used last (a slot stays while either does).
        std::set<std::uint64_t> lookaheadKeys, approachKeys;
        // Which pass measures, and the slots the other pass keeps.
        PassInfo BeginPass(LayoutNode& self, const MeasureScope& s, LazyStateBase& st) {
            PassInfo p;
            p.inScope = self.LookaheadRoot() != nullptr;
            p.lookingAhead = s.IsLookingAhead();
            if (!p.inScope) {
                st.m_HasLookaheadOccurred = false;
                lookaheadKeys.clear();
                approachKeys.clear();
                lookaheadAnimations = {};
            }
            // The lookahead pass scrolls and commits the state; the approach pass lays out from
            // there without changing it (LazyListState.applyMeasureResult).
            p.approach = !p.lookingAhead && p.inScope && st.m_HasLookaheadOccurred;
            if (p.lookingAhead) st.m_HasLookaheadOccurred = true;
            return p;
        }
        Measurable& MeasurableOf(LayoutNode& n, const PassInfo& p) { return p.lookingAhead ? n.AsLookaheadMeasurable() : n.AsMeasurable(); }
        // An item only the approach uses (the lookahead pass did not compose it this frame) is
        // detached from the parent's lookahead: it runs its own lookahead and is placed there
        // where the approach places it (markDetachedFromParentLookaheadPass), as
        // SubcomposeLayout's approach-only slots are.
        Measurable& ItemMeasurable(LayoutNode& holder, std::uint64_t key, const PassInfo& p) {
            if (p.approach && !lookaheadKeys.count(key)) holder.MarkDetachedFromParentLookaheadPass();
            return MeasurableOf(holder, p);
        }
        // Records the slots this pass used; returns those the other pass keeps (appended,
        // unplaced, to `active`), or null outside a lookahead scope.
        const std::set<std::uint64_t>* KeepForOtherPass(const PassInfo& p, const std::vector<const Slot*>& used, std::vector<LayoutNode*>& active) {
            if (!p.inScope) return nullptr;
            std::set<std::uint64_t> mine;
            for (const auto& [k, sl] : slots)
                if (std::find(used.begin(), used.end(), &sl) != used.end()) mine.insert(k);
            (p.lookingAhead ? lookaheadKeys : approachKeys) = std::move(mine);
            const std::set<std::uint64_t>& other = p.lookingAhead ? approachKeys : lookaheadKeys;
            for (std::uint64_t k : other) {
                auto it = slots.find(k);
                if (it == slots.end() || !it->second.holder) continue;
                if (std::find(active.begin(), active.end(), it->second.holder.get()) == active.end()) active.push_back(it->second.holder.get());
            }
            return &other;
        }
        rt::Scope* context = nullptr;            // Locals the items see
        // The provided layout direction: item holders are created outside composition, so they
        // take it from here (the items' own nodes read it from the context).
        std::optional<LayoutDirection> direction;
        rt::SaveableStateHolder* holder = nullptr;   // keeps item state while items are off-screen
        int count = 0;

        // Lines: arithmetic when every item spans one slot, else the start item of each line.
        int slotsPerLine = 1;
        bool regular = true;
        std::vector<int> lineStarts;
        std::uint64_t lineCacheVersion = ~0ull;
        int lineCacheSlots = -1;

        // Item animations (LazyLayoutItemAnimator), by key; only items with animateItem().
        std::map<std::uint64_t, std::shared_ptr<ItemAnim>> anims;
        std::unordered_map<std::uint64_t, int> keyIndex, prevKeyIndex;
        std::uint64_t keyIndexVersion = ~0ull;
        bool hadLayout = false;
        int prevFirstIndex = 0;
        int animMainSize = -1;   // previousMainAxisLayoutSize: the last main pass's layout size
        // minSizeToFitDisappearingItems along the main axis (whole layout), for items fading
        // out where they were; `applied` is the scroll the main pass moves them by.
        int FadingMainSize(const std::vector<std::pair<std::uint64_t, std::shared_ptr<ItemAnim>>>& fadingOut, bool vertical, bool reverse, int applied) const {
            int need = 0;
            for (const auto& [k, a] : fadingOut) {
                const int t = vertical ? a->target.y : a->target.x;
                need = std::max(need, reverse ? a->targetLayoutSize - t - applied : t - applied + a->mainSize);
            }
            return need;
        }
        std::shared_ptr<ItemAnim> AnimFor(std::uint64_t key) {
            auto& a = anims[key];
            if (!a) a = std::make_shared<ItemAnim>();
            return a;
        }

        static std::string SaveKey(std::uint64_t keyValue) { return std::to_string(keyValue); }
        void DisposeSlot(std::uint64_t keyValue, Slot& slot) {
            // The pin goes first: content releasing it while it is disposed changes nothing.
            if (slot.pin) slot.pin->Dispose();
            // Saves the item's state while it is still composed, then disposes it.
            if (holder && slot.registry) holder->Close(SaveKey(keyValue), slot.registry.get());
            slot.composition.reset();
            slot.registry.reset();
        }
        // Items kept for reuse, by content type (oldest first), with the key they had.
        std::map<std::uint64_t, std::deque<std::pair<std::uint64_t, Slot>>> reusable;
        // An item that left: its state is saved, its composition deactivated and kept for an
        // item of the same content type (LazyLayoutItemReusePolicy).
        void RecycleSlot(std::uint64_t keyValue, Slot& slot) {
            if (slot.pin) slot.pin->Dispose();
            slot.pin.reset();
            if (holder && slot.registry) holder->Close(SaveKey(keyValue), slot.registry.get());
            slot.holder->RetainMeasurementsForReuse(true);
            slot.composition->Deactivate();
            slot.registry.reset();
            slot.index = -1;
            reusable[slot.contentType].emplace_front(keyValue, std::move(slot));
        }
        void RecycleUnused(const std::vector<const Slot*>& used, const std::set<std::uint64_t>* kept) {
            std::vector<decltype(slots)::iterator> unused;
            for (auto it = slots.begin(); it != slots.end(); ++it)
                if (std::find(used.begin(), used.end(), &it->second) == used.end() &&
                    !(kept && kept->count(it->first)) && !prefetched.count(it->first)) unused.push_back(it);
            // SubcomposeLayout's unused active slots precede its existing reusable section.
            // LazyLayoutItemReusePolicy retains the first seven of each type in that order.
            std::sort(unused.begin(), unused.end(), [](auto a, auto b) { return a->second.index > b->second.index; });
            for (auto it : unused) { RecycleSlot(it->first, it->second); slots.erase(it); }
        }
        void TrimReusable() {
            for (auto& [type, pool] : reusable)
                while (pool.size() > kMaxItemsToRetainForReuse) {
                    pool.back().second.composition.reset();
                    pool.pop_back();
                }
        }
        // takeNodeFromReusables: the item's own kept slot (even if its type changed),
        // otherwise the last compatible slot.
        void TakeReusable(std::uint64_t keyValue, std::uint64_t type, Slot& into) {
            auto take = [&](auto bucket, auto chosen) {
                const bool sameContent = chosen->first == keyValue && chosen->second.contentVersion == version;
                into = std::move(chosen->second);
                if (!sameContent) into.holder->RetainMeasurementsForReuse(false);
                auto& pool = bucket->second;
                pool.erase(chosen);
                if (pool.empty()) reusable.erase(bucket);
            };
            auto compatible = reusable.find(type);
            auto takeExact = [&](auto bucket) {
                auto& pool = bucket->second;
                auto chosen = std::find_if(pool.begin(), pool.end(), [keyValue](const auto& slot) { return slot.first == keyValue; });
                if (chosen == pool.end()) return false;
                take(bucket, chosen);
                return true;
            };
            if (compatible != reusable.end() && takeExact(compatible)) return;
            for (auto bucket = reusable.begin(); bucket != reusable.end(); ++bucket)
                if (bucket != compatible && takeExact(bucket)) return;
            if (compatible != reusable.end()) take(compatible, compatible->second.end() - 1);
        }
        // The layout node's composition was deactivated: every item leaves.
        void DisposeAll(LayoutNode& self) {
            CancelPrefetch();
            prefetchLastCount = -1;
            prefetchLastDelta = 0;
            self.SetChildrenDuringMeasure({});
            for (auto& [k, slot] : slots) DisposeSlot(k, slot);
            slots.clear();
            for (auto& [t, pool] : reusable) for (auto& [k, slot] : pool) slot.composition.reset();
            reusable.clear();
            lookaheadKeys.clear();
            approachKeys.clear();
            lookaheadAnimations = {};
        }
        // Prefetch (DefaultLazyListPrefetchStrategy): while scrolling, the line about to come in
        // is composed and premeasured in the frames' spare time (PrefetchScheduler).
        struct PrefetchItem final : detail::LazyPrefetchRequest {
            std::weak_ptr<LazyCore> core;
            int index = 0, windowLine = -1;
            Constraints constraints;
            std::optional<std::uint64_t> key;   // explicit windows belong to a specific dataset
            bool cancelled = false, composed = false, measured = false, urgent = false;
            bool premeasure = true;
            detail::NestedLazyPrefetch nested;
            void Cancel() override;
            void MarkAsUrgent() override { urgent = true; }
            bool Execute(ui::PrefetchRequestScope& scope) override;
        };
        struct PrefetchTimes { std::int64_t compose = 0, measure = 0; int nestedCount = -1; };
        std::map<std::uint64_t, PrefetchTimes> prefetchTimes;   // by content type
        std::vector<std::shared_ptr<PrefetchItem>> prefetching;
        std::set<std::uint64_t> prefetched;   // composed ahead, kept until a measure uses them
        int prefetchLine = -1, prefetchLastCount = -1;
        float prefetchLastDelta = 0;
        bool prefetchForward = false;
        LayoutNode* prefetchNode = nullptr;
        std::weak_ptr<const char> prefetchNodeAlive;
        std::shared_ptr<const LazyLayoutCacheWindow> cacheWindow;
        // Lists have one item per line; grids cache a line using its tallest cell.
        struct WindowLine {
            std::uint64_t firstKey;
            int size;
            bool operator==(const WindowLine&) const = default;
        };
        struct WindowPlan {
            std::uint64_t version;
            Constraints constraints;
            Density density;
            std::vector<int> slotSizes;
            int crossSpacing;
            int first, last, ahead, behind, startOverflow, endOverflow;
            bool forward, fill, populateAtRest;
            float delta;
        };
        struct PendingWindowLine {
            std::vector<std::shared_ptr<PrefetchItem>> requests;
            int index, remaining = 0, size = 0;
        };
        std::optional<WindowPlan> window;
        std::map<int, WindowLine> windowLines;
        std::optional<PendingWindowLine> windowPending;

        struct StaggeredWindowLane {
            int first = -1, last = -1, startOverflow = 0, endOverflow = 0;
        };
        struct StaggeredWindowPlan {
            std::uint64_t version;
            Density density;
            std::vector<int> sizes, positions;
            std::vector<StaggeredWindowLane> lanes;
            int ahead, behind;
            bool forward, fill, populateAtRest;
            float delta;
        };
        std::optional<StaggeredWindowPlan> staggeredWindow;
        std::map<int, WindowLine> staggeredItems;
        std::shared_ptr<PrefetchItem> staggeredRequest;

        void CancelWindowLine() {
            if (auto pending = std::exchange(windowPending, std::nullopt))
                for (const auto& request : pending->requests) request->Cancel();
        }
        void CancelPrefetch() {
            for (auto& p : prefetching) p->Cancel();
            CancelWindowLine();
            prefetching.clear();
            prefetched.clear();   // the next measure recycles the ones it does not use
            prefetchLine = -1;
            window.reset();
            windowLines.clear();
            if (auto request = std::exchange(staggeredRequest, {})) request->Cancel();
            staggeredWindow.reset();
            staggeredItems.clear();
        }
        Constraints GridCellConstraints(const std::vector<int>& sizes, int crossSpacing, int slot, int span) const {
            int cross = crossSpacing * (span - 1);
            for (int k = slot; k < slot + span; ++k) cross += sizes[std::size_t(k)];
            return vertical ? Constraints{ cross, cross, 0, Constraints::Infinity } : Constraints{ 0, Constraints::Infinity, cross, cross };
        }
        void ScheduleWindowLine(int index) {
            PendingWindowLine pending{ {}, index };
            const auto& plan = *window;
            int slot = 0;
            for (int i = LineFirst(index); i < LineEnd(index); ++i) {
                auto request = std::make_shared<PrefetchItem>();
                request->index = i;
                request->windowLine = index;
                request->key = KeyOf(i).value;
                if (grid) {
                    const int span = std::min(SpanOf(i, slotsPerLine - slot), slotsPerLine - slot);
                    request->constraints = GridCellConstraints(plan.slotSizes, plan.crossSpacing, slot, span);
                    slot += span;
                } else request->constraints = plan.constraints;
                request->core = weak_from_this();
                ui::PrefetchScheduler::Main().Schedule(request);
                pending.requests.push_back(std::move(request));
            }
            pending.remaining = int(pending.requests.size());
            windowPending = std::move(pending);
        }
        void RefreshCacheWindow() {
            const auto& plan = *window;
            const int direction = plan.forward ? 1 : -1;
            const int aheadEdge = plan.forward ? plan.last : plan.first;
            const int behindEdge = plan.forward ? plan.first : plan.last;
            const int aheadOverflow = plan.forward ? plan.endOverflow : plan.startOverflow;
            const int behindOverflow = plan.forward ? plan.startOverflow : plan.endOverflow;
            const int lineCount = LineCount();
            std::set<std::uint64_t> keep;
            auto walk = [&](int edge, int step, int space) {
                int line = edge + step;
                for (; space > 0 && line >= 0 && line < lineCount; line += step) {
                    auto known = windowLines.find(line);
                    if (known == windowLines.end()) return line;
                    for (int index = LineFirst(line); index < LineEnd(line); ++index) keep.insert(KeyOf(index).value);
                    space -= known->second.size;
                }
                return -1;
            };
            walk(behindEdge, -direction, plan.behind - behindOverflow);
            const int next = plan.fill ? walk(aheadEdge, direction, plan.ahead - aheadOverflow) : -1;
            if (windowPending && windowPending->index != next) CancelWindowLine();
            if (next != -1) {
                if (!windowPending) ScheduleWindowLine(next);
                const bool urgent = next == aheadEdge + direction && plan.delta != 0 && std::abs(plan.delta) >= aheadOverflow;
                for (const auto& request : windowPending->requests) {
                    if (request->composed) keep.insert(*request->key);
                    if (urgent) request->MarkAsUrgent();
                }
            }
            std::erase_if(windowLines, [&](const auto& entry) {
                return (entry.first < plan.first || entry.first > plan.last) && !keep.count(entry.second.firstKey);
            });
            prefetched = std::move(keep);
        }
        void FinishWindowCell(const PrefetchItem& request, int size) {
            if (request.cancelled || !windowPending || windowPending->index != request.windowLine) return;
            auto& pending = *windowPending;
            pending.size = std::max(pending.size, size);
            if (--pending.remaining == 0) {
                windowLines.insert_or_assign(pending.index, WindowLine{ KeyOf(LineFirst(pending.index)).value, pending.size });
                windowPending.reset();
                RefreshCacheWindow();
            }
        }
        template<class Lines>
        void UpdateCacheWindow(LayoutNode& self, const Density& density, const Constraints& constraints,
                               const Lines& lines, const std::vector<int>& slotSizes, int crossSpacing,
                               int viewport, int spacing, int startOverflow, int endOverflow, float delta, bool jumped) {
            prefetchNode = &self;
            prefetchNodeAlive = self.AliveToken();
            int ahead, behind = 0;
            bool populate = false;
            if (cacheWindow) {
                ahead = std::max(0, cacheWindow->CalculateAheadWindow(density, viewport));
                behind = std::max(0, cacheWindow->CalculateBehindWindow(density, viewport));
                populate = cacheWindow->IsNonScrollCachingEnabled();
            } else {
                std::int64_t sizes = 0;
                for (const auto& line : lines) sizes += line.size;
                ahead = DynamicCacheAhead(viewport, sizes / std::int64_t(lines.size()) + spacing);
            }
            const bool invalidated = !window || window->version != version || window->constraints != constraints ||
                window->density != density || window->slotSizes != slotSizes || window->crossSpacing != crossSpacing ||
                std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
                    auto old = windowLines.find(line.line);
                    return old != windowLines.end() && old->second != WindowLine{ KeyOf(line.first).value, line.size };
                });
            const bool forward = delta != 0 ? delta > 0 : (!window || window->forward);
            const bool newBudget = window && (window->ahead != ahead || window->behind != behind || window->populateAtRest != populate);
            const bool fill = delta != 0 || (!jumped && (invalidated ? populate : window->fill || (populate && newBudget)));
            if (invalidated || jumped) CancelPrefetch();
            window = WindowPlan{ version, constraints, density, slotSizes, crossSpacing, lines.front().line, lines.back().line,
                                 ahead, behind, startOverflow, endOverflow, forward, fill, populate, delta };
            for (const auto& line : lines) windowLines.insert_or_assign(line.line, WindowLine{ KeyOf(line.first).value, line.size });
            RefreshCacheWindow();
        }
        bool StaggeredFullSpan(int index, int lanes) const {
            int local = 0;
            const auto* iv = IntervalOf(index, local);
            return iv && iv->span && iv->span(local, lanes, lanes) >= lanes;
        }
        void RefreshStaggeredWindow();
        void FinishStaggeredItem(const PrefetchItem& request, int size) {
            if (staggeredRequest.get() != &request || request.cancelled) return;
            staggeredItems.insert_or_assign(request.index, WindowLine{ *request.key, size });
            staggeredRequest.reset();
            RefreshStaggeredWindow();
        }
        // onScroll and onVisibleItemsUpdated. distanceForward / Backward: how far the line to
        // prefetch is from the viewport edge; one more scroll by delta reaching it makes it urgent.
        template<typename CellsOf>
        void UpdatePrefetch(LayoutNode& self, float delta, int firstLine, int lastLine, int lineCount,
                            int distanceForward, int distanceBackward, const CellsOf& cellsOf) {
            prefetchNode = &self;
            prefetchNodeAlive = self.AliveToken();
            // evaluatePrefetchForCancellation: the line expected now is another one.
            if (prefetchLine != -1 && prefetchLine != (prefetchForward ? lastLine + 1 : firstLine - 1)) CancelPrefetch();
            const int previousCount = std::exchange(prefetchLastCount, count);
            const bool datasetChanged = previousCount >= 0 && previousCount != count;
            // A dataset append may expose a line that could not be scheduled at the old end.
            const float direction = delta != 0 ? delta : (datasetChanged ? prefetchLastDelta : 0.0f);
            if (delta != 0) prefetchLastDelta = delta;
            if (direction == 0) return;
            const bool forward = direction > 0;
            const int target = forward ? lastLine + 1 : firstLine - 1;
            if (target < 0 || target >= lineCount) return;
            if (target != prefetchLine) {
                // The other way: what was prefetched is not coming soon.
                if (forward != prefetchForward) CancelPrefetch();
                prefetchForward = forward;
                prefetchLine = target;
                for (auto& [i, cc] : cellsOf(target)) {
                    auto item = std::make_shared<PrefetchItem>();
                    item->core = weak_from_this();
                    item->index = i;
                    item->constraints = cc;
                    prefetching.push_back(item);
                    ui::PrefetchScheduler::Main().Schedule(item);
                }
            }
            if (delta != 0 && (forward ? distanceForward : distanceBackward) < std::abs(delta))
                for (auto& p : prefetching) p->urgent = true;   // markAsUrgent
        }
        // Prefetched slots no measure used stay composed, attached but not placed.
        void KeepPrefetched(const std::vector<const Slot*>& used, std::vector<LayoutNode*>& active) {
            for (auto it = prefetched.begin(); it != prefetched.end();) {
                auto sl = slots.find(*it);
                if (sl == slots.end() || std::find(used.begin(), used.end(), &sl->second) != used.end()) { it = prefetched.erase(it); continue; }
                if (std::find(active.begin(), active.end(), sl->second.holder.get()) == active.end()) active.push_back(sl->second.holder.get());
                ++it;
            }
        }

        // The user's content type (LazyListItemInfo.contentType), unset when none was given.
        std::optional<rt::Key> UserContentType(int index) const {
            int local = 0;
            if (const auto* iv = IntervalOf(index, local); iv && iv->contentType) return iv->contentType(local);
            return std::nullopt;
        }
        std::uint64_t ContentTypeOf(int index) const {
            int local = 0;
            if (const auto* iv = IntervalOf(index, local); iv && iv->contentType) return iv->contentType(local).value;
            return 0;
        }

        const LazyInterval* IntervalOf(int index, int& local) const {
            int base = 0;
            for (const auto& iv : intervals) {
                if (index < base + iv.count) { local = index - base; return &iv; }
                base += iv.count;
            }
            return nullptr;
        }
        // Keys are asked for once per index and content version (the key lambdas may be costly
        // or count calls); the version changes when the content lambdas do.
        const CachedKey& KeyEntry(int index) const {
            if (keyCacheVersion != version) { keyCache.clear(); keyCacheVersion = version; }
            auto it = keyCache.find(index);
            if (it != keyCache.end()) return it->second;
            int local = 0;
            CachedKey e{ rt::Key::Positional(), false };
            if (const auto* iv = IntervalOf(index, local); iv && iv->key) e = { iv->key(local), true };
            else e.key.value = std::uint64_t(index);   // getDefaultLazyLayoutKey
            return keyCache.emplace(index, e).first->second;
        }
        rt::Key UserKey(int index) const { return KeyEntry(index).key; }
        // The slot key: user keys and index keys kept apart.
        rt::Key KeyOf(int index) const {
            const CachedKey& e = KeyEntry(index);
            rt::Key k = e.key;
            k.value = e.user ? k.value * 31 + 0x51ed : std::uint64_t(index) * 2 + 1;
            return k;
        }
        // LazyLayoutNearestRangeState: keys are looked up near the first visible item only, a
        // window of 30 sliding in steps, with 100 items either side (NearestRangeKeyIndexMap).
        std::pair<int, int> NearestRange() const {
            constexpr int kWindow = 30, kExtra = 100;
            const int first = state ? std::max(0, state->m_Index.Peek()) : 0;
            const std::int64_t start = std::int64_t(kWindow) * (first / kWindow);
            const int from = int(std::max<std::int64_t>(start - kExtra, 0));
            const int to = int(std::min<std::int64_t>(start + kWindow + kExtra, count));   // exclusive
            return { from, to };
        }
        // LazyLayoutSemantics.IndexForKey scans the data, not just the range used to keep
        // the first item stable on remeasure. UI tests can scroll to any key this way.
        int IndexOfUserKey(const rt::Key& key) const {
            for (int i = 0; i < count; ++i) {
                const auto& entry = KeyEntry(i);
                if (entry.user && entry.key == key) return i;
            }
            return -1;
        }
        std::tuple<int, int, int> MeasuredViewport() const {
            const auto dims = [this](const auto& info) {
                return std::tuple{ vertical ? info.viewportSize.height : info.viewportSize.width,
                                   info.beforeContentPadding, info.afterContentPadding };
            };
            if (listState) return dims(listState->LayoutInfo());
            if (gridState) return dims(gridState->LayoutInfo());
            if (stagState) return dims(stagState->LayoutInfo());
            const auto& axis = state->m_Axis.Get();
            return { axis.viewport, axis.before, axis.after };
        }
        void Content(int index) const {
            int local = 0;
            if (const auto* iv = IntervalOf(index, local)) iv->content(iv->sticky ? index : local);
        }
        bool IsSticky(int index) const { int local = 0; const auto* iv = IntervalOf(index, local); return iv && iv->sticky; }
        // The last sticky header at or before `index`, or -1.
        int StickyAtOrBefore(int index) const {
            int base = 0, found = -1;
            for (const auto& iv : intervals) {
                if (base > index) break;
                if (iv.sticky) found = base;
                base += iv.count;
            }
            return found;
        }
        int IndexOfKey(rt::Key key, int hint) const {
            // findIndexByKey: the last known index first, then the nearest range.
            if (hint >= 0 && hint < count && KeyOf(hint).value == key.value) return hint;
            const auto [from, to] = NearestRange();
            for (int i = from; i < to; ++i) if (KeyOf(i).value == key.value) return i;
            return -1;
        }

        // spanOf: headers fill the line; spans are clamped to [1, slotsPerLine].
        int SpanOf(int index, int maxCurrent) const {
            if (!grid) return 1;
            int local = 0;
            const auto* iv = IntervalOf(index, local);
            if (!iv) return 1;
            if (iv->sticky) return slotsPerLine;
            if (!iv->span) return 1;
            return std::clamp(iv->span(local, maxCurrent, slotsPerLine), 1, slotsPerLine);
        }
        void UpdateLines() {
            regular = !grid || std::none_of(intervals.begin(), intervals.end(), [](const LazyInterval& iv) { return iv.span || iv.sticky; });
            if (regular) return;
            if (lineCacheVersion == version && lineCacheSlots == slotsPerLine) return;
            lineCacheVersion = version;
            lineCacheSlots = slotsPerLine;
            lineStarts.clear();
            int used = 0;
            for (int i = 0; i < count; ++i) {
                const int s = SpanOf(i, used == 0 ? slotsPerLine : slotsPerLine - used);
                if (used == 0 || used + s > slotsPerLine) { lineStarts.push_back(i); used = s; }
                else used += s;
                if (used >= slotsPerLine) used = 0;
            }
        }
        // In 64 bits: Int.MAX_VALUE items (an endless list) would overflow rounding up.
        int LineCount() const { return regular ? int((std::int64_t(count) + slotsPerLine - 1) / slotsPerLine) : int(lineStarts.size()); }
        int LineOf(int index) const {
            if (regular) return index / slotsPerLine;
            auto it = std::upper_bound(lineStarts.begin(), lineStarts.end(), index);
            return int(it - lineStarts.begin()) - 1;
        }
        int LineFirst(int line) const { return regular ? line * slotsPerLine : lineStarts[std::size_t(line)]; }
        int LineEnd(int line) const {
            if (regular) return int(std::min<std::int64_t>(count, (std::int64_t(line) + 1) * slotsPerLine));
            return line + 1 < int(lineStarts.size()) ? lineStarts[std::size_t(line) + 1] : count;
        }

        Slot& Compose(int index, rt::Dispatcher& d) {
            const rt::Key key = KeyOf(index);
            Slot& slot = slots[key.value];
            if (!slot.holder || slot.index != index || slot.contentVersion != version) {
                const auto type = ContentTypeOf(index);
                if (!slot.holder) TakeReusable(key.value, type, slot);
                slot.contentType = type;
            }
            if (!slot.holder) {
                slot.holder = std::make_unique<LayoutNode>();
                auto policy = std::make_shared<HolderPolicy>();
                // The core owns the slots, so it outlives their holders.
                policy->layout = [this] {
                    return HolderLayout{ !grid && !staggered, vertical, reverse, horizontalAlignment, verticalAlignment };
                };
                slot.policy = policy.get();
                slot.holder->SetMeasurePolicy(policy);
                slot.holder->SetForwardsChildRemeasure(true);
                slot.holder->SetZIndexFromChildren(true);   // in Compose the item itself is the list's child
                slot.composition = std::make_unique<rt::Composition>(*slot.holder, d);
            }
            slot.holder->SetLayoutDirection(direction);
            if (const HolderLayout now = slot.policy->layout(); !(slot.policy->laidOut == now)) {
                slot.policy->laidOut = now;
                slot.holder->RequestRemeasure();   // its content may be the same
            }
            if (holder && !slot.registry) slot.registry = holder->Open(SaveKey(key.value));
            slot.composition->SetParentContext(context);
            if (!slot.pin) slot.pin = std::make_shared<PinItem>(weak_from_this(), key);
            slot.pin->SetParent(parentPin);
            if (slot.index != index || slot.contentVersion != version) {
                slot.index = index;
                slot.contentVersion = version;
                rt::SaveableStateRegistry* reg = slot.registry.get();
                ItemAnim* anim = AnimFor(key.value).get();
                std::shared_ptr<ui::PinnableContainer> pin = slot.pin;
                slot.composition->SetContent([this, index, reg, anim, pin] {
                    auto* c = &rt::Composition::Here();
                    c->Provide(LocalItemParentSize, static_cast<const rt::State<IntSize>*>(&parentMaxSize), [this, index, reg, c, anim, pin] {
                        c->Provide(LocalItemAnim, anim, [this, index, reg, c, pin] {
                            c->Provide(ui::LocalPinnableContainer, pin, [this, index, reg, c] {
                                if (!reg) { Content(index); return; }
                                c->Provide(rt::LocalSaveableStateRegistry, reg, [this, index] { Content(index); });
                            });
                        });
                    });
                });
            }
            slot.composition->Recompose();
            return slot;
        }

        MeasureResult Measure(LayoutNode& self, MeasureScope& s, const Constraints& c);
    };

    void LazyCore::PrefetchItem::Cancel() {
        if (std::exchange(cancelled, true)) return;
        nested.Cancel();
        // A nested precomposition can still be parked when its parent is cancelled. A later
        // measure may have claimed it already, in which case it is no longer in `prefetched`.
        if (!premeasure && composed && key)
            if (auto c = core.lock(); c && c->prefetched.erase(*key)) c->RequestRemeasure();
    }

    // HandleAndRequestImpl.execute: compose, then premeasure, each only when the time left in the
    // frame covers what it took on average for this content type (or when urgent).
    bool LazyCore::PrefetchItem::Execute(ui::PrefetchRequestScope& scope) {
        auto c = core.lock();
        if (!c || cancelled || index >= c->count || c->prefetchNodeAlive.expired() || !c->prefetchNode->GetOwner()) return false;
        using Clock = std::chrono::steady_clock;
        const auto since = [](Clock::time_point t0) { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count(); };
        PrefetchTimes& times = c->prefetchTimes[c->ContentTypeOf(index)];
        const std::uint64_t itemKey = c->KeyOf(index).value;
        if (key && *key != itemKey) return false;
        auto fits = [&](std::int64_t time) { return scope.AvailableTimeNanos() > (urgent ? 0 : time); };
        if (!composed) {
            if (!fits(times.compose)) return true;
            const auto t0 = Clock::now();
            Slot& sl = c->Compose(index, rt::Dispatcher::Main());
            c->prefetched.insert(itemKey);
            // Attached, not placed: measured with the layout's owner and locals.
            LayoutNode& node = *c->prefetchNode;
            std::vector<LayoutNode*> children(node.Children().begin(), node.Children().end());
            if (std::find(children.begin(), children.end(), sl.holder.get()) == children.end()) {
                children.push_back(sl.holder.get());
                node.SetChildrenDuringMeasure(children);
            }
            times.compose = ui::AverageNanos(times.compose, since(t0));
            composed = true;
        }
        auto sl = c->slots.find(itemKey);
        if (sl == c->slots.end() || !sl->second.holder) return false;
        if (nested.Run(sl->second.holder.get(), scope, times.nestedCount, urgent)) return true;
        if (cancelled) return false;
        if (premeasure && !measured) {
            if (!fits(times.measure)) return true;
            sl = c->slots.find(itemKey);
            if (sl == c->slots.end() || !sl->second.holder) return false;
            const auto t0 = Clock::now();
            const auto& p = sl->second.holder->AsMeasurable().Measure(constraints);
            times.measure = ui::AverageNanos(times.measure, since(t0));
            measured = true;
            nested.UpdateCount(times.nestedCount);
            const int size = c->vertical ? p.Height() : p.Width();
            c->FinishWindowCell(*this, size);
            c->FinishStaggeredItem(*this, size);
        }
        return false;
    }

    namespace {
        void PinItem::Pin() {
            if (disposed) return;
            if (count++ == 0) {
                if (auto c = core.lock()) c->pinned[key.value] = key;
                parentHandle = parent;
                if (parentHandle) parentHandle->Pin();
            }
        }
        void PinItem::Release() {
            if (disposed || count == 0) return;
            if (--count == 0) Unpin(true);
        }
        void PinItem::Dispose() {
            if (disposed) return;
            disposed = true;
            if (count > 0) Unpin(false);
            count = 0;
        }
        void PinItem::Unpin(bool remeasure) {
            if (auto c = core.lock()) {
                c->pinned.erase(key.value);
                // Scrolled away meanwhile: the next measure lets it go.
                if (remeasure) c->RequestRemeasure();
            }
            if (parentHandle) { parentHandle->Release(); parentHandle = nullptr; }
        }
    }

    // --- state ------------------------------------------------------------------------------------

    rt::Task<> LazyStateBase::AwaitScrollDependencies() {
        if (m_Measured) co_return;
        auto waiter = std::make_shared<rt::Channel<bool>>(1);
        m_LayoutWaiters.push_back(waiter);
        co_await waiter->Next();   // `this` may be gone once resumed: the caller checks
    }

    float LazyStateBase::ConsumeScrollDelta(float delta) {
        if (!m_Node) return 0;
        if (delta < 0 && !m_CanBackward.Peek()) return 0;
        if (delta > 0 && !m_CanForward.Peek()) return 0;
        // The measure consumes the carried sub-pixel remainder too; report only this delta's part.
        const float carried = m_PendingScroll;
        m_PendingScroll += delta;
        m_LastConsumed = carried;
        m_Node->ForceRemeasure();
        return m_LastConsumed - carried;
    }

    void LazyStateBase::ScrollToItem(int index, int offset) {
        ScrollSession session(*this, {});
        if (!session.Current()) return;
        if (m_Index.Peek() != index || m_Offset.Peek() != offset) m_ResetItemAnimations = true;   // a jump, not a move
        m_Index.Set(index);
        m_Offset.Set(offset);
        m_HasFirstKey = false;
        m_PendingScroll = 0;
        // Upstream remeasures before returning (forceRemeasure = true), reading the items through
        // a derived state. Here the items are those of the last composition (the builder runs
        // in it, its captures may not outlive it), so the jump waits for the next measure, after
        // recomposition: data changed just before (an item added, then scrolled to) is seen.
        if (m_Node) m_Node->RequestRemeasure();
    }

    void LazyStateBase::RequestScrollToItem(int index, int offset) {
        StopScroll();
        if (m_Index.Peek() != index || m_Offset.Peek() != offset) m_ResetItemAnimations = true;   // a jump, not a move
        m_Index.Set(index);
        m_Offset.Set(offset);
        m_HasFirstKey = false;
        m_PendingScroll = 0;
        if (m_Node) m_Node->RequestRemeasure();
    }

    void LazyStateBase::SnapToItem(int index, int offset) {
        if (m_Index.Peek() != index || m_Offset.Peek() != offset) m_ResetItemAnimations = true;   // a jump, not a move
        m_Index.Set(index);
        m_Offset.Set(offset);
        m_HasFirstKey = false;
        m_PendingScroll = 0;
        if (m_Node) m_Node->ForceRemeasure();
    }

    // calculateDistanceTo: exact for composed items, else by the average visible line size
    // (LazyListScrollScope / LazyGridScrollScope).
    int LazyStateBase::DistanceTo(int index, int targetOffset) const {
        if (m_Lines.empty()) return 0;
        int d = 0;
        if (!Visible(index)) {
            int sum = 0;
            for (const auto& l : m_Lines) sum += l.size;
            const int average = sum / int(m_Lines.size()) + m_Spacing;
            const bool before = index < m_Index.Peek();
            const int linesDiff = (index - m_Index.Peek() + (m_SlotsPerLine - 1) * (before ? -1 : 1)) / m_SlotsPerLine;
            d = average * linesDiff - m_Offset.Peek();
        } else {
            for (const auto& l : m_Lines) if (index >= l.first && index <= l.last) { d = l.offset; break; }
        }
        return d + targetOffset;
    }

    rt::Task<> LazyStateBase::AnimateScrollToItem(int index, int scrollOffset) {
        // LazyLayoutScrollScope.animateScrollToItem: spring towards an estimate until the item is
        // visible, then seek the exact distance; each animation continues the last one's velocity
        // from its last frame (sequentialAnimation), so the whole scroll is one smooth motion.
        constexpr int kTeleport = 100;   // numOfItemsForTeleport
        const float targetDistance = 2500 * m_Density, boundDistance = 1500 * m_Density, minDistance = 50 * m_Density;
        bool stopped = false;
        ScrollSession session(*this, [&] { stopped = true; });
        if (!session.Current()) co_return;
        index = std::max(0, index);
        // AnimationState.copy(value = 0): the velocity and frame times carry over.
        auto restart = [](const anim::AnimationState& from) {
            auto next = std::make_unique<anim::AnimationState>(anim::Vec{ 0 }, from.Velocity(), 1);
            next->SetFrameTimes(from.LastFrameTimeNanos(), from.FinishedTimeNanos());
            return next;
        };
        auto state = std::make_unique<anim::AnimationState>(0.0f);
        std::optional<int> found;   // the item's offset once visible (ItemFoundInScroll)
        if (Visible(index)) found = DistanceTo(index);
        const bool forward = index > m_Index.Peek();
        auto overshot = [&] {
            const int first = m_Index.Peek(), off = m_Offset.Peek();
            return forward ? (first > index || (first == index && off > scrollOffset))
                           : (first < index || (first == index && off < scrollOffset));
        };
        bool loop = !found;
        int loops = 1;
        while (loop && m_TotalItems > 0) {
            const int expected = DistanceTo(index) + scrollOffset;
            const float target = std::abs(float(expected)) < targetDistance
                ? (forward ? 1.0f : -1.0f) * std::max(std::abs(float(expected)), minDistance)
                : (forward ? targetDistance : -targetDistance);
            state = restart(*state);
            float prev = 0;
            co_await anim::AnimateTo(*state, target, anim::Spring(), state->Velocity()[0] != 0, [&](anim::AnimationScope& sc) {
                if (stopped) { sc.CancelAnimation(); return; }
                const float value = sc.value[0];
                if (!Visible(index)) {
                    const float coerced = target > 0 ? std::min(value, target) : std::max(value, target);
                    const float delta = coerced - prev;
                    const float consumed = ScrollBy(delta);
                    if (!Visible(index) && !overshot()) {
                        if (std::abs(delta - consumed) > 0.5f) { loop = false; sc.CancelAnimation(); return; }   // hit the end
                        prev += delta;
                        if (forward ? value > boundDistance : value < -boundDistance) sc.CancelAnimation();
                        if (forward) {
                            if (loops >= 2 && index - LastVisibleIndex() > kTeleport) SnapToItem(index - kTeleport, 0);
                        } else {
                            if (loops >= 2 && m_Index.Peek() - index > kTeleport) SnapToItem(index + kTeleport, 0);
                        }
                    }
                }
                if (overshot()) {
                    SnapToItem(index, scrollOffset);
                    loop = false;
                    sc.CancelAnimation();
                } else if (Visible(index)) {
                    found = DistanceTo(index);
                    loop = false;
                    sc.CancelAnimation();
                }
            });
            if (stopped) co_return;
            ++loops;
        }
        if (!found) co_return;
        // Seek: the exact distance, continuing with the velocity so far.
        const float target = float(*found + scrollOffset);
        state = restart(*state);
        float prev = 0;
        co_await anim::AnimateTo(*state, target, anim::Spring(), state->Velocity()[0] != 0, [&](anim::AnimationScope& sc) {
            if (stopped) { sc.CancelAnimation(); return; }
            const float value = sc.value[0];
            const float coerced = target > 0 ? std::min(value, target) : target < 0 ? std::max(value, target) : 0.0f;
            const float delta = coerced - prev;
            const float consumed = ScrollBy(delta);
            if (std::abs(delta - consumed) > 0.5f || coerced != value) sc.CancelAnimation();
            prev += delta;
        });
        if (stopped) co_return;
        SnapToItem(index, scrollOffset);
    }

    // --- measure ----------------------------------------------------------------------------------

    // --- staggered grids (LazyStaggeredGridMeasure, simplified: lanes from a cached prefix) -----

    void LazyCore::RefreshStaggeredWindow() {
        using LI = StaggeredLaneInfo;
        const auto& plan = *staggeredWindow;
        const int laneCount = int(plan.lanes.size());
        const auto spansAll = [&](int index) { return StaggeredFullSpan(index, laneCount); };
        struct Edge { int index, space; };
        std::vector<Edge> edges;
        edges.reserve(plan.lanes.size());
        std::set<std::uint64_t> keep;
        std::set<int> remembered;
        auto walk = [&](bool forward, int budget, bool schedule) -> std::pair<int, int> {
            edges.clear();
            for (const auto& lane : plan.lanes)
                edges.push_back(forward ? Edge{lane.last, budget - lane.endOverflow} : Edge{lane.first, budget - lane.startOverflow});
            for (;;) {
                auto edge = std::max_element(edges.begin(), edges.end(), [](Edge a, Edge b) { return a.space < b.space; });
                if (edge == edges.end() || edge->space <= 0) return { -1, -1 };
                const int lane = int(edge - edges.begin());
                int next = -1;
                if (forward) {
                    if (edge->index >= 0 && edge->index < count - 1)
                        next = std::max(edge->index + 1, stagLaneInfo.FindNextItemIndex(edge->index, lane));
                } else if (edge->index >= laneCount) {
                    next = stagLaneInfo.FindPreviousItemIndex(edge->index, lane);
                    if (next < 0) next = edge->index - 1;
                }
                if (next < 0 || next >= count) { edge->space = 0; continue; }
                auto item = staggeredItems.find(next);
                const bool full = spansAll(next);
                if (item == staggeredItems.end()) {
                    if (!schedule) { edge->space = 0; continue; }
                    if (full || stagLaneInfo.GetLane(next) == LI::kLaneUnset)
                        stagLaneInfo.SetLane(next, full ? LI::kLaneFullSpan : lane);
                    return { next, lane };
                }
                keep.insert(item->second.firstKey);
                remembered.insert(next);
                if (full) {
                    const auto space = std::min_element(edges.begin(), edges.end(), [](Edge a, Edge b) { return a.space < b.space; })->space;
                    // A full span advances all lanes, except those already past it.
                    for (auto& other : edges)
                        if (forward ? other.index < next : other.index > next) other = { next, std::max(0, space) - item->second.size };
                } else {
                    *edge = { next, edge->space - item->second.size };
                }
            }
        };
        walk(!plan.forward, plan.behind, false);
        const auto [next, lane] = plan.fill ? walk(plan.forward, plan.ahead, true) : std::pair{ -1, -1 };
        Constraints constraints;
        if (next >= 0) {
            const int cross = spansAll(next) ? plan.positions.back() + plan.sizes.back() - plan.positions.front()
                                             : plan.sizes[std::size_t(lane)];
            constraints = vertical ? Constraints{ cross, cross, 0, Constraints::Infinity } : Constraints{ 0, Constraints::Infinity, cross, cross };
        }
        if (staggeredRequest && (staggeredRequest->index != next || staggeredRequest->constraints != constraints)) {
            staggeredRequest->Cancel();
            staggeredRequest.reset();
        }
        if (next >= 0) {
            if (!staggeredRequest) {
                staggeredRequest = std::make_shared<PrefetchItem>();
                staggeredRequest->index = next;
                staggeredRequest->key = KeyOf(next).value;
                staggeredRequest->constraints = constraints;
                staggeredRequest->core = weak_from_this();
                ui::PrefetchScheduler::Main().Schedule(staggeredRequest);
            }
            if (staggeredRequest->composed) keep.insert(*staggeredRequest->key);
            const auto& boundary = plan.lanes[std::size_t(lane)];
            if (plan.delta != 0 && std::abs(plan.delta) >= (plan.forward ? boundary.endOverflow : boundary.startOverflow))
                staggeredRequest->MarkAsUrgent();
        }
        // Retain measurements for the visible range too, so the behind window can grow on scroll.
        std::vector<std::pair<int, int>> visibleRanges;
        for (const auto& l : plan.lanes) if (l.first >= 0 && l.last >= 0) visibleRanges.emplace_back(l.first, l.last);
        std::erase_if(staggeredItems, [&](const auto& entry) {
            const int i = entry.first;
            return !remembered.contains(i) && std::none_of(visibleRanges.begin(), visibleRanges.end(),
                [i](const auto& range) { return i >= range.first && i <= range.second; });
        });
        prefetched = std::move(keep);
    }

    // LazyStaggeredGridMeasure: each lane keeps its first item and its offset; scrolling back
    // finds earlier items lane by lane (StaggeredLaneInfo remembers assignments), so a far
    // scrollToItem never measures the items before the target.
    MeasureResult LazyCore::MeasureStaggered(LayoutNode& self, MeasureScope& s, const Constraints& c) {
        using LI = StaggeredLaneInfo;
        LazyStateBase& st = *state;
        st.m_Node = &self;
        const PassInfo pass = BeginPass(self, s, st);
        rt::Dispatcher& d = rt::Dispatcher::Main();
        const int mainMax = vertical ? c.maxHeight : c.maxWidth;
        const int crossMax = vertical ? c.maxWidth : c.maxHeight;
        const auto dir = s.Direction();
        const auto start = contentPadding.CalculateStartPadding(dir), end = contentPadding.CalculateEndPadding(dir);
        // before / after: the padding at the scroll start / end (swapped by reverseLayout).
        const int padStart = s.RoundToPx(vertical ? contentPadding.top : start);
        const int padEnd = s.RoundToPx(vertical ? contentPadding.bottom : end);
        const int before = reverse ? padEnd : padStart;
        const int after = reverse ? padStart : padEnd;
        const int crossBefore = s.RoundToPx(vertical ? start : contentPadding.top);
        const int crossPad = crossBefore + s.RoundToPx(vertical ? end : contentPadding.bottom);
        const int spacing = s.RoundToPx(mainSpacing);
        const int crossAvailable = std::max(0, crossMax - crossPad);
        const int crossSpacing = s.RoundToPx(crossArrangement.Spacing());
        std::vector<int> sizes = cells.CellSizes(s, crossAvailable, crossSpacing), positions(sizes.size(), 0);
        crossArrangement.Arrange(s, crossAvailable, sizes, LayoutDirection::Ltr, positions);
        const int lanes = int(sizes.size());
        slotsPerLine = lanes;
        const int viewport = mainMax - before - after;   // mainAxisAvailableSize
        const int emptyWidth = c.ConstrainWidth(s.RoundToPx(Dp(start.value + end.value)));
        const int emptyHeight = c.ConstrainHeight(s.RoundToPx(Dp(contentPadding.top.value + contentPadding.bottom.value)));

        if (count == 0 || lanes == 0) {
            CancelPrefetch();
            // Removed items with a fade out keep fading where they were, and the layout keeps
            // room for them (LazyStaggeredGridMeasure's empty case runs the animator too).
            if (!pass.approach) ResetItemAnimations(st);
            AnimFrame af = pass.approach ? lookaheadAnimations : AnimBegin({});
            std::vector<std::pair<Placeable*, std::shared_ptr<ItemAnim>>> fading;
            int ew = emptyWidth, eh = emptyHeight;
            if (af.animating && !af.disappearing.empty()) {
                if (!pass.lookingAhead) {
                    const int need = FadingMainSize(af.disappearing, vertical, reverse, 0);
                    if (vertical) eh = std::max(eh, c.ConstrainHeight(need)); else ew = std::max(ew, c.ConstrainWidth(need));
                }
                const int m = vertical ? eh : ew;
                if (pass.approach) MeasureApproachAnimations(af, fading);
                else AnimPlace(self, af, {}, IntOffset{}, m, reverse, spacing, 0, reverse ? m : 0, reverse ? 0 : m, pass, 0, fading);
            }
            std::vector<LayoutNode*> nowActive;
            std::vector<const Slot*> used;
            for (auto& [k, a] : af.disappearing) {
                Slot& slot = slots.at(k);
                nowActive.push_back(slot.holder.get());
                used.push_back(&slot);
                if (!pass.lookingAhead) slot.policy->approachSpace.reset();
            }
            KeepForOtherPass(pass, used, nowActive);
            self.SetChildrenDuringMeasure(nowActive);   // detach before the slots free the nodes
            for (auto it = slots.begin(); it != slots.end();) {
                if (std::find(nowActive.begin(), nowActive.end(), it->second.holder.get()) != nowActive.end()) { ++it; continue; }
                DisposeSlot(it->first, it->second);
                it = slots.erase(it);
            }
            for (auto it = anims.begin(); it != anims.end();) {
                if (!slots.count(it->first) && !it->second->Busy()) it = anims.erase(it);
                else ++it;
            }
            if (pass.lookingAhead) CacheLookaheadAnimations(af);
            const auto layoutFading = [&] {
                if (fading.empty()) return s.Layout(ew, eh);
                std::vector<std::pair<Placeable*, std::shared_ptr<ItemAnim>>> out = fading;
                return s.Layout(ew, eh, [out](PlacementScope& place) {
                    place.WithMotionFrameOfReferencePlacement([&] {
                        for (const auto& [p, a] : out) place.PlaceRelative(*p, a->target.x, a->target.y);
                    });
                });
            };
            if (pass.approach) return layoutFading();
            st.m_Lines.clear();
            st.m_TotalItems = 0;
            st.m_LastConsumed = st.m_PendingScroll = 0;
            st.OnEmptyLayout();
            NoteEmptyLayout();
            animMainSize = vertical ? eh : ew;
            st.SetCanScroll(false);
            if (stagState) {   // LazyStaggeredGridMeasure without items: the viewport alone
                LazyGridLayoutInfo info;
                info.viewportStartOffset = -before;
                info.viewportEndOffset = mainMax - before;
                info.viewportSize = { ew, eh };
                info.orientation = vertical ? Orientation::Vertical : Orientation::Horizontal;
                info.beforeContentPadding = before;
                info.afterContentPadding = after;
                info.mainAxisItemSpacing = spacing;
                info.reverseLayout = reverse;
                info.maxSpan = lanes;
                if (!(stagState->m_Info.Peek() == info)) stagState->m_Info.Set(std::move(info));
            }
            st.FinishMeasure();
            return layoutFading();
        }

        // --- measured items (cached by index, lane and span for this pass) ---
        struct SpanR { int start, size; bool Full() const { return size != 1; } int LaneInfo() const { return Full() ? LI::kLaneFullSpan : start; } };
        struct SItem { int index, lane, span, size, sws; Placeable* p; Constraints constraints; bool visible = true; int main = 0, cross = 0; Slot* slot = nullptr; };
        std::deque<SItem> pool;
        std::map<std::tuple<int, int, int>, SItem*> cache;
        std::vector<LayoutNode*> active;
        for (auto& [k, sl] : slots) if (sl.holder) active.push_back(sl.holder.get());   // no detaching mid-measure
        auto isFull = [&](int i) { return StaggeredFullSpan(i, lanes); };
        auto spanRange = [&](int i, int lane) { return isFull(i) ? SpanR{ 0, lanes } : SpanR{ lane, 1 }; };
        auto getAndMeasure = [&](int i, SpanR span) -> SItem& {
            const int start = std::min(span.start, lanes - 1), size = std::min(span.size, lanes - start);
            auto key = std::make_tuple(i, start, size);
            if (auto it = cache.find(key); it != cache.end()) return *it->second;
            Slot& sl = Compose(i, d);
            if (std::find(active.begin(), active.end(), sl.holder.get()) == active.end()) active.push_back(sl.holder.get());
            self.SetChildrenDuringMeasure(active);
            const int cw = size == 1 ? sizes[std::size_t(start)]
                                     : positions[std::size_t(start + size - 1)] + sizes[std::size_t(start + size - 1)] - positions[std::size_t(start)];
            const Constraints ic = vertical ? Constraints{ cw, cw, 0, Constraints::Infinity } : Constraints{ 0, Constraints::Infinity, cw, cw };
            Placeable& p = ItemMeasurable(*sl.holder, KeyOf(i).value, pass).Measure(ic);
            const int mainSize = vertical ? p.Height() : p.Width();
            pool.push_back({ i, start, size, mainSize, mainSize + spacing, &p, ic });
            pool.back().slot = &sl;
            cache[key] = &pool.back();
            return pool.back();
        };
        auto maxIn = [](const std::vector<int>& v, SpanR r) { int m = std::numeric_limits<int>::min(); for (int l = r.start; l < r.start + r.size; ++l) m = std::max(m, v[std::size_t(l)]); return m; };
        auto offsetBy = [](std::vector<int>& v, int delta) { for (int& x : v) x += delta; };
        auto indexOfMin = [](const std::vector<int>& v, int minBound = std::numeric_limits<int>::min()) {
            int result = -1, mn = std::numeric_limits<int>::max();
            // Values in (minBound, min): IntArray.indexOfMinValue.
            for (int i = 0; i < int(v.size()); ++i) if (v[std::size_t(i)] > minBound && v[std::size_t(i)] < mn) { mn = v[std::size_t(i)]; result = i; }
            return result;
        };
        auto indexOfMax = [](const std::vector<int>& v) {
            int result = -1, mx = std::numeric_limits<int>::min();
            for (int i = 0; i < int(v.size()); ++i) if (mx < v[std::size_t(i)]) { mx = v[std::size_t(i)]; result = i; }
            return result;
        };

        // fillNearestIndices: the lanes around `itemIndex` (previous lanes take earlier items).
        auto fillNearest = [&](int itemIndex) {
            std::vector<int> idx(std::size_t(lanes), 0);
            if (isFull(itemIndex)) { std::fill(idx.begin(), idx.end(), itemIndex); return idx; }
            stagLaneInfo.EnsureValidIndex(itemIndex + lanes);
            const int prevLane = stagLaneInfo.GetLane(itemIndex);
            const int target = prevLane == LI::kLaneUnset || prevLane == LI::kLaneFullSpan ? 0 : std::min(prevLane, lanes);
            int current = itemIndex;
            for (int lane = target - 1; lane >= 0; --lane) {
                idx[std::size_t(lane)] = stagLaneInfo.FindPreviousItemIndex(current, lane);
                if (idx[std::size_t(lane)] == LI::kLaneUnset) { std::fill(idx.begin(), idx.begin() + lane, -1); break; }
                current = idx[std::size_t(lane)];
            }
            idx[std::size_t(std::min(target, lanes - 1))] = itemIndex;
            current = itemIndex;
            for (int lane = target + 1; lane < lanes; ++lane) {
                idx[std::size_t(lane)] = stagLaneInfo.FindNextItemIndex(current, lane);
                current = idx[std::size_t(lane)];
            }
            return idx;
        };

        // --- the scroll position: per-lane first items and offsets ---
        if (sizes != stagLaneSizes) { stagLaneSizes = sizes; }
        if (int(stagIndices.size()) != lanes) {
            // Initial state or a resized grid: lanes after the known ones start after them.
            stagLaneInfo.Reset();
            std::vector<int> idx(static_cast<std::size_t>(lanes)), off(static_cast<std::size_t>(lanes));
            for (int lane = 0; lane < lanes; ++lane) {
                idx[std::size_t(lane)] = lane < int(stagIndices.size()) && stagIndices[std::size_t(lane)] != LI::kLaneUnset ? stagIndices[std::size_t(lane)]
                                       : lane == 0 ? 0 : maxIn(idx, { 0, lane }) + 1;
                stagLaneInfo.SetLane(idx[std::size_t(lane)], lane);
                off[std::size_t(lane)] = lane < int(stagOffsets.size()) ? stagOffsets[std::size_t(lane)] : lane == 0 ? 0 : off[std::size_t(lane - 1)];
            }
            stagIndices = std::move(idx);
            stagOffsets = std::move(off);
        }
        if (!st.m_HasFirstKey) {
            // scrollToItem / requestScrollToItem (snapToItemInternal): a visible target moves the
            // offsets by its distance; otherwise the lanes are filled around it.
            const int target = std::clamp(st.m_Index.Peek(), 0, count - 1), scrollOffset = st.m_Offset.Peek();
            auto vis = stagVisibleOffsets.find(target);
            if (vis != stagVisibleOffsets.end()) {
                for (int& o : stagOffsets) o += vis->second + scrollOffset;
            } else {
                stagIndices = fillNearest(target);
                std::fill(stagOffsets.begin(), stagOffsets.end(), scrollOffset);
            }
        } else {
            // updateScrollPositionIfTheFirstItemWasMoved: keep the first item by key.
            const int found = IndexOfKey(st.m_FirstKey, stagIndices.empty() ? 0 : stagIndices[0]);
            if (found >= 0 && std::find(stagIndices.begin(), stagIndices.end(), found) == stagIndices.end()) stagIndices = fillNearest(found);
        }

        // --- measure (LazyStaggeredGridMeasureContext.measure) ---
        const float pending = pass.approach ? 0.0f : st.m_PendingScroll;
        if (!pass.approach) st.m_PendingScroll = 0;
        const int wholeDelta = RoundJava(pending);
        struct Out {
            bool restart = false;
            int scrollDelta = 0;
            std::vector<int> fi, fo, ci, co;
            std::vector<SItem*> visibleItems;
            std::vector<std::deque<SItem*>> measured;
            std::vector<int> scrollOffsets;
        };
        auto measure = [&](int initialScrollDelta, std::vector<int> fi, std::vector<int> fo, bool canRestart) -> Out {
            Out out;
            const int itemCount = count;
            int scrollDelta = initialScrollDelta;
            // ensureIndicesInRange (last lanes keep the last items)
            for (int i = lanes - 1; i >= 0; --i) {
                while (fi[std::size_t(i)] >= itemCount || !stagLaneInfo.AssignedToLane(fi[std::size_t(i)], i)) fi[std::size_t(i)] = stagLaneInfo.FindPreviousItemIndex(fi[std::size_t(i)], i);
                if (fi[std::size_t(i)] >= 0) {
                    const int itemIndex = fi[std::size_t(i)];
                    if (!isFull(itemIndex)) {
                        int lane = i;
                        if (stagLaneInfo.GetLane(itemIndex) == LI::kLaneFullSpan) {
                            const int targetLane = int(std::find(fi.begin(), fi.end(), itemIndex) - fi.begin());
                            for (int l = targetLane + 1; l <= i; ++l) if (fi[std::size_t(l)] == itemIndex) fi[std::size_t(l)] = stagLaneInfo.FindPreviousItemIndex(itemIndex, l);
                            lane = targetLane;
                        }
                        stagLaneInfo.SetLane(itemIndex, lane);
                    }
                }
            }
            offsetBy(fo, -scrollDelta);
            std::vector<std::deque<SItem*>> measured(static_cast<std::size_t>(lanes));
            offsetBy(fo, -before);
            auto hasSpaceBeforeFirst = [&] {
                for (int lane = 0; lane < lanes; ++lane) if (fo[std::size_t(lane)] < std::max(-spacing, 0) && fi[std::size_t(lane)] > 0) return true;
                return false;
            };
            int laneToCheckForGaps = -1;
            while (hasSpaceBeforeFirst()) {
                const int laneIndex = indexOfMax(fi);
                const int itemIndex = fi[std::size_t(laneIndex)];
                for (int i = 0; i < lanes; ++i)
                    if (fi[std::size_t(i)] != fi[std::size_t(laneIndex)] && fo[std::size_t(i)] < fo[std::size_t(laneIndex)]) fo[std::size_t(i)] = fo[std::size_t(laneIndex)];
                const int previous = stagLaneInfo.FindPreviousItemIndex(itemIndex, laneIndex);
                if (previous < 0) { laneToCheckForGaps = laneIndex; break; }
                const SpanR span = spanRange(previous, laneIndex);
                stagLaneInfo.SetLane(previous, span.LaneInfo());
                SItem& item = getAndMeasure(previous, span);
                const int offset = maxIn(fo, span);
                const std::vector<int>* gaps = span.Full() ? stagLaneInfo.GetGaps(previous) : nullptr;
                for (int lane = span.start; lane < span.start + span.size; ++lane) {
                    fi[std::size_t(lane)] = previous;
                    fo[std::size_t(lane)] = offset + item.sws + (gaps ? (*gaps)[std::size_t(lane)] : 0);
                }
            }
            auto misalignedStart = [&](int ref) {
                for (int lane = 0; lane < lanes; ++lane)
                    if (stagLaneInfo.FindPreviousItemIndex(fi[std::size_t(lane)], lane) == LI::kLaneUnset && fo[std::size_t(lane)] != fo[std::size_t(ref)]) return true;
                for (int lane = 0; lane < lanes; ++lane)
                    if (stagLaneInfo.FindPreviousItemIndex(fi[std::size_t(lane)], lane) != LI::kLaneUnset && fo[std::size_t(lane)] >= fo[std::size_t(ref)]) return true;
                const int firstLane = stagLaneInfo.GetLane(0);
                return firstLane != 0 && firstLane != LI::kLaneUnset && firstLane != LI::kLaneFullSpan;
            };
            const int minOffset = -before;
            if (fo[0] < minOffset) {
                const int notConsumed = minOffset - fo[0];
                offsetBy(fo, minOffset - fo[0]);
                scrollDelta -= notConsumed;
            }
            offsetBy(fo, before);
            if (laneToCheckForGaps == -1) {
                auto it = std::find(fi.begin(), fi.end(), 0);
                laneToCheckForGaps = it == fi.end() ? -1 : int(it - fi.begin());
            }
            if (laneToCheckForGaps != -1 && misalignedStart(laneToCheckForGaps) && canRestart) {
                stagLaneInfo.Reset();
                out.restart = true;
                out.scrollDelta = scrollDelta;
                out.fi.assign(std::size_t(lanes), -1);
                out.fo.assign(std::size_t(lanes), fo[std::size_t(laneToCheckForGaps)]);
                return out;
            }
            std::vector<int> ci = fi, co(static_cast<std::size_t>(lanes));
            for (int lane = 0; lane < lanes; ++lane) co[std::size_t(lane)] = -fo[std::size_t(lane)];
            const int minVisibleOffset = minOffset + spacing;
            const int maxOffset = std::max(0, viewport + after);
            auto place = [&](SItem& item, SpanR span, int offset, std::vector<int>* gaps) {
                for (int lane = span.start; lane < span.start + span.size; ++lane) {
                    if (gaps) (*gaps)[std::size_t(lane)] = offset - co[std::size_t(lane)];
                    co[std::size_t(lane)] = offset + item.sws;
                    ci[std::size_t(lane)] = item.index;
                    measured[std::size_t(lane)].push_back(&item);
                }
                if (offset < minVisibleOffset && co[std::size_t(span.start)] <= minVisibleOffset) item.visible = false;
            };
            // The items the lanes start with, in index order (their lanes depend on earlier ones).
            int initialMeasured = 0;
            int initialLane = indexOfMin(ci);
            while (initialLane != -1 && initialMeasured < lanes) {
                const int itemIndex = ci[std::size_t(initialLane)];
                const int laneIndex = initialLane;
                initialLane = indexOfMin(ci, itemIndex);
                ++initialMeasured;
                if (itemIndex < 0) continue;
                const SpanR span = spanRange(itemIndex, laneIndex);
                SItem& item = getAndMeasure(itemIndex, span);
                stagLaneInfo.SetLane(itemIndex, span.LaneInfo());
                const int offset = maxIn(co, span);
                std::vector<int> gaps;
                if (span.Full()) { const auto* g = stagLaneInfo.GetGaps(itemIndex); gaps = g ? *g : std::vector<int>(std::size_t(lanes), 0); }
                place(item, span, offset, span.Full() ? &gaps : nullptr);
                if (span.Full()) { stagLaneInfo.SetGaps(itemIndex, &gaps); initialMeasured = lanes; }
            }
            // Then forward until the viewport is full (at least one item).
            auto allEmpty = [&] { for (auto& q : measured) if (!q.empty()) return false; return true; };
            auto needMore = [&] { for (int v : co) if (v < maxOffset || v <= 0) return true; return false; };
            while (needMore() || allEmpty()) {
                const int lane = indexOfMin(co);
                const int itemIndex = *std::max_element(ci.begin(), ci.end()) + 1;
                if (itemIndex >= itemCount || lane < 0) break;
                const SpanR span = spanRange(itemIndex, lane);
                stagLaneInfo.SetLane(itemIndex, span.LaneInfo());
                SItem& item = getAndMeasure(itemIndex, span);
                const int offset = maxIn(co, span);
                std::vector<int> gaps;
                if (span.Full()) { const auto* g = stagLaneInfo.GetGaps(itemIndex); gaps = g ? *g : std::vector<int>(std::size_t(lanes), 0); }
                place(item, span, offset, span.Full() ? &gaps : nullptr);
                stagLaneInfo.SetGaps(itemIndex, span.Full() ? &gaps : nullptr);
            }
            // Drop items measured only to position the others.
            for (int lane = 0; lane < lanes; ++lane) {
                auto& q = measured[std::size_t(lane)];
                while (q.size() > 1 && !q.front()->visible) {
                    SItem* item = q.front();
                    q.pop_front();
                    const std::vector<int>* gaps = item->span != 1 ? stagLaneInfo.GetGaps(item->index) : nullptr;
                    fo[std::size_t(lane)] -= item->sws + (gaps ? (*gaps)[std::size_t(lane)] : 0);
                }
                fi[std::size_t(lane)] = q.empty() ? LI::kLaneUnset : q.front()->index;
            }
            if (std::find(ci.begin(), ci.end(), itemCount - 1) != ci.end()) offsetBy(co, -spacing);   // no spacing after the last
            // Short of the end: scroll back, filling the start.
            if (std::all_of(co.begin(), co.end(), [&](int v) { return v < viewport; })) {
                const int maxLane = indexOfMax(co);
                const int toScrollBack = viewport - co[std::size_t(maxLane)];
                offsetBy(fo, -toScrollBack);
                offsetBy(co, toScrollBack);
                bool gapDetected = false;
                while (std::any_of(fo.begin(), fo.end(), [&](int v) { return v < before; })) {
                    int laneIndex = indexOfMin(fo);
                    const int nextLane = indexOfMax(fi);
                    if (laneIndex != nextLane) {
                        if (fo[std::size_t(laneIndex)] == fo[std::size_t(nextLane)]) laneIndex = nextLane;
                        else gapDetected = true;
                    }
                    const int currentIndex = fi[std::size_t(laneIndex)] == -1 ? itemCount : fi[std::size_t(laneIndex)];
                    const int previous = stagLaneInfo.FindPreviousItemIndex(currentIndex, laneIndex);
                    if (previous < 0) {
                        if ((gapDetected || misalignedStart(laneIndex)) && canRestart) {
                            stagLaneInfo.Reset();
                            out.restart = true;
                            out.scrollDelta = scrollDelta;
                            out.fi.assign(std::size_t(lanes), -1);
                            out.fo.assign(std::size_t(lanes), fo[std::size_t(laneIndex)]);
                            return out;
                        }
                        break;
                    }
                    const SpanR span = spanRange(previous, laneIndex);
                    stagLaneInfo.SetLane(previous, span.LaneInfo());
                    SItem& item = getAndMeasure(previous, span);
                    const int offset = maxIn(fo, span);
                    const std::vector<int>* gaps = span.Full() ? stagLaneInfo.GetGaps(previous) : nullptr;
                    for (int lane = span.start; lane < span.start + span.size; ++lane) {
                        if (fo[std::size_t(lane)] != offset) gapDetected = true;
                        measured[std::size_t(lane)].push_front(&item);
                        fi[std::size_t(lane)] = previous;
                        fo[std::size_t(lane)] = offset + item.sws + (gaps ? (*gaps)[std::size_t(lane)] : 0);
                    }
                }
                if (gapDetected && canRestart) {
                    stagLaneInfo.Reset();
                    out.restart = true;
                    out.scrollDelta = scrollDelta;
                    out.fi = fi;
                    out.fo = fo;
                    return out;
                }
                scrollDelta += toScrollBack;
                const int minLane = indexOfMin(fo);
                if (minLane >= 0 && fo[std::size_t(minLane)] < 0) {
                    const int v = fo[std::size_t(minLane)];
                    scrollDelta += v;
                    offsetBy(co, v);
                    offsetBy(fo, -v);
                }
            }
            std::vector<int> scrollOffsets(static_cast<std::size_t>(lanes));
            for (int lane = 0; lane < lanes; ++lane) scrollOffsets[std::size_t(lane)] = -fo[std::size_t(lane)];
            // Items fully inside the start padding do not count for the scroll position.
            if (before > spacing) {
                for (int lane = 0; lane < lanes; ++lane) {
                    auto& q = measured[std::size_t(lane)];
                    for (std::size_t i = 0; i < q.size(); ++i) {
                        const std::vector<int>* gaps = stagLaneInfo.GetGaps(q[i]->index);
                        const int size = q[i]->sws + (gaps ? (*gaps)[std::size_t(lane)] : 0);
                        if (i + 1 != q.size() && fo[std::size_t(lane)] != 0 && fo[std::size_t(lane)] >= size) {
                            fo[std::size_t(lane)] -= size;
                            fi[std::size_t(lane)] = q[i + 1]->index;
                        } else {
                            break;
                        }
                    }
                }
            }
            out.scrollDelta = scrollDelta;
            out.fi = std::move(fi);
            out.fo = std::move(fo);
            out.ci = std::move(ci);
            out.co = std::move(co);
            out.measured = std::move(measured);
            out.scrollOffsets = std::move(scrollOffsets);
            return out;
        };
        // Compose's scroll delta is negative going forward; kiln's is positive.
        Out out = measure(-wholeDelta, stagIndices, stagOffsets, true);
        if (out.restart) out = measure(out.scrollDelta, out.fi, out.fo, false);
        const int minOffset = -before, maxOffset = std::max(0, viewport + after);
        // LazyStaggeredGridMeasure wraps its main axis to the deepest lane plus padding. The
        // maximum available size still controls which items are visible during this pass.
        const auto contentMain = std::int64_t(*std::max_element(out.co.begin(), out.co.end())) + before + after;
        int measuredMain = int(std::clamp<std::int64_t>(contentMain, vertical ? c.minHeight : c.minWidth, mainMax));
        const int measuredCross = crossMax == Constraints::Infinity ? crossPad : crossMax;
        int w = vertical ? c.ConstrainWidth(measuredCross) : measuredMain;
        int h = vertical ? measuredMain : c.ConstrainHeight(measuredCross);

        // calculateVisibleItems: positions in index order across the lanes.
        std::vector<int> visible;
        std::map<int, SItem*> byIndex;
        {
            auto lanesQ = out.measured;
            std::vector<int> offs = out.scrollOffsets;
            for (;;) {
                int laneIndex = -1, best = std::numeric_limits<int>::max();
                for (int l = 0; l < lanes; ++l) if (!lanesQ[std::size_t(l)].empty() && lanesQ[std::size_t(l)].front()->index < best) { best = lanesQ[std::size_t(l)].front()->index; laneIndex = l; }
                if (laneIndex < 0) break;
                SItem* item = lanesQ[std::size_t(laneIndex)].front();
                lanesQ[std::size_t(laneIndex)].pop_front();
                if (item->lane != laneIndex) continue;
                const SpanR span{ item->lane, item->span };
                const int main = maxIn(offs, span);
                if (main + item->size >= minOffset && main <= maxOffset) {
                    item->main = main;
                    item->cross = positions[std::size_t(laneIndex)];
                    visible.push_back(item->index);
                    byIndex[item->index] = item;
                }
                for (int l = span.start; l < span.start + span.size; ++l) offs[std::size_t(l)] = main + item->sws;
            }
        }

        // Pinned items and a focus search's beyond-bounds range past the viewport, stacked before
        // and after the visible ones (calculateExtraItems).
        std::vector<int> extra;
        {
            std::vector<int> wanted;
            if (beyondInterval) for (int i = beyondInterval->first; i <= beyondInterval->second; ++i) wanted.push_back(i);
            for (const auto& [kv, key] : pinned) {
                auto sl = slots.find(kv);
                wanted.push_back(IndexOfKey(key, sl != slots.end() ? sl->second.index : -1));
            }
            std::sort(wanted.begin(), wanted.end());
            wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
            auto firstIn = [&](int lane) { return out.measured[std::size_t(lane)].empty() ? -1 : out.measured[std::size_t(lane)].front()->index; };
            std::vector<int> beforeList, afterList;
            for (int i : wanted) {
                if (i < 0 || i >= count || byIndex.count(i)) continue;
                const int lane = stagLaneInfo.GetLane(i);
                bool isBefore, isAfter;
                if (lane == LI::kLaneUnset || lane == LI::kLaneFullSpan) {
                    isBefore = true; for (int l = 0; l < lanes; ++l) isBefore = isBefore && firstIn(l) > i;
                    isAfter = true; for (int v : out.ci) isAfter = isAfter && v < i;
                } else {
                    isBefore = firstIn(lane) > i;
                    isAfter = out.ci[std::size_t(lane)] < i;
                }
                if (isBefore) beforeList.push_back(i); else if (isAfter) afterList.push_back(i);
            }
            int off = out.scrollOffsets[0];
            for (auto it = beforeList.rbegin(); it != beforeList.rend(); ++it) {
                const int lane = std::max(0, stagLaneInfo.GetLane(*it));
                SItem& item = getAndMeasure(*it, spanRange(*it, std::min(lane, lanes - 1)));
                off -= item.sws;
                item.main = off;
                item.cross = 0;
                byIndex[*it] = &item;
                extra.push_back(*it);
            }
            off = visible.empty() ? out.scrollOffsets[0] : byIndex[visible.back()]->main + byIndex[visible.back()]->sws;
            for (int i : afterList) {
                const int lane = std::max(0, stagLaneInfo.GetLane(i));
                SItem& item = getAndMeasure(i, spanRange(i, std::min(lane, lanes - 1)));
                item.main = off;
                item.cross = 0;
                off += item.sws;
                byIndex[i] = &item;
                extra.push_back(i);
            }
        }

        // The scroll position and what was consumed (the requested scroll unless clamped).
        float consumed;
        if (pass.approach) consumed = 0;
        else if (-out.scrollDelta == wholeDelta) { consumed = pending; st.m_PendingScroll = pending - float(wholeDelta); }
        else { consumed = float(-out.scrollDelta); st.m_PendingScroll = 0; }
        if (!pass.approach) {
            stagIndices = out.fi;
            stagOffsets = out.fo;
        }
        if (!pass.approach && !visible.empty()) {
            prefetchNode = &self;
            prefetchNodeAlive = self.AliveToken();
            const bool populate = cacheWindow && cacheWindow->IsNonScrollCachingEnabled();
            std::int64_t sum = 0;
            for (int i : visible) sum += byIndex.at(i)->size;
            const int ahead = cacheWindow ? std::max(0, cacheWindow->CalculateAheadWindow(s, measuredMain))
                                         : DynamicCacheAhead(measuredMain, sum / std::int64_t(visible.size()) + spacing);
            const int behind = cacheWindow ? std::max(0, cacheWindow->CalculateBehindWindow(s, measuredMain)) : 0;
            const bool invalidated = !staggeredWindow || staggeredWindow->version != version || staggeredWindow->density != s ||
                staggeredWindow->sizes != sizes || staggeredWindow->positions != positions ||
                std::any_of(visible.begin(), visible.end(), [&](int i) {
                    const auto old = staggeredItems.find(i);
                    return old != staggeredItems.end() && old->second != WindowLine{ KeyOf(i).value, byIndex.at(i)->size };
                });
            const float delta = wholeDelta == 0 ? 0 : consumed;
            const bool jumped = st.m_ResetItemAnimations;
            const bool forward = delta != 0 ? delta > 0 : (!staggeredWindow || staggeredWindow->forward);
            const bool budgetChanged = staggeredWindow && (staggeredWindow->ahead != ahead || staggeredWindow->behind != behind ||
                staggeredWindow->populateAtRest != populate);
            const bool fill = delta != 0 || (!jumped && (invalidated ? populate : staggeredWindow->fill || (populate && budgetChanged)));
            if (invalidated || jumped) CancelPrefetch();
            std::vector<StaggeredWindowLane> bounds(static_cast<std::size_t>(lanes));
            for (int lane = 0; lane < lanes; ++lane) {
                auto& b = bounds[std::size_t(lane)];
                b.first = out.fi[std::size_t(lane)];
                b.startOverflow = std::max(0, out.fo[std::size_t(lane)]);
            }
            std::vector<int> ends(static_cast<std::size_t>(lanes), std::numeric_limits<int>::min());
            for (int i : visible) {
                auto& item = *byIndex.at(i);
                staggeredItems.insert_or_assign(i, WindowLine{ KeyOf(i).value, item.size });
                for (int l = item.lane; l < item.lane + item.span; ++l) {
                    const int end = item.main + item.size;
                    if (end > ends[std::size_t(l)]) {
                        ends[std::size_t(l)] = end;
                        auto& b = bounds[std::size_t(l)];
                        b.last = i;
                        b.endOverflow = std::max(0, end + spacing - maxOffset);
                    }
                }
            }
            staggeredWindow = StaggeredWindowPlan{ version, s, sizes, positions, std::move(bounds), ahead, behind, forward, fill, populate, delta };
            RefreshStaggeredWindow();
        } else if (!pass.approach) CancelPrefetch();
        stagVisibleOffsets.clear();
        for (int i : visible) stagVisibleOffsets[i] = byIndex[i]->main;

        // The animator runs in the lookahead pass when there is one; the approach reuses its
        // frame (as lists and grids do).
        if (!pass.approach) ResetItemAnimations(st);
        AnimFrame af = pass.approach ? lookaheadAnimations : AnimBegin(visible);
        if (pass.approach) {
            std::erase_if(af.movingAway, [&](const auto& away) { return std::find(visible.begin(), visible.end(), away.index) != visible.end(); });
        }
        if (!pass.lookingAhead && af.animating && !af.disappearing.empty()) {
            // minSizeToFitDisappearingItems: a wrapping grid keeps room for items fading out.
            const int got = int(std::lround(consumed));
            const int moved = wholeDelta >= 0 ? std::clamp(got, 0, wholeDelta) : std::clamp(got, wholeDelta, 0);
            const int need = FadingMainSize(af.disappearing, vertical, reverse, moved);
            measuredMain = std::max(measuredMain, vertical ? c.ConstrainHeight(need) : c.ConstrainWidth(need));
            (vertical ? h : w) = measuredMain;
        }
        std::vector<LayoutNode*> nowActive;
        std::vector<const Slot*> used;
        auto use = [&](int i) { Slot& sl = slots[KeyOf(i).value]; nowActive.push_back(sl.holder.get()); used.push_back(&sl); };
        for (int i : visible) use(i);
        for (int i : extra) use(i);
        for (auto& [k, a] : af.disappearing) { Slot& sl = slots[k]; nowActive.push_back(sl.holder.get()); used.push_back(&sl); }
        for (auto& m : af.movingAway) { Slot& sl = Compose(m.index, d); nowActive.push_back(sl.holder.get()); used.push_back(&sl); }
        const std::set<std::uint64_t>* kept = KeepForOtherPass(pass, used, nowActive);
        KeepPrefetched(used, nowActive);
        // Leaving items are deactivated while still attached (their nodes reset first, then
        // detach), then leave the layout; the pools drop their oldest after.
        RecycleUnused(used, kept);
        self.SetChildrenDuringMeasure(nowActive);
        TrimReusable();

        // calculateFirstVisibleIndex / Offset.
        int first = std::numeric_limits<int>::max();
        for (int i : out.fi) { if (i <= 0) { first = 0; break; } first = std::min(first, i); }
        if (first == std::numeric_limits<int>::max()) first = 0;
        int firstOffset = std::numeric_limits<int>::max();
        for (int l = 0; l < lanes; ++l) if (out.fi[std::size_t(l)] == first) firstOffset = std::min(firstOffset, out.fo[std::size_t(l)]);
        if (firstOffset == std::numeric_limits<int>::max()) firstOffset = 0;
        if (!pass.approach) {
            if ((st.m_Index.Peek() != first || st.m_Offset.Peek() != firstOffset) && self.GetOwner()) self.GetOwner()->InvalidateSemantics(true);
            st.m_Index.Set(first);
            st.m_Offset.Set(firstOffset);
            st.m_FirstKey = KeyOf(std::min(first, count - 1));
            st.m_HasFirstKey = true;
            st.m_HadItems = true;
            st.m_LastConsumed = consumed;
            st.SetCanScroll(std::any_of(out.co.begin(), out.co.end(), [&](int v) { return v > viewport; }) ||
                            std::all_of(out.ci.begin(), out.ci.end(), [&](int v) { return v < count - 1; }));
            st.m_Lines.clear();
            for (int i : visible) st.m_Lines.push_back({ i, i, byIndex[i]->main, byIndex[i]->size });
            st.m_SlotsPerLine = lanes;
            st.m_Spacing = spacing;
            st.m_TotalItems = count;
            st.m_ViewportLength = float(viewport);
            st.m_Density = s.density;
            st.FinishMeasure();
        }

        if (stagState && !pass.approach) {
            LazyGridLayoutInfo info;
            for (int i : visible) {
                const SItem& it = *byIndex[i];
                LazyGridItemInfo ii;
                ii.index = i;
                ii.key = UserKey(i);
                ii.contentType = UserContentType(i);
                ii.offset = vertical ? IntOffset{ it.cross, it.main } : IntOffset{ it.main, it.cross };
                ii.size = { it.p->Width(), it.p->Height() };
                ii.row = -1;
                ii.column = it.span != 1 ? 0 : it.lane;
                info.visibleItemsInfo.push_back(ii);
            }
            info.viewportStartOffset = minOffset;
            info.viewportEndOffset = maxOffset;
            info.totalItemsCount = count;
            info.viewportSize = { w, h };
            info.orientation = vertical ? Orientation::Vertical : Orientation::Horizontal;
            info.beforeContentPadding = before;
            info.afterContentPadding = after;
            info.mainAxisItemSpacing = spacing;
            info.reverseLayout = reverse;
            info.maxSpan = lanes;
            if (!(stagState->m_Info.Peek() == info)) stagState->m_Info.Set(std::move(info));
        }

        // animateItem: the same item animator as lists and grids.
        std::vector<std::pair<Placeable*, std::shared_ptr<ItemAnim>>> fading;
        // reverseLayout mirrors the item within the measured size (and each of its nodes within
        // the item: HolderPolicy). Upstream subtracts the padding only once a grid fills its
        // constraints, which misplaces a wrapping reversed grid's items by the padding.
        auto at = [&](const SItem& it) {
            const int cross = crossBefore + it.cross;
            const int main = reverse ? measuredMain - before - it.main - it.size : it.main + before;
            return vertical ? IntOffset{ cross, main } : IntOffset{ main, cross };
        };
        if (pass.approach) {
            MeasureApproachAnimations(af, fading);
        } else if (af.animating) {
            // Only the requested scroll moves old targets (not a clamp at the edges).
            const int got = int(std::lround(consumed));
            const int applied = wholeDelta >= 0 ? std::clamp(got, 0, wholeDelta) : std::clamp(got, wholeDelta, 0);
            const int mainShift = reverse ? applied : -applied;
            const IntOffset shift = vertical ? IntOffset{ 0, mainShift } : IntOffset{ mainShift, 0 };
            std::vector<AnimItem> items;
            for (int i : visible) { const SItem& it = *byIndex[i]; items.push_back({ i, at(it), it.size, it.span != 1 ? 0 : it.lane, it.constraints, it.span != 1 ? lanes : 1 }); }
            // layoutMinOffset / layoutMaxOffset: the content start and the end of the longest
            // lane (with its trailing spacing), which can lie past the viewport.
            const int contentEnd = before + *std::max_element(out.co.begin(), out.co.end());
            const int startB = reverse ? measuredMain - before : before;
            const int endB = reverse ? measuredMain - contentEnd : contentEnd;
            AnimPlace(self, af, items, shift, measuredMain, reverse, spacing, first, startB, endB, pass, startB, fading);
        }
        if (!pass.approach) {
            hadLayout = true;
            animMainSize = measuredMain;   // reversed items animate unmirrored offsets
        }
        std::vector<std::pair<Placeable*, IntOffset>> placed;
        // In the approach, animated nodes are placed at their lookahead targets (plus their
        // placement animation) rather than where the approach sizes would stack them, as lists
        // and grids do (LazyStaggeredGridMeasuredItem.place's lookaheadOffset).
        const auto place = [&](const SItem& it) {
            const IntOffset pos = at(it);
            if (!pass.lookingAhead && it.slot) {
                auto& space = it.slot->policy->approachSpace;
                const auto& children = it.slot->policy->measured;
                const bool hasLookaheadTarget = pass.approach && std::any_of(children.begin(), children.end(),
                    [](const auto& child) { return child.placement && child.placement->target; });
                const auto next = hasLookaheadTarget ? std::optional{ HolderPolicy::ApproachSpace{ pos, measuredMain } } : std::nullopt;
                if (space != next) {
                    space = next;
                    it.slot->holder->RequestRelayout();
                }
            }
            placed.emplace_back(it.p, pos);
        };
        for (int i : visible) place(*byIndex[i]);
        for (int i : extra) place(*byIndex[i]);
        if (!pass.lookingAhead) {
            for (auto& [k, a] : af.disappearing) if (slots.count(k)) slots.at(k).policy->approachSpace.reset();
            for (auto& m : af.movingAway) if (slots.count(m.key)) slots.at(m.key).policy->approachSpace.reset();
        }
        for (auto& [p, a] : fading) placed.emplace_back(p, a->target);
        if (pass.lookingAhead) CacheLookaheadAnimations(af);
        return s.Layout(w, h, [placed](PlacementScope& place) {
            // Item positions include the scroll: motion, not structure.
            place.WithMotionFrameOfReferencePlacement([&] {
                for (const auto& [p, at] : placed) place.PlaceRelative(*p, at.x, at.y);
            });
        });
    }

    LazyCore::AnimFrame LazyCore::AnimBegin(const std::vector<int>& placedIndices) {
        AnimFrame f;
        f.animating = std::any_of(anims.begin(), anims.end(), [](const auto& e) { return e.second->has; });
        if (!f.animating) return f;
        if (keyIndexVersion != version) {
            prevKeyIndex = std::move(keyIndex);
            keyIndex.clear();
            const auto [from, to] = NearestRange();   // the animator's keyIndexMap
            for (int i = from; i < to; ++i) keyIndex[KeyOf(i).value] = i;
            keyIndexVersion = version;
        } else {
            prevKeyIndex = keyIndex;
        }
        for (int i : placedIndices) f.placedKeys.insert(KeyOf(i).value);
        for (auto& [k, a] : anims)
            if (a->has && a->targetSet && !f.placedKeys.count(k) && !keyIndex.count(k) && a->specs.fadeOut && !a->disappeared && slots.count(k))
                f.disappearing.push_back({ k, a });
        // Moved out of view but still in the data: keep it (recomposed at its new index)
        // while it slides to the edge (movingAwayToStart / ToEnd).
        for (auto& [k, a] : anims) {
            if (!a->has || !a->targetSet || f.placedKeys.count(k) || !slots.count(k)) continue;
            auto ni = keyIndex.find(k);
            if (ni == keyIndex.end()) continue;
            auto pi = prevKeyIndex.find(k);
            if (!a->Placing() && pi != prevKeyIndex.end() && pi->second == ni->second) {
                a->Release();   // removeInfoForKey: an unfinished fade in does not resume later
                continue;
            }
            f.movingAway.push_back({ k, a, ni->second });
        }
        return f;
    }

    void LazyCore::AnimPlace(LayoutNode& self, AnimFrame& f, const std::vector<AnimItem>& items, IntOffset shift, int mainMax, bool reverse,
                             int spacing, int firstIndex, int startBound, int endBound,
                             const PassInfo& pass, int lookaheadStartBound,
                             std::vector<std::pair<Placeable*, std::shared_ptr<ItemAnim>>>& fading) {
        struct MovingIn { ItemAnim* anim; IntOffset cur; int size; int lane; int span; bool fromStart; int prevIndex; };
        // updateAndReturnOffsetFor: an item adds its size to each lane it covers and starts after
        // the furthest of them.
        const auto accumulate = [&](std::map<int, int>& acc, int lane, int span, int size) {
            int furthest = 0;
            for (int l = lane; l < lane + span; ++l) furthest = std::max(furthest, acc[l] += size + spacing);
            return furthest;
        };
        std::vector<MovingIn> movingIn;
        const auto rememberBounds = [&](ItemAnim& a) {
            a.startBound = reverse ? mainMax - startBound : startBound;
            a.endBound = reverse ? mainMax - endBound : endBound;
        };
        for (const AnimItem& item : items) {
            const std::uint64_t key = KeyOf(item.index).value;
            auto it = anims.find(key);
            if (it == anims.end() || !it->second->has) continue;
            ItemAnim& a = *it->second;
            const IntOffset cur = item.cur;
            a.UpdateChildren(slots.at(key).policy->Measured(pass.lookingAhead));
            a.constraints = item.constraints;
            a.mainSize = item.size;
            a.targetLayoutSize = mainMax;
            a.lane = item.lane;
            a.span = item.span;
            if (!a.MovingAway()) rememberBounds(a);
            if (a.disappearing) {   // back in the data before it was gone
                a.disappearing = a.disappeared = false;
                a.fadeJob.Cancel();
                // animateFadeIn over a fade out: from where it is, or straight back without a spec.
                if (a.specs.fadeIn) {
                    a.appearing = true;
                    a.fadeJob = rt::Launch(rt::Dispatcher::Main(), a.RunFade(1.0f, a.specs.fadeIn));
                } else {
                    a.fade.SnapTo(1.0f);
                }
            }
            if (!a.targetSet) {
                a.targetSet = true;
                a.target = cur;
                const auto prev = prevKeyIndex.find(key);
                if (hadLayout && prev == prevKeyIndex.end()) {
                    a.FadeIn();
                } else if (hadLayout && prev->second != item.index) {
                    movingIn.push_back({ &a, cur, item.size, item.lane, item.span, prev->second < prevFirstIndex, prev->second });
                }
            }
            a.PositionChildren(cur, shift, vertical, reverse, animMainSize, mainMax);
            a.target = cur;
        }
        // Items that came from beyond an edge start just past it, stacked in their old order
        // (movingInFromStartBound / EndBound), so they arrive as a block.
        const int dirSign = reverse ? -1 : 1;   // the screen direction of the content
        auto slideIn = [&](bool fromStart) {
            std::vector<MovingIn*> list;
            for (auto& m : movingIn) if (m.fromStart == fromStart) list.push_back(&m);
            std::sort(list.begin(), list.end(), [&](MovingIn* x, MovingIn* y) { return fromStart ? x->prevIndex > y->prevIndex : x->prevIndex < y->prevIndex; });
            std::map<int, int> acc;
            for (MovingIn* m : list) {
                const int a2 = accumulate(acc, m->lane, m->span, m->size);
                // Leading edge (in content direction) of the start position.
                int lead = fromStart ? startBound - dirSign * a2 : endBound + dirSign * (a2 - m->size - spacing);
                const int screenTop = reverse ? lead - m->size : lead;
                const IntOffset start = vertical ? IntOffset{ m->cur.x, screenTop } : IntOffset{ screenTop, m->cur.y };
                // The target has just been initialized to the visible offset. Use the synthetic
                // edge position as its previous offset for every placeable in the item.
                m->anim->PositionChildren(m->cur, { start.x - m->cur.x, start.y - m->cur.y }, vertical, false, mainMax, mainMax);
            }
        };
        slideIn(true);
        slideIn(false);
        for (auto& [k, a] : f.disappearing) {
            a->target = { a->target.x + shift.x, a->target.y + shift.y };
            if (!a->disappearing) {
                LayoutNode* node = &self;
                a->onDisappeared = [node, alive = self.AliveToken()] { if (!alive.expired()) node->RequestRemeasure(); };
                a->FadeOut();
            }
            if (!pass.lookingAhead) fading.push_back({ &slots[k].holder->AsMeasurable().Measure(a->constraints), a });
        }
        // Moving away: placed just past the edge they went beyond, stacked in their new order,
        // and animated there from where they were.
        if (!f.movingAway.empty()) {
            const kiln::Function<void()> onMovedAway = [node = &self, alive = self.AliveToken()] {
                if (!alive.expired()) node->RequestRemeasure();
            };
            using Away = AnimFrame::Away;
            std::vector<Away*> toStart, toEnd;
            for (auto& m : f.movingAway) (m.index < firstIndex ? toStart : toEnd).push_back(&m);
            std::sort(toStart.begin(), toStart.end(), [](Away* x, Away* y) { return x->index > y->index; });
            std::sort(toEnd.begin(), toEnd.end(), [](Away* x, Away* y) { return x->index < y->index; });
            auto place = [&](std::vector<Away*>& list, bool toStartEdge) {
                std::map<int, int> lanes;
                for (Away* m : list) {
                    ItemAnim& a = *m->anim;
                    Slot& slot = slots.at(m->key);
                    Placeable& p = MeasurableOf(*slot.holder, pass).Measure(a.constraints);
                    const int size = vertical ? p.Height() : p.Width();
                    // Remeasured with fewer lanes: keep the remembered lane and span within them.
                    a.span = std::clamp(a.span, 1, std::max(1, slotsPerLine));
                    a.lane = std::clamp(a.lane, 0, std::max(0, slotsPerLine - a.span));
                    const int acc = accumulate(lanes, a.lane, a.span, size);
                    // Like makeNonScrollable(): a moving-away item neither shifts with the
                    // gesture nor follows the new layout bounds until the animation ends.
                    if (!a.MovingAway()) rememberBounds(a);
                    const int bound = toStartEdge ? a.startBound : a.endBound;
                    const int edge = toStartEdge && pass.lookingAhead ? lookaheadStartBound : reverse ? mainMax - bound : bound;
                    const int lead = toStartEdge ? edge - dirSign * acc : edge + dirSign * (acc - size - spacing);
                    const int screenTop = reverse ? lead - size : lead;
                    const IntOffset old = a.target;
                    const IntOffset dest = vertical ? IntOffset{ old.x, screenTop } : IntOffset{ screenTop, old.y };
                    a.UpdateChildren(slot.policy->Measured(pass.lookingAhead));
                    a.PositionChildren(dest, {}, vertical, reverse, animMainSize, mainMax, onMovedAway);
                    a.mainSize = size;
                    a.targetLayoutSize = mainMax;
                    a.target = dest;
                    fading.push_back({ &p, m->anim });
                }
            };
            place(toStart, true);
            place(toEnd, false);
        }
        // Items still in the data, out of view and done moving, forget their place (they come
        // back from an edge).
        for (auto& [k, a] : anims)
            if (a->has && a->targetSet && !f.placedKeys.count(k) && keyIndex.count(k) &&
                std::none_of(f.movingAway.begin(), f.movingAway.end(), [&](const AnimFrame::Away& m) { return m.key == k; })) {
                a->targetSet = false;
            }
        prevFirstIndex = firstIndex;
    }

    MeasureResult LazyCore::Measure(LayoutNode& self, MeasureScope& s, const Constraints& c) {
        if (staggered) return MeasureStaggered(self, s, c);
        LazyStateBase& st = *state;
        st.m_Node = &self;
        const PassInfo pass = BeginPass(self, s, st);
        rt::Dispatcher& d = rt::Dispatcher::Main();
        const int mainMax = vertical ? c.maxHeight : c.maxWidth;
        const int crossMax = vertical ? c.maxWidth : c.maxHeight;
        // before / after: the padding at the scroll start / end (swapped by reverseLayout).
        // Horizontal: start / end (placeRelative mirrors them). Vertical: left / right across, as
        // the aligned items are placed absolutely; grid cells place relative, from the start.
        const LayoutDirection layoutDir = s.Direction();
        const int padStart = s.RoundToPx(vertical ? contentPadding.top : contentPadding.CalculateStartPadding(layoutDir));
        const int padEnd = s.RoundToPx(vertical ? contentPadding.bottom : contentPadding.CalculateEndPadding(layoutDir));
        const int before = reverse ? padEnd : padStart;
        const int after = reverse ? padStart : padEnd;
        const int crossBefore = s.RoundToPx(vertical ? contentPadding.CalculateStartPadding(layoutDir) : contentPadding.top);
        const int crossPad = crossBefore + s.RoundToPx(vertical ? contentPadding.CalculateEndPadding(layoutDir) : contentPadding.bottom);
        const int crossLeft = vertical ? s.RoundToPx(contentPadding.CalculateLeftPadding(layoutDir)) : crossBefore;
        const int spacing = s.RoundToPx(mainSpacing);
        const int crossAvailable = std::max(0, crossMax - crossPad);
        {
            // containerConstraints.offset(-padding): Infinity stays, others shrink to no less than 0.
            const int padH = s.RoundToPx(contentPadding.start) + s.RoundToPx(contentPadding.end);
            const int padV = s.RoundToPx(contentPadding.top) + s.RoundToPx(contentPadding.bottom);
            const auto shrink = [](int max, int pad) { return max == Constraints::Infinity ? max : std::max(0, max - pad); };
            const IntSize maxSize{ shrink(c.maxWidth, padH), shrink(c.maxHeight, padV) };
            if (!(parentMaxSize.Peek() == maxSize)) parentMaxSize.Set(maxSize);
        }

        // Grid slots: sizes and positions across (LazyGridSlots).
        std::vector<int> slotSizes{ crossAvailable }, slotPositions{ 0 };
        if (grid) {
            const int crossSpacing = s.RoundToPx(crossArrangement.Spacing());
            slotSizes = cells.CellSizes(s, crossAvailable, crossSpacing);
            slotPositions.assign(slotSizes.size(), 0);
            crossArrangement.Arrange(s, crossAvailable, slotSizes, LayoutDirection::Ltr, slotPositions);
        }
        slotsPerLine = int(slotSizes.size());
        UpdateLines();
        // Pager pages: a fixed main-axis size (PageSize.Fill: the viewport minus padding).
        const int pagePx = pager && pageSize ? std::max(0, pageSize(s, std::max(0, mainMax - before - after), spacing)) : 0;
        st.m_PageSize = pagePx;
        if (pager && pageSnap)
            st.m_PageSnapAt = [snap = pageSnap, mainMax, pagePx, before, after, n = count](int i) { return snap(mainMax, pagePx, before, after, i, n); };
        else st.m_PageSnapAt = nullptr;
        const int crossSpacingPx = grid ? s.RoundToPx(crossArrangement.Spacing()) : 0;

        // One measured line: its cells and main-axis size.
        struct Cell { int index; Slot* slot; Placeable* p; int crossPos; int column; Constraints constraints; int span = 1; };
        // step: to the next line's start, size + spacing, at least 0 (mainAxisSizeWithSpacings; the
        // last line has no spacing after it).
        struct MLine { int line, first, last; std::vector<Cell> cells; int size; int step = 0; };
        // Slots composed earlier stay attached until the final children are set: detaching one
        // mid-measure would detach its content (a focused item would lose its pin).
        std::vector<LayoutNode*> active;
        for (auto& [k, sl] : slots) if (sl.holder) active.push_back(sl.holder.get());
        // A cell's constraints: its slots' width in a grid, the page in a pager.
        auto cellConstraints = [&](int slot, int span) {
            if (grid) return GridCellConstraints(slotSizes, crossSpacingPx, slot, span);
            if (pager) return Constraints{ 0, vertical ? crossAvailable : pagePx, 0, vertical ? pagePx : crossAvailable };
            return vertical ? Constraints{ 0, crossAvailable, 0, Constraints::Infinity } : Constraints{ 0, Constraints::Infinity, 0, crossAvailable };
        };
        auto measureLine = [&](int line) -> MLine {
            MLine ml{ line, LineFirst(line), LineEnd(line) - 1, {}, 0 };
            int slot = 0;
            for (int i = ml.first; i <= ml.last; ++i) {
                const int span = std::min(SpanOf(i, slotsPerLine - slot), slotsPerLine - slot);
                Slot& sl = Compose(i, d);
                if (std::find(active.begin(), active.end(), sl.holder.get()) == active.end()) active.push_back(sl.holder.get());
                self.SetChildrenDuringMeasure(active);   // attached before measuring (to get an owner)
                const Constraints ic = cellConstraints(slot, span);
                const int crossPos = grid ? slotPositions[std::size_t(slot)] : -1;
                Placeable& p = ItemMeasurable(*sl.holder, KeyOf(i).value, pass).Measure(ic);
                ml.cells.push_back({ i, &sl, &p, crossPos, slot, ic, grid ? span : 1 });
                ml.size = std::max(ml.size, vertical ? p.Height() : p.Width());
                slot += span;
            }
            if (pager) ml.size = pagePx;   // a page is that long whatever is in it
            ml.step = std::max(0, ml.size + (line == LineCount() - 1 ? 0 : spacing));
            return ml;
        };

        auto publishEmpty = [&] {
            const LazyStateBase::MeasuredAxis axis{ before, after, mainMax, pagePx, spacing, reverse };
            if (!(st.m_Axis.Peek() == axis)) st.m_Axis.Set(axis);
            // The measure result without items still describes the viewport (LazyListMeasure,
            // LazyGridMeasure and PagerMeasure for itemsCount <= 0).
            auto viewport = [&](auto& info) {
                info.viewportStartOffset = -before;
                info.viewportEndOffset = mainMax - before;
                info.viewportSize = { c.minWidth, c.minHeight };
                info.orientation = vertical ? Orientation::Vertical : Orientation::Horizontal;
                info.beforeContentPadding = before;
                info.afterContentPadding = after;
                info.reverseLayout = reverse;
            };
            if (listState) {
                LazyListLayoutInfo info;
                viewport(info);
                info.mainAxisItemSpacing = spacing;
                if (!(listState->m_Info.Peek() == info)) listState->m_Info.Set(std::move(info));
            } else if (gridState) {
                LazyGridLayoutInfo info;
                viewport(info);
                info.mainAxisItemSpacing = spacing;
                info.maxSpan = slotsPerLine;
                if (!(gridState->m_Info.Peek() == info)) gridState->m_Info.Set(std::move(info));
            } else if (pager) {
                PagerLayoutInfoBase info;
                viewport(info);
                info.pageSize = pagePx;
                info.pageSpacing = spacing;
                st.OnPagerLayout(std::move(info));
            }
        };

        // Key-stable position: after a data change, find the first item by key.
        int index = st.m_Index.Peek();
        if (st.m_HasFirstKey) {
            const int found = IndexOfKey(st.m_FirstKey, index);
            if (found >= 0) index = found;
        }
        if (pager && st.m_PendingFraction && !pass.approach) {
            // scrollToPage(page, fraction): fractions before the page start belong to the previous page.
            // The page rests at the snap position, `f` pages past it; earlier pages fill the gap.
            const float f = *st.m_PendingFraction;
            st.m_PendingFraction.reset();
            int off = int(std::lround(f * float(pagePx + spacing))) - st.PageSnap(index);
            while (off < 0 && index > 0 && pagePx + spacing > 0) { --index; off += pagePx + spacing; }
            st.m_Index.Set(index);
            st.m_Offset.Set(std::max(0, off));
        }
        // No items: just the padding, within the constraints.
        const int emptyW = c.ConstrainWidth(vertical ? crossPad : before + after);
        const int emptyH = c.ConstrainHeight(vertical ? before + after : crossPad);
        if (count == 0) {
            CancelPrefetch();
            prefetchLastCount = 0;
            // Removed items with a fade out keep fading where they were, and the layout keeps
            // room for them (LazyListMeasure's empty case runs the animator too).
            if (!pass.approach) ResetItemAnimations(st);
            AnimFrame af = pass.approach ? lookaheadAnimations : AnimBegin({});
            std::vector<std::pair<Placeable*, std::shared_ptr<ItemAnim>>> fading;
            int ew = emptyW, eh = emptyH;
            if (af.animating && !af.disappearing.empty()) {
                if (!pass.lookingAhead) {
                    const int need = FadingMainSize(af.disappearing, vertical, reverse, 0);
                    if (vertical) eh = std::max(eh, c.ConstrainHeight(need)); else ew = std::max(ew, c.ConstrainWidth(need));
                }
                const int m = vertical ? eh : ew;
                if (pass.approach) MeasureApproachAnimations(af, fading);
                else AnimPlace(self, af, {}, IntOffset{}, m, reverse, spacing, 0, reverse ? m : 0, reverse ? 0 : m, pass, 0, fading);
            }
            std::vector<LayoutNode*> nowActive;
            std::vector<const Slot*> used;
            for (auto& [k, a] : af.disappearing) {
                Slot& slot = slots.at(k);
                nowActive.push_back(slot.holder.get());
                used.push_back(&slot);
                if (!pass.lookingAhead) slot.policy->approachSpace.reset();
            }
            KeepForOtherPass(pass, used, nowActive);
            self.SetChildrenDuringMeasure(nowActive);   // detach before the slots free the nodes
            for (auto it = slots.begin(); it != slots.end();) {
                if (std::find(nowActive.begin(), nowActive.end(), it->second.holder.get()) != nowActive.end()) { ++it; continue; }
                DisposeSlot(it->first, it->second);
                it = slots.erase(it);
            }
            for (auto it = anims.begin(); it != anims.end();) {
                if (!slots.count(it->first) && !it->second->Busy()) it = anims.erase(it);
                else ++it;
            }
            if (!pass.approach) {
                st.m_LastConsumed = st.m_PendingScroll = 0;
                st.m_Lines.clear();
                st.m_TotalItems = 0;
                st.OnEmptyLayout();
                NoteEmptyLayout();
                animMainSize = vertical ? eh : ew;
                publishEmpty();
                st.FinishMeasure();
            }
            if (pass.lookingAhead) CacheLookaheadAnimations(af);
            if (fading.empty()) return s.Layout(ew, eh);
            std::vector<std::pair<Placeable*, std::shared_ptr<ItemAnim>>> out = fading;
            return s.Layout(ew, eh, [out, relative = !vertical || grid](PlacementScope& place) {
                place.WithMotionFrameOfReferencePlacement([&] {
                    for (const auto& [p, a] : out) {
                        if (relative) place.PlaceRelative(*p, a->target.x, a->target.y);
                        else place.Place(*p, a->target.x, a->target.y);
                    }
                });
            });
        }
        index = std::clamp(index, 0, count - 1);
        int line = LineOf(index);
        const int lineCount = LineCount();
        // Whole pixels are applied; the fraction waits for the next scroll (scrollToBeConsumed),
        // so many small deltas add up exactly.
        const float delta = pass.approach ? 0.0f : st.m_PendingScroll;
        const int wholeDelta = RoundJava(delta);
        float remainder = delta - float(wholeDelta);
        if (!pass.approach) st.m_PendingScroll = 0;
        // pos: where the first line's leading edge sits relative to the content start.
        int pos = -st.m_Offset.Peek() - wholeDelta;

        std::vector<MLine> lines;
        // minOffset: lines in the before-content padding are composed and placed too (and with
        // negative spacing, the line it overlaps).
        const int minOffset = -before + std::min(spacing, 0);
        // Scrolled backward past the first line, or room in the padding: measure earlier lines.
        while (pos > minOffset && line > 0) {
            --line;
            pos -= measureLine(line).step;
        }
        float consumed = delta;
        if (pos > 0) { consumed += float(pos) - remainder; remainder = 0; pos = 0; }   // reached the very start

        // Skip lines fully above the viewport, then fill forward.
        const int viewport = mainMax - before - after;
        for (;;) {
            MLine ml = measureLine(line);
            if (pos + ml.step <= minOffset && line < lineCount - 1) { pos += ml.step; ++line; continue; }
            lines.push_back(std::move(ml));
            break;
        }
        int end = pos + lines.back().step;   // the next line's start (the content end after the last)
        // Until the end padding is reached (maxMainAxis, at least 0), and while lines still
        // start in the before padding (padding larger than the list).
        const int maxMainAxis = std::max(0, viewport + after);
        while ((end < maxMainAxis || end <= 0) && lines.back().line < lineCount - 1) {
            lines.push_back(measureLine(lines.back().line + 1));
            end += lines.back().step;
        }
        // Content ends before the viewport does: pull back (measuring earlier lines) and give the
        // unconsumed part back.
        // Earlier lines are measured while the first starts inside the before padding (they show
        // there); past the very start, the rest of the gap is given back too.
        if (end < viewport && lines.back().line == lineCount - 1) {
            const int gap = viewport - end;
            pos += gap;
            end += gap;
            consumed -= float(gap) + remainder;
            remainder = 0;
            while (pos > -before && lines.front().line > 0) {
                lines.insert(lines.begin(), measureLine(lines.front().line - 1));
                pos -= lines.front().step;
            }
            if (pos > 0) { consumed += float(pos); end -= pos; pos = 0; }
        }
        // Drop lines that ended up above the viewport (and its padding) after the pull-back.
        // A zero-step line restored by the end pull-back stays at the leading edge, just
        // like a zero-size item prepended by upstream's scroll-back loop.
        while (lines.size() > 1 && pos + lines.front().step <= minOffset &&
               !(pos == minOffset && lines.front().step == 0)) {
            pos += lines.front().step;
            lines.erase(lines.begin());
        }

        const int firstIndex = lines.front().first, lastIndex = lines.back().last;
        // The state's position ignores lines lying wholly in the before padding (a first line
        // at offset 0 stays first even when it is empty).
        std::size_t stateLine = 0;
        int stateOffset = -pos;
        if (before > 0 || spacing < 0)
            while (stateOffset != 0 && lines[stateLine].step <= stateOffset && stateLine + 1 < lines.size()) {
                stateOffset -= lines[stateLine].step;
                ++stateLine;
            }
        const int stateIndex = lines[stateLine].first;
        const int lastLine = lines.back().line;
        std::vector<int> offsets;
        {
            int p = pos;
            for (auto& l : lines) { offsets.push_back(p); p += l.step; }
        }
        // Capture the measured bounds before the sticking header is separated for drawing.
        // In a list of headers it can be the only line in the viewport.
        const int firstLine = lines.front().line;
        const int contentStart = offsets.front(), contentEnd = offsets.back() + lines.back().step;
        if (!pass.approach) {
            st.m_Lines.clear();
            for (std::size_t i = 0; i < lines.size(); ++i) st.m_Lines.push_back({ lines[i].first, lines[i].last, offsets[i], lines[i].size });
        }
        if (!pass.approach && (listState || gridState)) {
            const int startOverflow = std::max(0, -before - contentStart);
            // The edge budget is based on the last visible item, even when a different cell
            // supplies the line's measured size (LazyGridCacheWindowScope).
            const auto* p = lines.back().cells.back().p;
            const int lastSize = vertical ? p->Height() : p->Width();
            const auto edge = std::int64_t(offsets.back()) + lastSize + spacing - (mainMax - before);
            const int endOverflow = int(std::min<std::int64_t>(std::abs(edge), std::numeric_limits<int>::max()));
            UpdateCacheWindow(self, s, cellConstraints(0, 1), lines, slotSizes, crossSpacingPx, mainMax, spacing,
                              startOverflow, endOverflow, wholeDelta == 0 ? 0.0f : consumed, st.m_ResetItemAnimations);
        } else if (!pass.lookingAhead && !pass.approach) {
            // The cells of the line to prefetch, with the constraints they will be measured with.
            auto cellsOf = [&](int l) {
                std::vector<std::pair<int, Constraints>> cells;
                int slot = 0;
                for (int i = LineFirst(l); i < LineEnd(l); ++i) {
                    const int span = std::min(SpanOf(i, slotsPerLine - slot), slotsPerLine - slot);
                    cells.emplace_back(i, cellConstraints(slot, span));
                    slot += span;
                }
                return cells;
            };
            UpdatePrefetch(self, delta, firstLine, lastLine, lineCount, contentEnd - (mainMax - before), -before - contentStart, cellsOf);
        }

        // Sticky header (StickToTopPlacement): the last header at or before the first visible
        // item, at the viewport start, pushed back by the next visible header; drawn on top.
        std::optional<MLine> sticking;
        int stickingOffset = 0;
        if (const int header = stickyHeadersEnabled ? StickyAtOrBefore(firstIndex) : -1; header >= 0) {
            const int headerLine = LineOf(header);
            int nextHeader = kNone;
            for (std::size_t i = 0; i < lines.size(); ++i)
                if (lines[i].line != headerLine && IsSticky(lines[i].first)) { nextHeader = offsets[i]; break; }
            int itemOffset = kNone;
            for (std::size_t i = 0; i < lines.size(); ++i)
                if (lines[i].line == headerLine) {
                    sticking = std::move(lines[i]);
                    itemOffset = offsets[i];
                    lines.erase(lines.begin() + std::ptrdiff_t(i));
                    offsets.erase(offsets.begin() + std::ptrdiff_t(i));
                    break;
                }
            if (!sticking) sticking = measureLine(headerLine);
            int off = itemOffset == kNone ? -before : std::max(-before, itemOffset);
            if (nextHeader != kNone) off = std::min(off, nextHeader - sticking->step);
            stickingOffset = off;
        }
        stickingSize = sticking ? sticking->size : 0;

        // Lines beyond the viewport that are composed, measured and placed past its edges but
        // are not visible (createItemsBeforeList / AfterList): the pager's beyondViewportPageCount,
        // then pinned items further away (stacked after those).
        std::vector<MLine> extraBefore, extraAfter;
        {
            const int n = pager ? std::min(beyondCount, lineCount) : 0;
            const int startL = std::max(0, firstLine - n), endL = std::min(lineCount - 1, lastLine + n);
            for (int l = firstLine - 1; l >= startL; --l) extraBefore.push_back(measureLine(l));
            for (int l = lastLine + 1; l <= endL; ++l) extraAfter.push_back(measureLine(l));
            std::set<int> before_, after_;
            if (beyondInterval)
                for (int idx = std::max(0, beyondInterval->first); idx <= std::min(count - 1, beyondInterval->second); ++idx) {
                    const int l = LineOf(idx);
                    if (l < startL) before_.insert(l);
                    else if (l > endL) after_.insert(l);
                }
            for (const auto& [kv, key] : pinned) {
                auto sl = slots.find(kv);
                const int idx = IndexOfKey(key, sl != slots.end() ? sl->second.index : -1);
                if (idx < 0) continue;
                const int l = LineOf(idx);
                if (sticking && sticking->line == l) continue;
                if (l < startL) before_.insert(l);
                else if (l > endL) after_.insert(l);
            }
            for (auto it = before_.rbegin(); it != before_.rend(); ++it) extraBefore.push_back(measureLine(*it));
            for (int l : after_) extraAfter.push_back(measureLine(l));
        }

        // Item animations: which keys are in the data now and before, and removed items still
        // fading out (their slots stay, frozen, where they were).
        std::vector<int> placedIndices;
        for (auto* measured : { &extraBefore, &lines, &extraAfter })
            for (auto& l : *measured) for (auto& cell : l.cells) placedIndices.push_back(cell.index);
        if (sticking) for (auto& cell : sticking->cells) placedIndices.push_back(cell.index);
        if (!pass.approach) ResetItemAnimations(st);
        AnimFrame af = pass.approach ? lookaheadAnimations : AnimBegin(placedIndices);
        if (pass.approach) {
            std::erase_if(af.movingAway, [&](const auto& away) {
                return std::find(placedIndices.begin(), placedIndices.end(), away.index) != placedIndices.end();
            });
        }
        const bool animating = af.animating;
        auto& disappearing = af.disappearing;
        auto& movingAway = af.movingAway;

        // Slots not in use are kept for reuse or disposed.
        std::vector<LayoutNode*> nowActive;
        std::vector<const Slot*> used;
        for (auto& l : lines) for (auto& cell : l.cells) { nowActive.push_back(cell.slot->holder.get()); used.push_back(cell.slot); }
        if (sticking) for (auto& cell : sticking->cells) { nowActive.push_back(cell.slot->holder.get()); used.push_back(cell.slot); }
        for (auto* extra : { &extraBefore, &extraAfter })
            for (auto& l : *extra) for (auto& cell : l.cells) { nowActive.push_back(cell.slot->holder.get()); used.push_back(cell.slot); }
        for (auto& [k, a] : disappearing) { Slot& sl = slots[k]; nowActive.push_back(sl.holder.get()); used.push_back(&sl); }
        for (auto& m : movingAway) { Slot& sl = Compose(m.index, d); nowActive.push_back(sl.holder.get()); used.push_back(&sl); }
        const std::set<std::uint64_t>* kept = KeepForOtherPass(pass, used, nowActive);
        KeepPrefetched(used, nowActive);
        RecycleUnused(used, kept);
        self.SetChildrenDuringMeasure(nowActive);
        TrimReusable();
        for (auto it = anims.begin(); it != anims.end();) {
            if (!slots.count(it->first) && !it->second->Busy()) it = anims.erase(it);
            else ++it;
        }

        if (!pass.approach) {
            if (st.m_Index.Peek() != stateIndex || st.m_Offset.Peek() != stateOffset)
                if (self.GetOwner()) self.GetOwner()->InvalidateSemantics(true);   // bounds moved
            st.m_Index.Set(stateIndex);
            st.m_Offset.Set(stateOffset);
            st.m_FirstKey = KeyOf(stateIndex);
            st.m_HasFirstKey = true;
            st.m_HadItems = true;
            st.m_LastConsumed = consumed;
            st.m_PendingScroll = remainder;
            st.SetCanScroll(!(lastLine == lineCount - 1 && end <= viewport));
            st.m_Density = s.density;
            st.m_SlotsPerLine = slotsPerLine;
            st.m_Spacing = spacing;
            st.m_TotalItems = count;
            st.m_ViewportLength = float(viewport);
            const LazyStateBase::MeasuredAxis axis{ before, after, mainMax, pagePx, spacing, reverse };
            if (!(st.m_Axis.Peek() == axis)) st.m_Axis.Set(axis);
            st.FinishMeasure();
        }
        (void)lastIndex;

        int cross = 0;
        if (grid) {
            cross = crossMax == Constraints::Infinity ? crossPad : crossMax;
        } else {
            auto crossOf = [&](const MLine& l) { for (auto& cell : l.cells) cross = std::max(cross, (vertical ? cell.p->Width() : cell.p->Height()) + crossPad); };
            for (auto& l : lines) crossOf(l);
            if (sticking) crossOf(*sticking);
            for (auto& l : extraBefore) crossOf(l);
            for (auto& l : extraAfter) crossOf(l);
        }
        // The main axis wraps the content (and its padding) within the constraints; the viewport
        // used to fill stays the available size.
        const int mainMinContent = std::max(0, (vertical ? c.minHeight : c.minWidth) - before - after);
        const int mainContent = std::clamp(contentEnd, mainMinContent, std::max(mainMinContent, viewport));
        int mainSize = vertical ? c.ConstrainHeight(mainContent + before + after) : c.ConstrainWidth(mainContent + before + after);
        // Only the requested scroll moves old targets (not a pull-back after a data change).
        const int consumedPx = RoundJava(consumed - remainder);
        const int appliedScroll = wholeDelta >= 0 ? std::clamp(consumedPx, 0, wholeDelta) : std::clamp(consumedPx, wholeDelta, 0);
        if (animating && !pass.lookingAhead && !disappearing.empty()) {
            const int need = FadingMainSize(disappearing, vertical, reverse, appliedScroll);
            mainSize = std::max(mainSize, vertical ? c.ConstrainHeight(need) : c.ConstrainWidth(need));
        }
        const int w = vertical ? c.ConstrainWidth(cross) : mainSize;
        const int h = vertical ? mainSize : c.ConstrainHeight(cross);

        // Main-axis screen positions: content offsets after the start padding, mirrored for
        // reverseLayout; content shorter than the viewport follows the arrangement
        // (calculateItemsOffsets).
        std::vector<int> screen(lines.size());
        const bool spare = mainArrangement && !sticking && !lines.empty() && lines.front().line == 0 &&
                           lines.back().line == lineCount - 1 && pos == 0 && end < std::min(mainContent, viewport);
        if (spare) {
            const std::size_t n = lines.size();
            std::vector<int> sizes(n), arranged(n);
            for (std::size_t i = 0; i < n; ++i) sizes[i] = lines[reverse ? n - 1 - i : i].size;
            mainArrangement->Arrange(s, mainContent, sizes, LayoutDirection::Ltr, arranged);
            for (std::size_t i = 0; i < n; ++i) screen[reverse ? n - 1 - i : i] = padStart + arranged[i];
        } else {
            for (std::size_t i = 0; i < lines.size(); ++i)
                screen[i] = reverse ? mainSize - (offsets[i] + before) - lines[i].size : offsets[i] + before;
        }
        const int stickingScreen = !sticking ? 0 : reverse ? mainSize - (stickingOffset + before) - sticking->size : stickingOffset + before;
        auto eachExtra = [&](bool atStart, auto each) {
            const auto toScreen = [&](int off, int size) { return reverse ? mainSize - (off + before) - size : off + before; };
            if (atStart) {
                int off = contentStart;
                for (const auto& l : extraBefore) off -= l.step;
                for (auto it = extraBefore.rbegin(); it != extraBefore.rend(); ++it) {
                    for (const auto& cell : it->cells) each(cell, toScreen(off, it->size), it->size);
                    off += it->step;
                }
            } else {
                int off = contentEnd;
                for (const auto& l : extraAfter) {
                    for (const auto& cell : l.cells) each(cell, toScreen(off, l.size), l.size);
                    off += l.step;
                }
            }
        };

        // LazyLayoutItemAnimator.onMeasured: scrolling moves old targets along; a changed target
        // animates the difference; new items fade in; items that came from beyond the viewport
        // slide in from that edge; removed ones fade out where they were.
        const AlignmentH ha0 = horizontalAlignment;
        const AlignmentV va0 = verticalAlignment;
        auto layoutPos = [&](const Cell& cell, int mainScreen) {
            const int cross = cell.crossPos >= 0 ? crossBefore + cell.crossPos
                            : vertical ? crossLeft + ha0.Align(cell.p->Width(), w - crossPad, s.Direction())
                                       : crossBefore + va0.Align(cell.p->Height(), h - crossPad);
            return vertical ? IntOffset{ cross, mainScreen } : IntOffset{ mainScreen, cross };
        };
        // A cell shorter than its line: reverseLayout mirrors it by its own size, so it ends where
        // the line ends (LazyGridMeasuredItem.place).
        const auto ownMain = [&](const Cell& cell) { return vertical ? cell.p->Height() : cell.p->Width(); };
        const auto cellScreen = [&](const Cell& cell, int lineScreen, int lineSize) {
            return reverse ? lineScreen + lineSize - ownMain(cell) : lineScreen;
        };
        std::vector<std::pair<Placeable*, std::shared_ptr<ItemAnim>>> fading;   // placed after the rest
        if (pass.approach) {
            MeasureApproachAnimations(af, fading);
        } else if (animating) {
            const int mainShift = reverse ? appliedScroll : -appliedScroll;
            const IntOffset shift = vertical ? IntOffset{ 0, mainShift } : IntOffset{ mainShift, 0 };
            std::vector<AnimItem> items;
            const auto addItem = [&](const Cell& cell, int main, int size) {
                items.push_back({ cell.index, layoutPos(cell, cellScreen(cell, main, size)), ownMain(cell), cell.column, cell.constraints, cell.span });
            };
            eachExtra(true, addItem);
            for (std::size_t i = 0; i < lines.size(); ++i)
                for (const auto& cell : lines[i].cells) addItem(cell, screen[i], lines[i].size);
            eachExtra(false, addItem);
            // Upstream's layoutMinOffset is the first item's scroll offset (as a positive
            // number) and layoutMaxOffset where the content after the last line would start.
            const int startB = reverse ? mainSize - (before + stateOffset) : before + stateOffset;
            const int endB = reverse ? mainSize - (before + contentEnd) : before + contentEnd;
            const int firstPositioned = items.empty() ? firstIndex : items.front().index;
            const int lookaheadStart = items.empty() ? startB :
                (vertical ? items.front().cur.y : items.front().cur.x) + (reverse ? items.front().size : 0);
            AnimPlace(self, af, items, shift, mainSize, reverse, spacing, firstPositioned, startB, endB, pass, lookaheadStart, fading);
        }
        if (!pass.approach) {
            hadLayout = true;
            animMainSize = mainSize;
        }
        if (pass.lookingAhead) CacheLookaheadAnimations(af);

        // Layout info: offsets along the scroll direction from the content start (arranged
        // and reverse-aware, like Compose's).
        auto infoOffset = [&](int scr, int size) { return reverse ? mainSize - scr - size - before : scr - before; };
        if (pass.approach) {
            // The layout info is the lookahead pass's.
        } else if (listState) {
            LazyListLayoutInfo info;
            // The sticking header precedes the items it covers (its index is lower).
            if (sticking) info.visibleItemsInfo.push_back({ sticking->first, UserKey(sticking->first), infoOffset(stickingScreen, sticking->size), sticking->size, UserContentType(sticking->first), true });
            for (std::size_t i = 0; i < lines.size(); ++i)
                info.visibleItemsInfo.push_back({ lines[i].first, UserKey(lines[i].first), infoOffset(screen[i], lines[i].size), lines[i].size, UserContentType(lines[i].first) });
            info.viewportStartOffset = -before;
            info.viewportEndOffset = mainMax - before;
            info.totalItemsCount = count;
            info.viewportSize = { w, h };
            info.orientation = vertical ? Orientation::Vertical : Orientation::Horizontal;
            info.beforeContentPadding = before;
            info.afterContentPadding = after;
            info.mainAxisItemSpacing = spacing;
            info.reverseLayout = reverse;
            if (!(listState->m_Info.Peek() == info)) listState->m_Info.Set(std::move(info));
        } else if (gridState) {
            LazyGridLayoutInfo info;
            auto add = [&](const MLine& l, int off) {
                for (const auto& cell : l.cells) {
                    LazyGridItemInfo it;
                    it.index = cell.index;
                    it.key = UserKey(cell.index);
                    it.contentType = UserContentType(cell.index);
                    it.offset = vertical ? IntOffset{ cell.crossPos, off } : IntOffset{ off, cell.crossPos };
                    it.size = { cell.p->Width(), cell.p->Height() };
                    it.row = vertical ? l.line : cell.column;
                    it.column = vertical ? cell.column : l.line;
                    info.visibleItemsInfo.push_back(it);
                }
            };
            if (sticking) add(*sticking, infoOffset(stickingScreen, sticking->size));
            for (std::size_t i = 0; i < lines.size(); ++i) add(lines[i], infoOffset(screen[i], lines[i].size));
            info.viewportStartOffset = -before;
            info.viewportEndOffset = mainMax - before;
            info.totalItemsCount = count;
            info.viewportSize = { w, h };
            info.orientation = vertical ? Orientation::Vertical : Orientation::Horizontal;
            info.beforeContentPadding = before;
            info.afterContentPadding = after;
            info.mainAxisItemSpacing = spacing;
            info.reverseLayout = reverse;
            info.maxSpan = slotsPerLine;
            if (!(gridState->m_Info.Peek() == info)) gridState->m_Info.Set(std::move(info));
        } else if (pager) {
            PagerLayoutInfoBase info;
            for (std::size_t i = 0; i < lines.size(); ++i) info.visiblePagesInfo.push_back({ lines[i].first, UserKey(lines[i].first), infoOffset(screen[i], lines[i].size) });
            info.pageSize = pagePx;
            info.pageSpacing = spacing;
            info.viewportStartOffset = -before;
            info.viewportEndOffset = mainMax - before;
            info.beforeContentPadding = before;
            info.afterContentPadding = after;
            info.viewportSize = { w, h };
            info.orientation = vertical ? Orientation::Vertical : Orientation::Horizontal;
            info.reverseLayout = reverse;
            info.beyondViewportPageCount = beyondCount;
            st.OnPagerLayout(std::move(info));
        }

        // Placement, in drawing order (the sticking header last, on top).
        struct Placed { Placeable* p; IntOffset at; bool relative; };
        std::vector<Placed> placed;
        auto placeCell = [&](const Cell& cell, int main, bool sticky = false) {
            const IntOffset at = layoutPos(cell, main);
            if (!pass.lookingAhead) {
                auto& space = cell.slot->policy->approachSpace;
                const auto& children = cell.slot->policy->measured;
                const bool hasLookaheadTarget = pass.approach && !sticky && std::any_of(children.begin(), children.end(),
                    [](const auto& child) { return child.placement && child.placement->target; });
                const auto next = hasLookaheadTarget ? std::optional{ HolderPolicy::ApproachSpace{ at, mainSize } } : std::nullopt;
                if (space != next) {
                    space = next;
                    cell.slot->holder->RequestRelayout();
                }
            }
            placed.push_back({ cell.p, at, !vertical || grid });
        };
        const auto placeExtra = [&](const Cell& cell, int main, int size) { placeCell(cell, cellScreen(cell, main, size)); };
        eachExtra(true, placeExtra);
        for (std::size_t i = 0; i < lines.size(); ++i)
            for (const auto& cell : lines[i].cells) placeCell(cell, cellScreen(cell, screen[i], lines[i].size));
        eachExtra(false, placeExtra);
        if (!pass.lookingAhead) {
            for (auto& [k, a] : disappearing) slots.at(k).policy->approachSpace.reset();
            for (auto& m : movingAway) slots.at(m.key).policy->approachSpace.reset();
        }
        for (auto& [p, a] : fading) placed.push_back({ p, a->target, !vertical || grid });
        if (sticking) for (const auto& cell : sticking->cells) placeCell(cell, stickingScreen, true);
        return s.Layout(w, h, [placed = std::move(placed)](PlacementScope& place) {
            place.WithMotionFrameOfReferencePlacement([&] {
                for (const auto& [p, at, relative] : placed) {
                    if (relative) place.PlaceRelative(*p, at.x, at.y);
                    else place.Place(*p, at.x, at.y);
                }
            });
        });
    }

    namespace {
        struct LazyPolicy final : MeasurePolicy {
            std::shared_ptr<LazyCore> core;
            LayoutNode* node = nullptr;
            MeasureResult Measure(MeasureScope& s, std::span<Measurable* const>, const Constraints& c) override {
                return core->Measure(*node, s, c);
            }
            void OnDeactivate() override { if (core && node) core->DisposeAll(*node); }
        };

        std::shared_ptr<const detail::LazyPrefetchTarget> MakeLazyPrefetchTarget(std::weak_ptr<LazyCore> weak) {
            auto target = std::make_shared<detail::LazyPrefetchTarget>();
            target->collect = [weak](LayoutNode& node, int limit) {
                detail::LazyPrefetchTarget::Requests requests;
                auto c = weak.lock();
                if (!c || !node.GetOwner() || (!c->listState && !c->gridState)) return requests;
                c->prefetchNode = &node;
                c->prefetchNodeAlive = node.AliveToken();
                const int start = std::clamp(c->state->FirstVisibleItemIndex(), 0, c->count);
                const int count = std::min(limit >= 0 ? limit : 2, c->count - start);
                for (int i = 0; i < count; ++i) {
                    auto request = std::make_shared<LazyCore::PrefetchItem>();
                    request->core = c;
                    request->index = start + i;
                    request->key = c->KeyOf(request->index).value;
                    request->premeasure = false;
                    requests.push_back(std::move(request));
                }
                return requests;
            };
            target->idealCount = [weak] {
                auto c = weak.lock();
                if (!c) return -1;
                if (c->listState) return int(c->listState->LayoutInfo().visibleItemsInfo.size());
                if (c->gridState) return int(c->gridState->LayoutInfo().visibleItemsInfo.size());
                return -1;
            };
            return target;
        }

        // The composable part shared by lists and grids; `configure` fills the core.
        // StickyHeaderBringIntoViewSpec: the area under a sticking header does not count as visible.
        class StickyHeaderSpec final : public BringIntoViewSpec {
        public:
            StickyHeaderSpec(std::weak_ptr<LazyCore> c, bool applyOffset, std::shared_ptr<const BringIntoViewSpec> inner)
                : core(std::move(c)), apply(applyOffset), inner(std::move(inner)) {}
            float CalculateScrollDistance(float offset, float size, float container) const override {
                auto c = core.lock();
                const float sticky = c ? float(c->stickingSize) : 0.0f;
                return inner->CalculateScrollDistance(apply ? offset - sticky : offset, size, container - sticky);
            }
        private:
            std::weak_ptr<LazyCore> core;   // the layout owns the core; the spec must not keep it
            bool apply;
            std::shared_ptr<const BringIntoViewSpec> inner;
        };

        // LazyLayoutBeyondBoundsModifierLocal: one more item at a time past the edge in the search
        // direction, up to two viewports' worth, until the block has an answer.
        struct BeyondParams {
            std::weak_ptr<LazyCore> core;
            bool reverse;
            bool operator==(const BeyondParams& o) const { return !core.owner_before(o.core) && !o.core.owner_before(core) && reverse == o.reverse; }
        };
        struct BeyondBoundsNode final : ModifierNode, ui::BeyondBoundsLayout {
            BeyondParams params;
            explicit BeyondBoundsNode(BeyondParams p) : params(std::move(p)) {}
            void OnParamsChanged() {}
            ui::BeyondBoundsLayout* AsBeyondBoundsLayout() override { return this; }
            std::optional<bool> Layout(ui::FocusDirection d, const kiln::Function<std::optional<bool>(bool)>& block) override {
                auto core = params.core.lock();
                if (!core || core->count <= 0 || !core->HasVisible() || !Owner()) return block(false);
                using FD = ui::FocusDirection;
                const bool vertical = core->vertical;
                const bool rtl = Owner()->GetLayoutDirection() == LayoutDirection::Rtl;
                const bool reverse = params.reverse;
                bool opposite = false, forward = true;
                switch (d) {
                    case FD::Previous: forward = false; break;
                    case FD::Next: forward = true; break;
                    case FD::Up: forward = reverse; opposite = !vertical; break;
                    case FD::Down: forward = !reverse; opposite = !vertical; break;
                    case FD::Left: forward = rtl ? !reverse : reverse; opposite = vertical; break;
                    case FD::Right: forward = rtl ? reverse : !reverse; opposite = vertical; break;
                    default: return std::nullopt;
                }
                const int start = forward ? core->LastPlaced() : core->FirstPlaced();
                std::pair<int, int> interval{ start, start };
                auto hasMore = [&] { return !opposite && (forward ? interval.second < core->count - 1 : interval.first > 0); };
                // itemsPerViewport uses the full measured viewport and the item step (including
                // spacing). Preserve an outer search's range when the callback searches again.
                const auto average = core->AverageLineSize();
                const auto viewport = std::get<0>(core->MeasuredViewport());
                const auto perViewport = average == 0 ? 1 : std::max<std::int64_t>(1, viewport / average);
                const int maxItems = int(std::min<std::int64_t>(2 * perViewport, core->count));
                const auto outer = core->beyondInterval;
                std::optional<bool> found;
                try {
                    for (int created = 0; !found && hasMore() && created < maxItems; ++created) {
                        if (forward) ++interval.second; else --interval.first;
                        core->beyondInterval = outer ? std::pair{ std::min(outer->first, interval.first),
                                                                  std::max(outer->second, interval.second) } : interval;
                        core->RemeasureNow();
                        found = block(hasMore());
                    }
                } catch (...) {
                    core->beyondInterval = outer;
                    core->RequestRemeasure();
                    throw;
                }
                core->beyondInterval = outer;
                core->RemeasureNow();
                return found;
            }
        };

        void LazyLayout(bool vertical, const Modifier& modifier, LazyStateBase& state, bool userScrollEnabled, rt::Key key,
                        const kiln::Function<void(LazyCore&)>& configure, FlingBehavior fling = {},
                        const kiln::Function<Modifier(Modifier)>& extra = {}, bool reverseLayout = false,
                        OverscrollParam overscroll = std::nullopt,
                        std::shared_ptr<const BringIntoViewSpec> bringIntoView = nullptr) {
            auto& comp = rt::Composition::Here();
            auto& core = comp.Remember<std::shared_ptr<LazyCore>>([] { return std::make_shared<LazyCore>(); }, {}, key);
            core->vertical = vertical;
            core->context = comp.CurrentScope();
            {
                const auto* provided = comp.ReadIfProvided(ui::LocalLayoutDirection);
                core->direction = provided ? std::optional<LayoutDirection>(*provided) : std::nullopt;
            }
            core->holder = &rt::RememberSaveableStateHolder(key);
            if (core->state && core->state != &state) {
                // remember(key, pinnedItemList): the pins belong to the state's list; a new state
                // starts with none (each item gets a fresh container).
                for (auto& [k, slot] : core->slots) {
                    if (slot.pin) slot.pin->Dispose();
                    slot.pin.reset();
                }
                core->pinned.clear();
            }
            core->state = &state;
            core->parentPin = comp.Read(ui::LocalPinnableContainer);
            const bool hadCacheWindow = bool(core->cacheWindow);
            core->cacheWindow.reset();
            configure(*core);
            if (hadCacheWindow != bool(core->cacheWindow)) core->CancelPrefetch();
            core->count = 0;
            for (const auto& iv : core->intervals) core->count += iv.count;
            ++core->version;   // item lambdas may capture new values: recompose visible items
            if (const bool sticky = !comp.Read(ui::LocalScrollCaptureInProgress); sticky != core->stickyHeadersEnabled) {
                core->stickyHeadersEnabled = sticky;
                core->RequestRemeasure();
            }
            ScrollableOptions so;
            so.enabled = userScrollEnabled;
            so.reverseDirection = !reverseLayout;   // ScrollableDefaults.reverseDirection
            if (!vertical && comp.Read(ui::LocalLayoutDirection) == LayoutDirection::Rtl) so.reverseDirection = !so.reverseDirection;
            so.overscroll = overscroll ? *overscroll : RememberOverscrollEffect(key);
            so.flingBehavior = std::move(fling);
            // rememberLazyLayoutBringIntoViewSpec: the sticking header covers the start.
            const bool rtl = !vertical && comp.Read(ui::LocalLayoutDirection) == LayoutDirection::Rtl;
            so.bringIntoViewSpec = bringIntoView ? std::move(bringIntoView)
                                 : std::make_shared<StickyHeaderSpec>(core, reverseLayout == rtl, CurrentBringIntoViewSpec());
            // lazyLayoutSemantics: an estimated scroll range (index * 500 + offset, a little more
            // while it can go on), scroll to index, collection info, the viewport length.
            LazyCore* cp = core.get();
            LazyStateBase* sp = &state;
            Modifier sem = Semantics(ClipToBounds(modifier), [cp, sp, vertical, userScrollEnabled](SemanticsConfiguration& c) {
                c.isTraversalGroup = true;
                auto value = [sp] { return float(std::int64_t(sp->FirstVisibleItemIndex()) * 500 + sp->FirstVisibleItemScrollOffset()); };
                ui::ScrollAxisRange range{ value, [sp, value] { return value() + (sp->CanScrollForward() ? 100.0f : 0.0f); }, cp->reverse };
                if (vertical) c.verticalScrollAxisRange = range; else c.horizontalScrollAxisRange = range;
                if (userScrollEnabled) c.scrollToIndex = [sp, cp](int index) {
                    if (index < 0 || index >= cp->count) return false;
                    sp->ScrollToItem(index);
                    return true;
                };
                c.scrollViewportLength = [cp] {
                    const auto [viewport, before, after] = cp->MeasuredViewport();
                    return float(viewport - before - after);
                };
                c.scrollViewportPadding = [cp] {
                    const auto [viewport, before, after] = cp->MeasuredViewport();
                    return std::pair{ float(before), float(after) };
                };
                c.indexForKey = [cp](const rt::Key& key) { return cp->IndexOfUserKey(key); };
                if (cp->grid || cp->staggered) c.collectionInfo = std::pair{ -1, -1 };
                else c.collectionInfo = vertical ? std::pair{ cp->count, 1 } : std::pair{ 1, cp->count };
            });
            if (userScrollEnabled) sem = sem.With<BeyondBoundsNode>(BeyondParams{ core, reverseLayout });
            if (core->listState || core->gridState) {
                const auto& prefetch = comp.Remember<std::shared_ptr<const detail::LazyPrefetchTarget>>([&] {
                    return MakeLazyPrefetchTarget(core);
                }, {}, key);
                sem = sem.With<detail::LazyPrefetchNode>(prefetch);
            }
            Modifier m = Scrollable(Overscroll(std::move(sem), so.overscroll), state,
                                    vertical ? Orientation::Vertical : Orientation::Horizontal, so);
            if (extra) m = extra(std::move(m));
            auto c = core;
            comp.Node<LayoutNode>([] { return std::make_unique<LayoutNode>(); },
                                  [&](LayoutNode& n) {
                                      n.SetModifier(m);
                                      TakeLocalLayoutDirection(n);
                                      auto* policy = dynamic_cast<LazyPolicy*>(n.Policy().get());
                                      n.SetMeasureManagedChildren(true);
                                      if (!policy) {
                                          auto p = std::make_shared<LazyPolicy>();
                                          p->core = c;
                                          p->node = &n;
                                          n.SetMeasurePolicy(p);
                                      } else {
                                          policy->core = c;   // a reused node: the core composed now
                                      }
                                      n.RequestRemeasure();
                                  }, {}, key);
        }

        void LazyList(bool vertical, const Modifier& modifier, LazyListState& state, kiln::Function<void(LazyListScope&)> content,
                      LazyListOptions options, rt::Key key) {
            LazyListScope scope;
            content(scope);
            LazyLayout(vertical, modifier, state, options.userScrollEnabled, key, [&](LazyCore& core) {
                core.grid = false;
                core.staggered = false;
                core.listState = &state;
                core.gridState = nullptr;
                core.cacheWindow = options.cacheWindow;
                core.contentPadding = options.contentPadding;
                const Arrangement arrangement = options.arrangement.value_or(options.reverseLayout ? Arrangement::Bottom() : Arrangement::Top());
                core.mainSpacing = arrangement.Spacing();
                core.mainArrangement = arrangement;
                core.reverse = options.reverseLayout;
                core.horizontalAlignment = options.horizontalAlignment;
                core.verticalAlignment = options.verticalAlignment;
                core.intervals = std::move(scope.intervals);
            }, options.flingBehavior, {}, options.reverseLayout, options.overscrollEffect);
        }

        void LazyGrid(bool vertical, const Modifier& modifier, GridCells cells, LazyGridState& state,
                      kiln::Function<void(LazyGridScope&)> content, LazyGridOptions options, rt::Key key) {
            LazyGridScope scope;
            content(scope);
            LazyLayout(vertical, modifier, state, options.userScrollEnabled, key, [&](LazyCore& core) {
                core.grid = true;
                core.staggered = false;
                core.gridState = &state;
                core.listState = nullptr;
                core.cacheWindow = options.cacheWindow;
                core.contentPadding = options.contentPadding;
                const Arrangement arrangement = options.mainAxisArrangement.value_or(options.reverseLayout ? Arrangement::Bottom() : Arrangement::Top());
                core.mainSpacing = arrangement.Spacing();
                core.mainArrangement = arrangement;
                core.reverse = options.reverseLayout;
                core.crossArrangement = options.crossAxisArrangement;
                core.cells = cells;
                core.intervals = std::move(scope.intervals);
            }, options.flingBehavior, {}, options.reverseLayout, options.overscrollEffect);
        }
    }

    namespace {
        void LazyStaggered(bool vertical, const Modifier& modifier, GridCells cells, LazyStaggeredGridState& state,
                           kiln::Function<void(LazyStaggeredGridScope&)> content, LazyStaggeredGridOptions options, rt::Key key) {
            LazyStaggeredGridScope scope;
            content(scope);
            LazyLayout(vertical, modifier, state, options.userScrollEnabled, key, [&](LazyCore& core) {
                core.grid = false;
                core.pager = false;
                core.staggered = true;
                core.stagState = &state;
                core.cacheWindow = options.cacheWindow;
                core.listState = nullptr;
                core.gridState = nullptr;
                core.contentPadding = options.contentPadding;
                core.mainSpacing = options.mainAxisItemSpacing;
                core.mainArrangement.reset();
                core.reverse = options.reverseLayout;
                core.crossArrangement = options.crossAxisArrangement;
                core.cells = cells;
                core.intervals = std::move(scope.intervals);
            }, options.flingBehavior, {}, options.reverseLayout, options.overscrollEffect);
        }
    }

    void LazyVerticalStaggeredGrid(const Modifier& m, GridCells columns, LazyStaggeredGridState& s,
                                   kiln::Function<void(LazyStaggeredGridScope&)> content, LazyStaggeredGridOptions o, rt::Key key) {
        LazyStaggered(true, m, columns, s, std::move(content), o, key);
    }
    void LazyHorizontalStaggeredGrid(const Modifier& m, GridCells rows, LazyStaggeredGridState& s,
                                     kiln::Function<void(LazyStaggeredGridScope&)> content, LazyStaggeredGridOptions o, rt::Key key) {
        LazyStaggered(false, m, rows, s, std::move(content), o, key);
    }

    void LazyPagerLayout(bool vertical, const Modifier& modifier, LazyStateBase& state, int pageCount,
                         kiln::Function<void(int)> content, kiln::Function<rt::Key(int)> key, LazyPagerConfig config, rt::Key compositionKey) {
        LazyLayout(vertical, modifier, state, config.userScrollEnabled, compositionKey, [&](LazyCore& core) {
            core.grid = false;
            core.staggered = false;
            core.pager = true;
            core.beyondCount = std::max(0, config.beyondViewportPageCount);
            core.pageSnap = config.snapPosition;
            core.listState = nullptr;
            core.gridState = nullptr;
            core.pageSize = config.pageSize;
            core.contentPadding = config.contentPadding;
            core.mainSpacing = config.pageSpacing;
            core.mainArrangement.reset();
            core.reverse = config.reverseLayout;
            core.horizontalAlignment = config.horizontalAlignment;
            core.verticalAlignment = config.verticalAlignment;
            core.intervals.clear();
            core.intervals.push_back({ RequireCount(pageCount), std::move(content), std::move(key) });
        }, std::move(config.flingBehavior), config.extraModifier, config.reverseLayout, config.overscrollEffect, std::move(config.bringIntoViewSpec));
    }

    void LazyColumn(const Modifier& m, LazyListState& s, kiln::Function<void(LazyListScope&)> content, LazyListOptions o, rt::Key key) {
        LazyList(true, m, s, std::move(content), o, key);
    }
    void LazyRow(const Modifier& m, LazyListState& s, kiln::Function<void(LazyListScope&)> content, LazyListOptions o, rt::Key key) {
        LazyList(false, m, s, std::move(content), o, key);
    }
    void LazyVerticalGrid(const Modifier& m, GridCells columns, LazyGridState& s, kiln::Function<void(LazyGridScope&)> content,
                          LazyGridOptions o, rt::Key key) {
        LazyGrid(true, m, columns, s, std::move(content), o, key);
    }
    void LazyHorizontalGrid(const Modifier& m, GridCells rows, LazyGridState& s, kiln::Function<void(LazyGridScope&)> content,
                            LazyGridOptions o, rt::Key key) {
        LazyGrid(false, m, rows, s, std::move(content), o, key);
    }

}

namespace kiln::foundation {
    // ScrollIndicatorState estimates (LazyListLayoutInfo.calculateContentSize and friends):
    // the visible items' average size stands for every item.
    namespace {
        int MainSize(const LazyGridLayoutInfo& info, const LazyGridItemInfo& it) {
            return info.orientation == Orientation::Vertical ? it.size.height : it.size.width;
        }
        std::int64_t ListAverage(const LazyListLayoutInfo& info) {
            if (info.visibleItemsInfo.empty()) return 0;
            std::int64_t sum = 0;
            for (const auto& it : info.visibleItemsInfo) sum += it.size;
            return sum / std::int64_t(info.visibleItemsInfo.size()) + info.mainAxisItemSpacing;
        }
        std::int64_t ListContent(const LazyListLayoutInfo& info) {
            const std::int64_t padding = std::int64_t(info.beforeContentPadding) + info.afterContentPadding;
            if (info.totalItemsCount == 0) return padding;
            return ListAverage(info) * info.totalItemsCount - info.mainAxisItemSpacing + padding;
        }
        int IndicatorInt(std::int64_t px) {
            return int(std::clamp<std::int64_t>(px, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        }
        int Viewport(const auto& info) { return info.orientation == Orientation::Vertical ? info.viewportSize.height : info.viewportSize.width; }
        int LineOf(const LazyGridLayoutInfo& info, const LazyGridItemInfo& it) { return info.orientation == Orientation::Vertical ? it.row : it.column; }
        // visibleLinesAverageMainAxisSize: lines of consecutive items, sticky ones (line -1) skipped.
        int GridLinesAverage(const LazyGridLayoutInfo& info) {
            const auto& items = info.visibleItemsInfo;
            if (items.empty()) return 0;
            int total = 0, lines = 0;
            std::size_t start = 0;
            while (start < items.size()) {
                const int line = LineOf(info, items[start]);
                if (line == -1) { ++start; continue; }
                int size = 0;
                std::size_t end = start;
                while (end < items.size() && LineOf(info, items[end]) == line) size = std::max(size, MainSize(info, items[end++]));
                total += size;
                ++lines;
                start = end;
            }
            // Compose divides by the line count unguarded; all-sticky visible items would be 0 lines.
            return (lines ? total / lines : 0) + info.mainAxisItemSpacing;
        }
        int GridContent(const LazyGridLayoutInfo& info) {
            const int padding = info.beforeContentPadding + info.afterContentPadding;
            if (info.totalItemsCount == 0) return padding;
            const int lines = int(std::ceil(float(info.totalItemsCount) / float(std::max(1, info.maxSpan))));
            return (GridLinesAverage(info) - info.mainAxisItemSpacing) * lines + (lines - 1) * info.mainAxisItemSpacing + padding;
        }
        int StaggeredAverage(const LazyGridLayoutInfo& info) {
            if (info.visibleItemsInfo.empty()) return 0;
            int sum = 0;
            for (const auto& it : info.visibleItemsInfo) sum += MainSize(info, it);
            return sum / int(info.visibleItemsInfo.size()) + info.mainAxisItemSpacing;
        }
        int StaggeredContent(const LazyGridLayoutInfo& info) {
            const int padding = info.beforeContentPadding + info.afterContentPadding;
            if (info.totalItemsCount == 0 || info.maxSpan <= 0) return padding;
            return StaggeredAverage(info) * info.totalItemsCount / info.maxSpan - info.mainAxisItemSpacing + padding;
        }
    }

    namespace {
        template<class State, auto Average>
        LazyLayoutCacheWindowPtr MakeDynamicCacheWindow(const State& state) {
            class DynamicWindow final : public LazyLayoutCacheWindow {
            public:
                explicit DynamicWindow(const State& s) : state(s), alive(s.AliveToken()) {}
                bool IsNonScrollCachingEnabled() const override { return false; }
                int CalculateAheadWindow(const Density&, int viewport) const override {
                    if (alive.expired()) return 0;
                    int ahead = 0;
                    rt::Observation::Untracked([&] { ahead = DynamicCacheAhead(viewport, Average(state.LayoutInfo())); });
                    return ahead;
                }
            private:
                const State& state;
                std::weak_ptr<const char> alive;
            };
            return std::make_shared<DynamicWindow>(state);
        }
    }

    LazyLayoutCacheWindowPtr LazyListDefaults::CacheWindow(const LazyListState& state) {
        return MakeDynamicCacheWindow<LazyListState, ListAverage>(state);
    }

    LazyLayoutCacheWindowPtr LazyGridDefaults::CacheWindow(const LazyGridState& state) {
        return MakeDynamicCacheWindow<LazyGridState, GridLinesAverage>(state);
    }

    LazyLayoutCacheWindowPtr LazyStaggeredGridDefaults::CacheWindow(const LazyStaggeredGridState& state) {
        return MakeDynamicCacheWindow<LazyStaggeredGridState, StaggeredAverage>(state);
    }

    int LazyListState::Indicator::ScrollOffset() const {
        const auto& info = s->LayoutInfo();
        const std::int64_t offset = ListAverage(info) * s->FirstVisibleItemIndex() + s->FirstVisibleItemScrollOffset();
        // Keep the full estimate through the reverse-layout subtraction; clamp only the
        // published Int, not the terms, or both sides would saturate and incorrectly cancel.
        return IndicatorInt(info.reverseLayout ? ListContent(info) - Viewport(info) - offset : offset);
    }
    int LazyListState::Indicator::ContentSize() const { return IndicatorInt(ListContent(s->LayoutInfo())); }
    int LazyListState::Indicator::ViewportSize() const { return Viewport(s->LayoutInfo()); }

    int LazyGridState::Indicator::ScrollOffset() const {
        const auto& info = s->LayoutInfo();
        const int first = s->FirstVisibleItemIndex();
        int line = -1;
        for (const auto& it : info.visibleItemsInfo) if (it.index == first) { line = LineOf(info, it); break; }
        if (line == -1) {
            // A sticky header first: the line before the first real one.
            int firstValid = 0;
            for (const auto& it : info.visibleItemsInfo) if (LineOf(info, it) != -1) { firstValid = LineOf(info, it); break; }
            line = std::max(0, firstValid - 1);
        }
        const int offset = GridLinesAverage(info) * line + s->FirstVisibleItemScrollOffset();
        return info.reverseLayout ? GridContent(info) - Viewport(info) - offset : offset;
    }
    int LazyGridState::Indicator::ContentSize() const { return GridContent(s->LayoutInfo()); }
    int LazyGridState::Indicator::ViewportSize() const { return Viewport(s->LayoutInfo()); }

    int LazyStaggeredGridState::Indicator::ScrollOffset() const {
        const auto& info = s->LayoutInfo();
        const int offset = info.totalItemsCount == 0 || info.maxSpan <= 0
                               ? 0 : StaggeredAverage(info) * s->FirstVisibleItemIndex() / info.maxSpan + s->FirstVisibleItemScrollOffset();
        return info.reverseLayout ? StaggeredContent(info) - Viewport(info) - offset : offset;
    }
    int LazyStaggeredGridState::Indicator::ContentSize() const { return StaggeredContent(s->LayoutInfo()); }
    int LazyStaggeredGridState::Indicator::ViewportSize() const { return Viewport(s->LayoutInfo()); }
}

namespace kiln::foundation {
    // ParentSizeNode: exact constraints of `fraction` of the lazy layout's size on the chosen axes.
    namespace {
        struct ParentSizeParams {
            const rt::State<IntSize>* state;
            float fraction;
            bool width, height;
            bool operator==(const ParentSizeParams&) const = default;
        };
        struct ParentSizeNode final : ModifierNode, LayoutModifier {
            ParentSizeParams params;
            explicit ParentSizeNode(ParentSizeParams p) : params(p) {}
            void OnParamsChanged() { InvalidateMeasure(); }
            LayoutModifier* AsLayout() override { return this; }
            MeasureResult Measure(MeasureScope& s, Measurable& m, const Constraints& c) override {
                const IntSize max = params.state ? params.state->Get() : IntSize{ Constraints::Infinity, Constraints::Infinity };
                const auto scaled = [&](bool on, int v) {
                    return on && v != Constraints::Infinity ? int(RoundJava(float(v) * params.fraction)) : Constraints::Infinity;
                };
                const int w = scaled(params.width, max.width), h = scaled(params.height, max.height);
                Constraints child{ w != Constraints::Infinity ? w : c.minWidth, w != Constraints::Infinity ? w : c.maxWidth,
                                   h != Constraints::Infinity ? h : c.minHeight, h != Constraints::Infinity ? h : c.maxHeight };
                Placeable& p = m.Measure(child);
                return s.Layout(p.Width(), p.Height(), [&p](PlacementScope& place) { place.Place(p, 0, 0); });
            }
        };
        Modifier ParentSize(Modifier m, float fraction, bool width, bool height) {
            const rt::State<IntSize>* state = rt::Composition::Current() ? rt::Composition::Here().Read(LocalItemParentSize) : nullptr;
            return m.With<ParentSizeNode>(ParentSizeParams{ state, fraction, width, height });
        }
    }
    Modifier FillParentMaxSize(Modifier m, float fraction) { return ParentSize(std::move(m), fraction, true, true); }
    Modifier FillParentMaxWidth(Modifier m, float fraction) { return ParentSize(std::move(m), fraction, true, false); }
    Modifier FillParentMaxHeight(Modifier m, float fraction) { return ParentSize(std::move(m), fraction, false, true); }
}
