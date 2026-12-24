#pragma once

#include <array>
#include <kiln/Function.h>

#include "kiln/graphics/Path.h"

// Modifier elements and nodes (spec 03 req. 1). A Modifier is an immutable list of elements;
// a LayoutNode keeps one live node per element and diffs a new list against it: same element
// type at the same index updates the node in place (only when the element differs), anything
// else detaches the old node and creates a new one.

#include "kiln/runtime/State.h"
#include "kiln/ui/Geometry.h"

#include <any>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <typeindex>
#include <vector>

namespace kiln::ui {

    class LayoutNode;
    class Measurable;
    class Placeable;
    class MeasureScope;
    struct MeasureResult;
    class ContentDrawScope;
    class PointerInputModifier;
    class FocusTargetNode;
    class BeyondBoundsLayout;
    class FocusEventModifier;
    class KeyInputModifier;
    class SoftKeyboardInterceptionModifier;
    class RotaryInputModifier;
    class IndirectPointerInputModifier;
    class FocusPropertiesModifier;
    class NestedScrollNode;
    class SemanticsModifier;
    class BringIntoViewResponder;

    // Data a child hands its parent's measure policy (weights, alignments).
    struct AlignmentLine;

    struct ParentData {
        float weight = 0;                 // Row/Column
        bool fill = true;
        std::optional<AlignmentV> alignV; // Row child
        std::optional<AlignmentH> alignH; // Column child
        std::optional<Alignment> boxAlign;// Box child
        bool matchParentSize = false;     // Box child
        const AlignmentLine* alignBy = nullptr;   // Row/Column child: align on this line
        std::shared_ptr<const kiln::Function<int(Placeable&)>> alignByBlock;   // ...or on this position
        std::optional<float> fillCrossAxisFraction;   // FlowRow/FlowColumn child: of its line's cross size
        float fillHorizontalFraction = 0, fillVerticalFraction = 0;   // FillModifierParentData (FillMax): FlexBox's default grow
        std::optional<std::string> layoutId;          // Modifier.layoutId: how a custom layout finds this child
        std::any extra;                   // other layouts' data
    };

    class ApproachLayoutModifier;
    class LayoutModifier {
    public:
        virtual ~LayoutModifier() = default;
        virtual ApproachLayoutModifier* AsApproach() { return nullptr; }
        virtual MeasureResult Measure(MeasureScope& scope, Measurable& wrapped, const Constraints& c) = 0;
        // Defaults measure through the modifier with intrinsic stand-ins (Compose's
        // NodeMeasuringIntrinsics); modifiers that change size should override.
        virtual int MinIntrinsicWidth(MeasureScope& s, Measurable& wrapped, int height);
        virtual int MaxIntrinsicWidth(MeasureScope& s, Measurable& wrapped, int height);
        virtual int MinIntrinsicHeight(MeasureScope& s, Measurable& wrapped, int width);
        virtual int MaxIntrinsicHeight(MeasureScope& s, Measurable& wrapped, int width);
    };

    class DrawModifier {
    public:
        virtual ~DrawModifier() = default;
        // Must call scope.DrawContent() to draw what it wraps (or skip it on purpose).
        virtual void Draw(ContentDrawScope& scope) = 0;
        // A placement layer (PlacementScope::PlaceWithLayer) equal to this one: replacing this
        // with it changes nothing, so the node keeps its recording.
        virtual bool SamePlacementLayer(const DrawModifier&) const { return false; }
        // Whether a placement layer clips what is placed in it.
        virtual bool PlacementLayerClips() const { return false; }
        // Identifies a placement layer's type, so SamePlacementLayer can compare like with like.
        virtual const void* PlacementLayerKind() const { return nullptr; }
        // A layer (graphicsLayer) is laid on what the modifier wraps: it draws, clips and transforms in
        // that space, at the size that measured, which is larger than its own where it overflows.
        virtual bool IsLayerOfWrapped() const { return false; }
        // A layer's transform of what it wraps, for hit testing and coordinates (graphicsLayer).
        // `size` is the size it draws in. False when it does not transform.
        virtual bool LayerTransform(Size, gfx::Matrix&) const { return false; }
        // The full projective transform (row-major 3x3) when the layer is 3D-rotated, for hit
        // testing; LayerTransform then gives only its affine part.
        virtual bool LayerProjective(Size, float[9]) const { return false; }
        // A clipping layer's hit test inside its bounds (layer.isInLayer: the clip outline).
        virtual bool LayerClipContains(Size, Offset, LayoutDirection, const Density&) const { return true; }
        // A layer's alpha (graphicsLayer alpha; 1 without a layer). At 0 its content is hidden
        // from accessibility (NodeCoordinator.isTransparent).
        virtual float LayerAlpha() const { return 1; }
    };

    // onGloballyPositioned (OnGloballyPositionedModifier): told after a layout pass when the
    // space it sits in moved, changed transform or changed size. The Owner keeps the last values.
    class GlobalPositionAwareModifier {
    public:
        virtual ~GlobalPositionAwareModifier() = default;
        virtual void OnGloballyPositioned() = 0;
        std::array<float, 9> lastToRoot{};
        Size lastSize{ -1, -1 };
    };

    class ParentDataModifier {
    public:
        virtual ~ParentDataModifier() = default;
        virtual void ModifyParentData(ParentData& data) const = 0;
    };

    struct LayoutCoordinates;

    // LayoutAwareModifierNode: told after its node is placed, with the coordinates of where it
    // sits in the chain (onPlaced), and when that space's measured size changes (onRemeasured).
    class LayoutAwareModifier {
    public:
        virtual ~LayoutAwareModifier() = default;
        virtual void OnPlaced(const LayoutCoordinates&) {}
        virtual void OnRemeasured(IntSize) {}
        // UnplacedAwareModifierNode.onUnplaced: its layout (or an ancestor) stopped being placed.
        virtual void OnUnplaced() {}
        IntSize lastMeasuredSize{ -1, -1 };
    };

    // TraversableNode: nodes that find each other by a key, up and down the tree
    // (TraverseAncestors / TraverseChildren / TraverseDescendants in LayoutNode.h).
    class TraversableNode {
    public:
        virtual ~TraversableNode() = default;
        virtual const void* TraverseKey() const = 0;
    };
    enum class TraverseDescendantsAction : std::uint8_t { ContinueTraversal, SkipSubtreeAndContinueTraversal, CancelTraversal };

    // ModifierLocal (modifierLocalOf / ProvidableModifierLocal): a value a node provides to the
    // nodes after it in its chain and to its descendants' nodes; reading finds the nearest
    // provider above the reader, else the default.
    template<typename T>
    class ModifierLocal {
    public:
        explicit ModifierLocal(kiln::Function<T()> defaultFactory) : m_Default(std::move(defaultFactory)) {}
        T Default() const { return m_Default(); }
    private:
        kiln::Function<T()> m_Default;
    };
    template<typename T> using ProvidableModifierLocal = ModifierLocal<T>;
    template<typename T> ModifierLocal<T> ModifierLocalOf(kiln::Function<T()> defaultFactory) { return ModifierLocal<T>(std::move(defaultFactory)); }

    class ModifierNode {
    public:
        virtual ~ModifierNode() = default;
        virtual void OnAttach() {}
        virtual void OnDetach() {}
        // onReset: the node's layout node is being kept for reuse by other content (a lazy item
        // scrolled away). Drop state that belongs to the old content; detach follows.
        virtual void OnReset() {}
        // onDensityChange / onLayoutDirectionChange: the node's layout node now uses another
        // density or layout direction (the window's, or one provided above it).
        virtual void OnDensityChange() {}
        virtual void OnLayoutDirectionChange() {}
        virtual LayoutModifier* AsLayout() { return nullptr; }
        virtual DrawModifier* AsDraw() { return nullptr; }
        // True when the node clips what is drawn under it to its bounds (graphicsLayer clip):
        // semantics bounds of descendants are clipped the same way.
        virtual bool ClipsChildren() const { return false; }
        // A scrollable container (ScrollableContainerNode): presses inside it are delayed.
        virtual bool IsScrollableContainer() const { return false; }
        virtual ParentDataModifier* AsParentData() { return nullptr; }
        virtual PointerInputModifier* AsPointerInput() { return nullptr; }
        virtual FocusTargetNode* AsFocusTarget() { return nullptr; }
        virtual FocusEventModifier* AsFocusEvent() { return nullptr; }
        virtual FocusPropertiesModifier* AsFocusProperties() { return nullptr; }
        virtual KeyInputModifier* AsKeyInput() { return nullptr; }
        virtual SoftKeyboardInterceptionModifier* AsSoftKeyboardInterception() { return nullptr; }
        virtual RotaryInputModifier* AsRotaryInput() { return nullptr; }
        virtual IndirectPointerInputModifier* AsIndirectPointerInput() { return nullptr; }
        virtual NestedScrollNode* AsNestedScroll() { return nullptr; }
        virtual SemanticsModifier* AsSemantics() { return nullptr; }
        // A scroll container's bringIntoView responder (it must also be a layout modifier).
        virtual BringIntoViewResponder* AsBringIntoViewResponder() { return nullptr; }
        // A lazy layout that can compose items past its bounds for a focus search.
        virtual BeyondBoundsLayout* AsBeyondBoundsLayout() { return nullptr; }
        virtual GlobalPositionAwareModifier* AsGlobalPositionAware() { return nullptr; }
        virtual class DragAndDropNode* AsDragAndDrop() { return nullptr; }
        virtual LayoutAwareModifier* AsLayoutAware() { return nullptr; }
        virtual TraversableNode* AsTraversable() { return nullptr; }

        // isAttached: on a node that is in a window's tree.
        bool IsAttached() const;

        // ObserverModifierNode: observeReads runs `block` noting the state it reads; a change
        // to any of it calls OnObservedReadsChanged once (after the frame's changes apply).
        // Observe again from there to keep observing. Stops when the node detaches.
        void ObserveReads(const kiln::Function<void()>& block);
        virtual void OnObservedReadsChanged() {}

        // ModifierLocalModifierNode: provide(local, value) for the nodes after this one and
        // below it; current(local) is the nearest value provided above this node (reads are
        // observed). A node does not see what it provides itself.
        template<typename T>
        void Provide(const ModifierLocal<T>& local, T value) { ProvideAny(&local, std::any(std::move(value))); }
        template<typename T>
        T Current(const ModifierLocal<T>& local) const {
            if (const std::any* v = FindModifierLocal(&local)) return std::any_cast<T>(*v);
            return local.Default();
        }
        // Expires when the node is destroyed (for callbacks that may outlive it).
        std::weak_ptr<const char> AliveToken() const { return m_Alive; }
        // Semantics changed (call from Update when semantic params change).
        void InvalidateSemantics(bool boundsOnly = false);
        // The node's scrollable consumed `delta` itself (pointer coordinates), for accessibility.
        void DispatchOnScrollChanged(Offset delta);

        LayoutNode* Owner() const { return m_Owner; }
        // Ask the owner to measure / place / draw again (call from Update when params change).
        void InvalidateMeasure();
        void InvalidateDraw();
        // invalidatePlacement / invalidateParentData.
        void InvalidatePlacement();
        void InvalidateParentData();
        // A layer's transform changed (updateLayerParameters): draw again and run the
        // onGloballyPositioned callbacks at the next layout pass (requestOnPositionedCallback).
        void InvalidateLayerTransform();

    private:
        friend class LayoutNode;
        void ProvideAny(const void* key, std::any value);
        const std::any* FindModifierLocal(const void* key) const;
        const std::any* ProvidedHere(const void* key) const;
        void OnDetachedInternal();
        struct ReadObserver final : rt::Subscriber {
            ModifierNode* node = nullptr;
            void OnStateChanged() override { Unsubscribe(); node->OnObservedReadsChanged(); }
        };
        std::unique_ptr<ReadObserver> m_ReadObserver;
        std::vector<std::pair<const void*, std::unique_ptr<rt::State<std::any, rt::NeverEqual>>>> m_ModifierLocals;
        LayoutNode* m_Owner = nullptr;
        std::shared_ptr<const char> m_Alive = std::make_shared<const char>(0);
    };

    class ModifierElement {
    public:
        virtual ~ModifierElement() = default;
        virtual std::type_index Type() const = 0;
        virtual std::unique_ptr<ModifierNode> Create() const = 0;
        virtual void Update(ModifierNode& node) const = 0;
        virtual bool Equals(const ModifierElement& other) const = 0;
    };

    // ElementOf<Node, Params>: the usual element whose node is built from a params struct.
    // Node must have `Params params;`, a constructor taking Params, and may override
    // OnParamsChanged() to invalidate what depends on them. A node that registers with something its
    // params name (OnAttach) says in MovesTo(next) when that is another one: it leaves the old one first.
    template<typename NodeT, typename Params>
    class ElementOf final : public ModifierElement {
    public:
        explicit ElementOf(Params p) : m_Params(std::move(p)) {}
        std::type_index Type() const override { return typeid(NodeT); }
        std::unique_ptr<ModifierNode> Create() const override { return std::make_unique<NodeT>(m_Params); }
        void Update(ModifierNode& node) const override {
            auto& n = static_cast<NodeT&>(node);
            bool moves = false;
            if constexpr (requires { n.MovesTo(m_Params); }) moves = n.IsAttached() && n.MovesTo(m_Params);
            if (moves) static_cast<ModifierNode&>(n).OnDetach();
            n.params = m_Params;
            if (moves) static_cast<ModifierNode&>(n).OnAttach();
            n.OnParamsChanged();
        }
        bool Equals(const ModifierElement& o) const override {
            return o.Type() == Type() && static_cast<const ElementOf&>(o).m_Params == m_Params;
        }
    private:
        Params m_Params;
    };

    class Modifier {
    public:
        Modifier() = default;
        explicit Modifier(std::shared_ptr<const ModifierElement> e) { m_Elements.push_back(std::move(e)); }
        Modifier Then(const Modifier& other) const {
            Modifier m = *this;
            m.m_Elements.insert(m.m_Elements.end(), other.m_Elements.begin(), other.m_Elements.end());
            return m;
        }
        template<typename NodeT, typename Params>
        Modifier With(Params p) const { return Then(Modifier(std::make_shared<ElementOf<NodeT, Params>>(std::move(p)))); }
        const std::vector<std::shared_ptr<const ModifierElement>>& Elements() const { return m_Elements; }
        bool Empty() const { return m_Elements.empty(); }
        // foldIn: `op(acc, element)` over the elements outermost first; foldOut: `op(element,
        // acc)` innermost first.
        template<typename R, typename F>
        R FoldIn(R initial, F&& op) const {
            for (const auto& e : m_Elements) initial = op(std::move(initial), *e);
            return initial;
        }
        template<typename R, typename F>
        R FoldOut(R initial, F&& op) const {
            for (auto it = m_Elements.rbegin(); it != m_Elements.rend(); ++it) initial = op(**it, std::move(initial));
            return initial;
        }
        // any / all: whether some / every element matches (an empty Modifier: false / true).
        template<typename F>
        bool Any(F&& predicate) const {
            for (const auto& e : m_Elements) if (predicate(*e)) return true;
            return false;
        }
        template<typename F>
        bool All(F&& predicate) const {
            for (const auto& e : m_Elements) if (!predicate(*e)) return false;
            return true;
        }

    private:
        std::vector<std::shared_ptr<const ModifierElement>> m_Elements;
    };

}
