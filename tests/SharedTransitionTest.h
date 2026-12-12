#pragma once

// compose animation's SharedTransitionTest, ported on ComposeUiTest (density 1, so upstream's dp
// are px). lookaheadRoot.localPositionOf(it) is positionInRoot here: every SharedTransitionLayout
// sits at the root's origin. Upstream's captured pixels become a draw probe: colored boxes record
// their color and rect (through the transform they replay under) in draw order, so what is drawn,
// where, and on top is checked; alpha is not.
#include "Check.h"

#include "kiln/animation/Easing.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Shapes.h"
#include "kiln/foundation/SharedTransition.h"
#include "kiln/foundation/Transition.h"
#include "kiln/foundation/detail/SharedMutableTransformState.h"
#include "kiln/test/ComposeUiTest.h"

#include <cmath>
#include <optional>
#include <set>
#include <vector>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::Color;
using ui::Dp;
using ui::Modifier;

namespace kiln::test::shared {
    struct Ink {
        Color color;
        ui::Rect rect;   // in root px
    };
    inline std::vector<Ink>& Inks() { static std::vector<Ink> v; return v; }
    // .background(color), recording where it draws.
    inline Modifier Paint(Modifier m, Color color) {
        return DrawBehind(std::move(m), [color](ui::DrawScope& s) {
            const ui::Size size = s.GetSize();
            s.DrawRect(color, {}, size);
            s.Record([size, color](ui::DrawScope& d) {
                const gfx::Matrix& mx = d.CurrentTransform();
                const ui::Offset a = mx.Map({ 0, 0 }), b = mx.Map({ size.width, size.height });
                Inks().push_back({ color, { std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y) } });
            });
        });
    }
    inline bool Near(float a, float b, float delta) { return std::abs(a - b) <= delta; }
    inline bool NearOffset(ui::Offset a, ui::Offset b, float delta) { return Near(a.x, b.x, delta) && Near(a.y, b.y, delta); }
    inline bool NearSize(IntSize a, IntSize b, int delta) { return std::abs(a.width - b.width) <= delta && std::abs(a.height - b.height) <= delta; }

    struct Rule : ComposeUiTest {
        Rule() { kiln::foundation::detail::TestTimeSource() = [this] { return MainClock().CurrentTime(); }; }
        ~Rule() { kiln::foundation::detail::TestTimeSource() = {}; }
        // The colored draws of a draw now, in order.
        std::vector<Ink> Draws() {
            Inks().clear();
            Owner().Draw(ui::DrawTarget{});
            return Inks();
        }
        // The color drawn last over `p` (none: transparent).
        std::optional<Color> TopAt(ui::Offset p) {
            std::optional<Color> top;
            for (const Ink& i : Draws())
                if (p.x >= i.rect.left && p.x < i.rect.right && p.y >= i.rect.top && p.y < i.rect.bottom) top = i.color;
            return top;
        }
        bool Drew(Color c) {
            for (const Ink& i : Draws())
                if (i.color == c) return true;
            return false;
        }
        void Frame() {
            WaitForIdle();
            MainClock().AdvanceTimeByFrame();
        }
    };
    inline const AnimatedVisibilityScope& AvScope() { return *rt::Composition::Current()->Read(LocalAnimatedVisibilityScope); }
    inline BoundsTransform LinearBounds(int ms) {
        return [ms](const ui::Rect&, const ui::Rect&) { return anim::Tween(ms, 0, anim::Linear()); };
    }
    inline Modifier Positioned(Modifier m, ui::Offset& position, IntSize& size) {
        return OnGloballyPositioned(std::move(m), [&position, &size](const LayoutCoordinates& c) {
            position = c.PositionInRoot();
            size = c.Size();
        });
    }
    inline Modifier Scope100(const char* tag = "scope") { return TestTag(RequiredSize(Modifier{}, Dp(100), Dp(100)), tag); }
    inline ui::Rect NodeBounds(ComposeUiTest& rule, const std::string& tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; }
    inline bool NearRect(const ui::Rect& a, const ui::Rect& b, float d) {
        return Near(a.left, b.left, d) && Near(a.top, b.top, d) && Near(a.right, b.right, d) && Near(a.bottom, b.bottom, d);
    }
    inline std::optional<ui::Rect> RectOf(const std::vector<Ink>& draws, Color c) {
        std::optional<ui::Rect> r;
        for (const Ink& i : draws) if (i.color == c) r = i.rect;
        return r;
    }
    // Index of the last draw in `c` (-1: none).
    inline int LastIndex(const std::vector<Ink>& draws, Color c) {
        int at = -1;
        for (int i = 0; i < int(draws.size()); ++i) if (draws[i].color == c) at = i;
        return at;
    }
    inline void WaitActive(Rule& rule, SharedTransitionScope& s) {
        for (int i = 0; i < 50 && !s.IsTransitionActive(); ++i) rule.Frame();
    }
    constexpr Color Gray() { return Color(0xFF888888u); }
}
