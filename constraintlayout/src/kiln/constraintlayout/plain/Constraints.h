#pragma once

// ConstraintLayout and MotionLayout for languages other than C++ (kiln_constraint.h,
// kpp::constraint, kiln::constraint): elements, guidelines, barriers and chains go by name, and an
// element has its name from the layout id setting. "parent" is the layout itself. C++ apps use
// ConstraintLayout.h and MotionLayout.h.

#include "kiln/constraintlayout/ConstraintLayout.h"
#include "kiln/constraintlayout/MotionLayout.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::constraintlayout::plain {

    using ui::Dp;
    using ui::Modifier;

    enum class Edge : std::uint8_t { Start, End, Left, Right, Top, Bottom, Baseline };
    enum class Shown : std::uint8_t { Visible, Invisible, Gone };   // Gone: its margins are the gone ones
    enum class Spread : std::uint8_t { Spread, SpreadInside, Packed };

    enum class SizeKind : std::uint8_t { WrapContent, PreferredWrapContent, FillToConstraints, MatchParent, Dp, PreferredDp, Percent, Ratio };
    struct Size {
        SizeKind kind = SizeKind::WrapContent;
        float value = 0;                       // Dp; Percent: 0 to 1; Ratio: width by height
        Dp min = Dp::Unspecified(), max = Dp::Unspecified();
        bool minWrapContent = false, maxWrapContent = false;   // at least, or at most, as its content; min and max do not count then
    };

    // The constraints of one element.
    class Item {
    public:
        explicit Item(ConstrainScope& s, class Constraints& c) : m_S(s), m_C(c) {}
        Item(const Item&) = delete;
        // Ties an edge to another element's, a guideline or a barrier (whose edge does not matter).
        // goneMargin: when the other one is gone.
        void Link(Edge edge, const std::string& to, Edge toEdge, Dp margin = Dp(0), Dp goneMargin = Dp(0));
        void CenterIn(const std::string& other);
        void CenterHorizontally(const std::string& other, float bias = 0.5f);
        void CenterVertically(const std::string& other, float bias = 0.5f);
        // Its centre at an angle (0: above, clockwise) and distance from the other's.
        void Circular(const std::string& other, float angle, Dp distance);
        void Width(const Size& size);
        void Height(const Size& size);
        void WidthDp(Dp dp);
        void HeightDp(Dp dp);
        void HorizontalBias(float bias);
        void VerticalBias(float bias);
        void HorizontalWeight(float weight);   // in a chain
        void VerticalWeight(float weight);
        void Show(Shown shown);
        void Alpha(float alpha);
        void Scale(float x, float y);
        void Rotation(float x, float y, float z);
        void Translation(Dp x, Dp y, Dp z);
        void Pivot(float x, float y);
        void ClearHorizontal();
        void ClearVertical();
        void ClearConstraints();
        void ResetDimensions();
        void ResetTransforms();
    private:
        ConstrainScope& m_S;
        class Constraints& m_C;
    };

    // An element of a chain, with its margins and weight there.
    struct ChainItem {
        std::string id;
        Dp before{ 0 }, after{ 0 };
        Dp beforeGone{ 0 }, afterGone{ 0 };
        float weight = NAN;                    // its share of what the others leave
    };

    enum class FlowWrap : std::uint8_t { None, Chain, Aligned };
    struct FlowOptions {
        bool vertical = false;
        Dp horizontalGap{ 0 }, verticalGap{ 0 };
        int maxElements = 0;                   // in a row (or column); 0: any
        FlowWrap wrap = FlowWrap::None;
        Dp paddingLeft{ 0 }, paddingTop{ 0 }, paddingRight{ 0 }, paddingBottom{ 0 };
        Spread horizontalStyle = Spread::Packed, verticalStyle = Spread::Packed;
        float horizontalBias = 0, verticalBias = 0;
        float horizontalAlign = 0, verticalAlign = 0;   // -1 start or top, 0 centre, 1 end or bottom
        bool alignBaselines = false;           // instead of verticalAlign
    };
    // Cells left empty, or taken by one element: elements and cells count from 0, row by row.
    struct GridCells {
        int position = 0;
        int rows = 1, columns = 1;
    };
    struct GridOptions {
        Dp horizontalGap{ 0 }, verticalGap{ 0 };
        std::vector<float> rowWeights, columnWeights;
        std::vector<GridCells> skips, spans;
        bool byColumns = false;                // fills a column first
        bool spansFirst = false;               // the first elements get the spans
        bool subGridByColumnRow = false;
    };

    class Constraints {
    public:
        explicit Constraints(ConstraintSetScope& s) : m_S(s) {}
        Constraints(const Constraints&) = delete;
        void Constrain(const std::string& id, const kiln::Function<void(Item&)>& block);
        // A line `offset` from an edge, or at a part of the way from it.
        void Guideline(const std::string& name, Edge from, Dp offset);
        void GuidelineAt(const std::string& name, Edge from, float fraction);
        // A line past the furthest of the elements on that side.
        void Barrier(const std::string& name, Edge side, const std::vector<std::string>& elements, Dp margin = Dp(0));
        // Elements that share the room between them. LinkChain ties its ends elsewhere than the parent's.
        void HorizontalChain(const std::string& name, const std::vector<ChainItem>& elements, Spread style = Spread::Spread, float bias = 0.5f);
        void VerticalChain(const std::string& name, const std::vector<ChainItem>& elements, Spread style = Spread::Spread, float bias = 0.5f);
        void LinkChain(const std::string& name, Edge edge, const std::string& to, Edge toEdge, Dp margin = Dp(0), Dp goneMargin = Dp(0));
        // Elements in lines or cells; the name can be constrained as an element.
        void Flow(const std::string& name, const std::vector<std::string>& elements, const FlowOptions& options = {});
        void Row(const std::string& name, const std::vector<std::string>& elements, Dp gap = Dp(0), const std::vector<float>& weights = {});
        void Column(const std::string& name, const std::vector<std::string>& elements, Dp gap = Dp(0), const std::vector<float>& weights = {});
        void Grid(const std::string& name, const std::vector<std::string>& elements, int rows, int columns, const GridOptions& options = {});
        // internal
        ConstrainedLayoutReference Ref(const std::string& name) const;
        const VerticalAnchor* Vertical(const std::string& name) const;
        const HorizontalAnchor* Horizontal(const std::string& name) const;
    private:
        ConstraintSetScope& m_S;
        std::map<std::string, VerticalAnchor> m_Vertical;
        std::map<std::string, HorizontalAnchor> m_Horizontal;
        std::map<std::string, std::string> m_Names;             // a helper's name -> its id
        std::map<std::string, HorizontalChainReference> m_HorizontalChains;
        std::map<std::string, VerticalChainReference> m_VerticalChains;
    };

    // Constraints made once: remembered, and made again when `input` changes.
    class Set {
    public:
        explicit Set(std::shared_ptr<ConstraintSet> s) : m_Set(std::move(s)) {}
        const std::shared_ptr<ConstraintSet>& Get() const { return m_Set; }
    private:
        std::shared_ptr<ConstraintSet> m_Set;
    };
    Set& RememberConstraints(kiln::Function<void(Constraints&)> describe, rt::Key input = {}, rt::Key key = {});
    // From JSON5, as ConstraintLayout for Compose reads it.
    Set& RememberJsonConstraints(const std::string& json, rt::Key key = {});

    struct LayoutOptions {
        anim::SpecPtr animation;               // moves there when the constraints change
        kiln::Function<void()> onAnimationEnd;
    };
    void Layout(const Set& constraints, const Modifier& modifier, kiln::Function<void()> content, const LayoutOptions& options = {}, rt::Key key = {});

    // What a motion layout's content can read: custom values at the current progress.
    class Motion {
    public:
        explicit Motion(const MotionLayoutScope& s) : m_S(s) {}
        ui::Color CustomColor(const std::string& id, const std::string& name) const { return m_S.CustomColor(id, name); }
        float CustomFloat(const std::string& id, const std::string& name) const { return m_S.CustomFloat(id, name); }
        int CustomInt(const std::string& id, const std::string& name) const { return m_S.CustomInt(id, name); }
        Dp CustomDistance(const std::string& id, const std::string& name) const { return m_S.CustomDistance(id, name); }
    private:
        MotionLayoutScope m_S;
    };
    // Between two sets, at `progress` from 0 to 1. transition: JSON5 with key frames, or empty.
    void MotionLayout(const Set& start, const Set& end, float progress, const Modifier& modifier, kiln::Function<void(const Motion&)> content,
                      const std::string& transition = "", rt::Key key = {});

    // Sets and transitions together, from JSON5.
    class Scene {
    public:
        explicit Scene(std::shared_ptr<MotionScene> s) : m_Scene(std::move(s)) {}
        const std::shared_ptr<MotionScene>& Get() const { return m_Scene; }
    private:
        std::shared_ptr<MotionScene> m_Scene;
    };
    Scene& RememberScene(const std::string& json, rt::Key key = {});
    void SceneLayout(const Scene& scene, float progress, const Modifier& modifier, kiln::Function<void(const Motion&)> content,
                     const std::string& transition = "default", rt::Key key = {});
    // Moves to the named set whenever it changes.
    void SceneLayoutTo(const Scene& scene, const std::string& set, const Modifier& modifier, kiln::Function<void(const Motion&)> content,
                       const LayoutOptions& options = {}, rt::Key key = {});
    // Slots that show some of `count` items; a swipe runs the scene's forward or backward
    // transition and moves the items along by one.
    void Carousel(const Scene& scene, int count, int slots, int initialSlot, kiln::Function<void(int index)> item, const MotionCarouselOptions& options = {},
                  rt::Key key = {});

}
