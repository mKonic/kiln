#include "kiln/constraintlayout/plain/Constraints.h"

#include "kiln/runtime/Composition.h"

#include <cmath>
#include <stdexcept>

namespace kiln::constraintlayout::plain {

    namespace {
        bool IsVertical(Edge e) { return e == Edge::Start || e == Edge::End || e == Edge::Left || e == Edge::Right; }
        VerticalAnchor VerticalOf(const Constraints& c, const std::string& name, Edge e) {
            if (const auto* a = c.Vertical(name)) return *a;
            const ConstrainedLayoutReference r = c.Ref(name);
            switch (e) {
                case Edge::Start: return r.start;
                case Edge::End: return r.end;
                case Edge::Left: return r.absoluteLeft;
                case Edge::Right: return r.absoluteRight;
                default: throw std::invalid_argument("a start, end, left or right edge links to one of those, or to a line across them: " + name);
            }
        }
        HorizontalAnchor HorizontalOf(const Constraints& c, const std::string& name, Edge e) {
            if (const auto* a = c.Horizontal(name)) return *a;
            const ConstrainedLayoutReference r = c.Ref(name);
            if (e == Edge::Top) return r.top;
            if (e == Edge::Bottom) return r.bottom;
            throw std::invalid_argument("a top, bottom or baseline links to one of those, or to a line across them: " + name);
        }
        Dimension ToDimension(const Size& s) {
            Dimension d = [&] {
                switch (s.kind) {
                    case SizeKind::PreferredWrapContent: return Dimension::PreferredWrapContent();
                    case SizeKind::FillToConstraints: return Dimension::FillToConstraints();
                    case SizeKind::MatchParent: return Dimension::MatchParent();
                    case SizeKind::Dp: return Dimension::Value(ui::Dp(s.value));
                    case SizeKind::PreferredDp: return Dimension::PreferredValue(ui::Dp(s.value));
                    case SizeKind::Percent: return Dimension::Percent(s.value);
                    case SizeKind::Ratio: return Dimension::Ratio(std::to_string(s.value));
                    default: return Dimension::WrapContent();
                }
            }();
            if (s.minWrapContent) d = d.AtLeastWrapContent();
            else if (!std::isnan(s.min.value)) d = d.AtLeast(s.min);
            if (s.maxWrapContent) d = d.AtMostWrapContent();
            else if (!std::isnan(s.max.value)) d = d.AtMost(s.max);
            return d;
        }
        ChainStyle ToStyle(Spread s, float bias) {
            return s == Spread::Packed ? ChainStyle::Packed(bias) : s == Spread::SpreadInside ? ChainStyle::SpreadInside() : ChainStyle::Spread();
        }
        FlowStyle ToFlowStyle(Spread s) {
            return s == Spread::Packed ? FlowStyle::Packed() : s == Spread::SpreadInside ? FlowStyle::SpreadInside() : FlowStyle::Spread();
        }
        // References that live as long as the call that takes pointers to them.
        struct RefList {
            std::vector<std::unique_ptr<ConstrainedLayoutReference>> refs;
            std::vector<const LayoutReference*> pointers;
            void Add(ConstrainedLayoutReference r) {
                refs.push_back(std::make_unique<ConstrainedLayoutReference>(std::move(r)));
                pointers.push_back(refs.back().get());
            }
        };
        RefList Refs(const Constraints& c, const std::vector<std::string>& names) {
            RefList out;
            for (const auto& n : names) out.Add(c.Ref(n));
            return out;
        }
        RefList Refs(const Constraints& c, const std::vector<ChainItem>& items, bool vertical) {
            RefList out;
            for (const auto& i : items) {
                ConstrainedLayoutReference r = c.Ref(i.id);
                ChainParams p;
                (vertical ? p.topMargin : p.startMargin) = i.before;
                (vertical ? p.bottomMargin : p.endMargin) = i.after;
                (vertical ? p.topGoneMargin : p.startGoneMargin) = i.beforeGone;
                (vertical ? p.bottomGoneMargin : p.endGoneMargin) = i.afterGone;
                p.weight = i.weight;
                r.chainParams = p;
                out.Add(std::move(r));
            }
            return out;
        }
        template<typename T, typename F> T& Remembered(rt::Keys keys, rt::Key key, F make) {
            return *rt::Composition::Current()->Remember<std::shared_ptr<T>>([&] { return std::make_shared<T>(make()); }, keys, key);
        }
        kiln::Function<void(MotionLayoutScope&)> Content(kiln::Function<void(const Motion&)> content) {
            return [content = std::move(content)](MotionLayoutScope& s) {
                // As long as the layout: content inside may run again on its own.
                content(*rt::Composition::Current()->Remember<std::shared_ptr<Motion>>([&] { return std::make_shared<Motion>(s); }));
            };
        }
    }

    void Item::Link(Edge edge, const std::string& to, Edge toEdge, Dp margin, Dp goneMargin) {
        if (IsVertical(edge)) {
            VerticalAnchorable& a = edge == Edge::Start ? m_S.start : edge == Edge::End ? m_S.end : edge == Edge::Left ? m_S.absoluteLeft : m_S.absoluteRight;
            a.LinkTo(VerticalOf(m_C, to, toEdge), margin, goneMargin);
            return;
        }
        if (toEdge == Edge::Baseline && !m_C.Horizontal(to)) {
            const BaselineAnchor b = m_C.Ref(to).baseline;
            if (edge == Edge::Baseline) m_S.baseline.LinkTo(b, margin, goneMargin);
            else (edge == Edge::Top ? m_S.top : m_S.bottom).LinkTo(b, margin, goneMargin);
            return;
        }
        const HorizontalAnchor h = HorizontalOf(m_C, to, toEdge);
        if (edge == Edge::Baseline) m_S.baseline.LinkTo(h, margin, goneMargin);
        else (edge == Edge::Top ? m_S.top : m_S.bottom).LinkTo(h, margin, goneMargin);
    }
    void Item::CenterIn(const std::string& other) { m_S.CenterTo(m_C.Ref(other)); }
    void Item::CenterHorizontally(const std::string& other, float bias) { m_S.CenterHorizontallyTo(m_C.Ref(other), bias); }
    void Item::CenterVertically(const std::string& other, float bias) { m_S.CenterVerticallyTo(m_C.Ref(other), bias); }
    void Item::Circular(const std::string& other, float angle, Dp distance) { m_S.Circular(m_C.Ref(other), angle, distance); }
    void Item::Width(const Size& size) { m_S.width = ToDimension(size); }
    void Item::Height(const Size& size) { m_S.height = ToDimension(size); }
    void Item::WidthDp(Dp dp) { m_S.width = Dimension::Value(dp); }
    void Item::HeightDp(Dp dp) { m_S.height = Dimension::Value(dp); }
    void Item::HorizontalBias(float bias) { m_S.horizontalBias = bias; }
    void Item::VerticalBias(float bias) { m_S.verticalBias = bias; }
    void Item::HorizontalWeight(float weight) { m_S.horizontalChainWeight = weight; }
    void Item::VerticalWeight(float weight) { m_S.verticalChainWeight = weight; }
    void Item::Show(Shown shown) {
        m_S.visibility = shown == Shown::Gone ? Visibility::Gone() : shown == Shown::Invisible ? Visibility::Invisible() : Visibility::Visible();
    }
    void Item::Alpha(float alpha) { m_S.alpha = alpha; }
    void Item::Scale(float x, float y) { m_S.scaleX = x; m_S.scaleY = y; }
    void Item::Rotation(float x, float y, float z) { m_S.rotationX = x; m_S.rotationY = y; m_S.rotationZ = z; }
    void Item::Translation(Dp x, Dp y, Dp z) { m_S.translationX = x; m_S.translationY = y; m_S.translationZ = z; }
    void Item::Pivot(float x, float y) { m_S.pivotX = x; m_S.pivotY = y; }
    void Item::ClearHorizontal() { m_S.ClearHorizontal(); }
    void Item::ClearVertical() { m_S.ClearVertical(); }
    void Item::ClearConstraints() { m_S.ClearConstraints(); }
    void Item::ResetDimensions() { m_S.ResetDimensions(); }
    void Item::ResetTransforms() { m_S.ResetTransforms(); }

    ConstrainedLayoutReference Constraints::Ref(const std::string& name) const {
        const auto it = m_Names.find(name);
        return ConstrainedLayoutReference(it == m_Names.end() ? name : it->second);
    }
    const VerticalAnchor* Constraints::Vertical(const std::string& name) const {
        const auto it = m_Vertical.find(name);
        return it == m_Vertical.end() ? nullptr : &it->second;
    }
    const HorizontalAnchor* Constraints::Horizontal(const std::string& name) const {
        const auto it = m_Horizontal.find(name);
        return it == m_Horizontal.end() ? nullptr : &it->second;
    }
    void Constraints::Constrain(const std::string& id, const kiln::Function<void(Item&)>& block) {
        m_S.Constrain(Ref(id), [&](ConstrainScope& s) { Item i(s, *this); block(i); });
    }
    void Constraints::Guideline(const std::string& name, Edge from, Dp offset) {
        switch (from) {
            case Edge::Start: m_Vertical.insert_or_assign(name, m_S.CreateGuidelineFromStart(offset)); break;
            case Edge::End: m_Vertical.insert_or_assign(name, m_S.CreateGuidelineFromEnd(offset)); break;
            case Edge::Left: m_Vertical.insert_or_assign(name, m_S.CreateGuidelineFromAbsoluteLeft(offset)); break;
            case Edge::Right: m_Vertical.insert_or_assign(name, m_S.CreateGuidelineFromAbsoluteRight(offset)); break;
            case Edge::Top: m_Horizontal.insert_or_assign(name, m_S.CreateGuidelineFromTop(offset)); break;
            case Edge::Bottom: m_Horizontal.insert_or_assign(name, m_S.CreateGuidelineFromBottom(offset)); break;
            case Edge::Baseline: throw std::invalid_argument("a guideline is not from a baseline");
        }
    }
    void Constraints::GuidelineAt(const std::string& name, Edge from, float fraction) {
        switch (from) {
            case Edge::Start: m_Vertical.insert_or_assign(name, m_S.CreateGuidelineFromStart(fraction)); break;
            case Edge::End: m_Vertical.insert_or_assign(name, m_S.CreateGuidelineFromEnd(fraction)); break;
            case Edge::Left: m_Vertical.insert_or_assign(name, m_S.CreateGuidelineFromAbsoluteLeft(fraction)); break;
            case Edge::Right: m_Vertical.insert_or_assign(name, m_S.CreateGuidelineFromAbsoluteRight(fraction)); break;
            case Edge::Top: m_Horizontal.insert_or_assign(name, m_S.CreateGuidelineFromTop(fraction)); break;
            case Edge::Bottom: m_Horizontal.insert_or_assign(name, m_S.CreateGuidelineFromBottom(fraction)); break;
            case Edge::Baseline: throw std::invalid_argument("a guideline is not from a baseline");
        }
    }
    void Constraints::Barrier(const std::string& name, Edge side, const std::vector<std::string>& elements, Dp margin) {
        const RefList refs = Refs(*this, elements);
        switch (side) {
            case Edge::Start: m_Vertical.insert_or_assign(name, m_S.CreateStartBarrier(refs.pointers, margin)); break;
            case Edge::End: m_Vertical.insert_or_assign(name, m_S.CreateEndBarrier(refs.pointers, margin)); break;
            case Edge::Left: m_Vertical.insert_or_assign(name, m_S.CreateAbsoluteLeftBarrier(refs.pointers, margin)); break;
            case Edge::Right: m_Vertical.insert_or_assign(name, m_S.CreateAbsoluteRightBarrier(refs.pointers, margin)); break;
            case Edge::Top: m_Horizontal.insert_or_assign(name, m_S.CreateTopBarrier(refs.pointers, margin)); break;
            case Edge::Bottom: m_Horizontal.insert_or_assign(name, m_S.CreateBottomBarrier(refs.pointers, margin)); break;
            case Edge::Baseline: throw std::invalid_argument("a barrier is not on a baseline");
        }
    }
    void Constraints::HorizontalChain(const std::string& name, const std::vector<ChainItem>& elements, Spread style, float bias) {
        const RefList refs = Refs(*this, elements, false);
        m_HorizontalChains.erase(name);
        m_HorizontalChains.emplace(name, m_S.CreateHorizontalChain(refs.pointers, ToStyle(style, bias)));
    }
    void Constraints::VerticalChain(const std::string& name, const std::vector<ChainItem>& elements, Spread style, float bias) {
        const RefList refs = Refs(*this, elements, true);
        m_VerticalChains.erase(name);
        m_VerticalChains.emplace(name, m_S.CreateVerticalChain(refs.pointers, ToStyle(style, bias)));
    }
    void Constraints::LinkChain(const std::string& name, Edge edge, const std::string& to, Edge toEdge, Dp margin, Dp goneMargin) {
        if (const auto it = m_HorizontalChains.find(name); it != m_HorizontalChains.end() && IsVertical(edge)) {
            m_S.Constrain(it->second, [&](HorizontalChainScope& s) {
                (edge == Edge::Start ? s.start : edge == Edge::End ? s.end : edge == Edge::Left ? s.absoluteLeft : s.absoluteRight)
                    .LinkTo(VerticalOf(*this, to, toEdge), margin, goneMargin);
            });
            return;
        }
        if (const auto it = m_VerticalChains.find(name); it != m_VerticalChains.end() && (edge == Edge::Top || edge == Edge::Bottom)) {
            m_S.Constrain(it->second, [&](VerticalChainScope& s) { (edge == Edge::Top ? s.top : s.bottom).LinkTo(HorizontalOf(*this, to, toEdge), margin, goneMargin); });
            return;
        }
        throw std::invalid_argument("no chain with that edge: " + name);
    }
    void Constraints::Flow(const std::string& name, const std::vector<std::string>& elements, const FlowOptions& o) {
        FlowParams p;
        p.flowVertically = o.vertical;
        p.horizontalGap = o.horizontalGap;
        p.verticalGap = o.verticalGap;
        p.maxElement = o.maxElements;
        p.wrapMode = o.wrap == FlowWrap::Chain ? Wrap::Chain() : o.wrap == FlowWrap::Aligned ? Wrap::Aligned() : Wrap::None();
        p.paddingLeft = o.paddingLeft;
        p.paddingTop = o.paddingTop;
        p.paddingRight = o.paddingRight;
        p.paddingBottom = o.paddingBottom;
        p.horizontalStyle = ToFlowStyle(o.horizontalStyle);
        p.verticalStyle = ToFlowStyle(o.verticalStyle);
        p.horizontalFlowBias = o.horizontalBias;
        p.verticalFlowBias = o.verticalBias;
        p.horizontalAlign = o.horizontalAlign < 0 ? HorizontalAlign::Start() : o.horizontalAlign > 0 ? HorizontalAlign::End() : HorizontalAlign::Center();
        p.verticalAlign = o.alignBaselines ? VerticalAlign::Baseline() : o.verticalAlign < 0 ? VerticalAlign::Top() : o.verticalAlign > 0 ? VerticalAlign::Bottom() : VerticalAlign::Center();
        const RefList refs = Refs(*this, elements);
        m_Names.insert_or_assign(name, m_S.CreateFlow(refs.pointers, p).id);
    }
    void Constraints::Row(const std::string& name, const std::vector<std::string>& elements, Dp gap, const std::vector<float>& weights) {
        const RefList refs = Refs(*this, elements);
        m_Names.insert_or_assign(name, m_S.CreateRow(refs.pointers, gap, weights).id);
    }
    void Constraints::Column(const std::string& name, const std::vector<std::string>& elements, Dp gap, const std::vector<float>& weights) {
        const RefList refs = Refs(*this, elements);
        m_Names.insert_or_assign(name, m_S.CreateColumn(refs.pointers, gap, weights).id);
    }
    void Constraints::Grid(const std::string& name, const std::vector<std::string>& elements, int rows, int columns, const GridOptions& o) {
        GridParams p;
        p.isHorizontalArrangement = !o.byColumns;
        p.horizontalSpacing = o.horizontalGap;
        p.verticalSpacing = o.verticalGap;
        p.rowWeights = o.rowWeights;
        p.columnWeights = o.columnWeights;
        for (const auto& s : o.skips) p.skips.push_back(Skip(s.position, s.rows, s.columns));
        for (const auto& s : o.spans) p.spans.push_back(Span(s.position, s.rows, s.columns));
        if (o.spansFirst) p.flags = p.flags | GridFlag::PlaceLayoutsOnSpansFirst();
        if (o.subGridByColumnRow) p.flags = p.flags | GridFlag::SubGridByColRow();
        const RefList refs = Refs(*this, elements);
        m_Names.insert_or_assign(name, m_S.CreateGrid(refs.pointers, rows, columns, p).id);
    }

    Set& RememberConstraints(kiln::Function<void(Constraints&)> describe, rt::Key input, rt::Key key) {
        return Remembered<Set>(rt::Keys(input.value), key, [&] {
            return MakeConstraintSet([&](ConstraintSetScope& s) { Constraints c(s); describe(c); });
        });
    }
    Set& RememberJsonConstraints(const std::string& json, rt::Key key) {
        return Remembered<Set>(rt::Keys(json), key, [&] { return MakeConstraintSet(json); });
    }
    void Layout(const Set& constraints, const Modifier& modifier, kiln::Function<void()> content, const LayoutOptions& options, rt::Key key) {
        ConstraintLayout(constraints.Get(), modifier, std::move(content), AnimateChanges{ options.animation, options.onAnimationEnd },
                         core::Optimizer::OPTIMIZATION_STANDARD, key);
    }
    void MotionLayout(const Set& start, const Set& end, float progress, const Modifier& modifier, kiln::Function<void(const Motion&)> content,
                      const std::string& transition, rt::Key key) {
        std::shared_ptr<Transition> t;
        if (!transition.empty())
            t = rt::Composition::Current()->Remember<std::shared_ptr<Transition>>([&] { return MakeTransition(transition); }, rt::Keys(transition), key);
        constraintlayout::MotionLayout(start.Get(), end.Get(), progress, modifier, Content(std::move(content)), std::move(t), {}, key);
    }
    Scene& RememberScene(const std::string& json, rt::Key key) {
        return Remembered<Scene>(rt::Keys(json), key, [&] { return MakeMotionScene(json); });
    }
    void SceneLayout(const Scene& scene, float progress, const Modifier& modifier, kiln::Function<void(const Motion&)> content,
                     const std::string& transition, rt::Key key) {
        constraintlayout::MotionLayout(scene.Get(), progress, modifier, Content(std::move(content)), transition, {}, key);
    }
    void SceneLayoutTo(const Scene& scene, const std::string& set, const Modifier& modifier, kiln::Function<void(const Motion&)> content,
                       const LayoutOptions& options, rt::Key key) {
        constraintlayout::MotionLayout(scene.Get(), std::optional(set), options.animation ? options.animation : anim::Tween(300), modifier,
                                       Content(std::move(content)), options.onAnimationEnd, {}, key);
    }
    void Carousel(const Scene& scene, int count, int slots, int initialSlot, kiln::Function<void(int)> item, const MotionCarouselOptions& options, rt::Key key) {
        MotionCarousel(scene.Get(), initialSlot, slots, [count, item = std::move(item)](MotionCarouselScope& s) { s.Items(count, item); }, options, key);
    }

}
