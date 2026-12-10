#include "kiln/test/ComposeUiTest.h"

#include "kiln/text/AnnotatedString.h"
#include "kiln/text/Paragraph.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace kiln::test {
    namespace {
        // RunWithoutImplicitWait can keep a snapshot after a node was removed. Only use a
        // live layout resolved by its stable ID, never the snapshot's borrowed layout pointer.
        ui::LayoutNode* LiveLayout(ui::Owner& owner, int id) {
            return id == -1 ? &owner.WindowRoot() : owner.FindBySemanticsId(id);
        }
        float DensityOf(const ui::LayoutNode* layout, float fallback) {
            return layout ? layout->NodeDensity().density : fallback;
        }
        ui::Rect ToDp(ui::Rect px, float density) {
            return {px.left / density, px.top / density, px.right / density, px.bottom / density};
        }
        bool WithinTolerance(ui::Dp actual, ui::Dp expected, ui::Dp tolerance) {
            if (!expected.Specified()) return !actual.Specified();
            if (std::isinf(expected.value)) return actual == expected;
            return std::abs(actual.value - expected.value) <= tolerance.value;
        }
        const ui::ModifierNode* SemanticsSpace(const ui::SemanticsNode& node, const ui::LayoutNode& layout) {
            const ui::ModifierNode* chosen = nullptr;
            for (auto* m : layout.ModifierNodes()) {
                if (!layout.IsModifierPlaced(m)) continue;
                auto* sem = const_cast<ui::ModifierNode*>(m)->AsSemantics();
                if (!sem || !sem->IsImportantForBounds()) continue;
                if (!node.config.mergeDescendants) return m;
                ui::SemanticsConfiguration own;
                sem->ApplySemantics(own);
                if (own.mergeDescendants) return m;
                if (!chosen) chosen = m;
            }
            return chosen;
        }
        template <class Map>
        ui::Rect MapRect(ui::Rect r, Map map) {
            ui::Rect out{INFINITY, INFINITY, -INFINITY, -INFINITY};
            for (auto p : {ui::Offset{r.left, r.top}, ui::Offset{r.right, r.top}, ui::Offset{r.left, r.bottom}, ui::Offset{r.right, r.bottom}}) {
                const auto q = map(p);
                if (!q || !std::isfinite(q->x) || !std::isfinite(q->y)) return {};
                out.left = std::min(out.left, q->x); out.right = std::max(out.right, q->x);
                out.top = std::min(out.top, q->y); out.bottom = std::max(out.bottom, q->y);
            }
            return out;
        }
        ui::Rect Project(const ui::LayoutNode::Mat3& m, ui::Rect r) {
            return MapRect(r, [&](ui::Offset p) { return std::optional{ui::LayoutNode::MapPoint(m, p)}; });
        }
        ui::Rect TouchBounds(const ui::SemanticsNode& node, const ui::LayoutNode* live, float minimumPx) {
            if (!live || node.id == -1) return node.boundsInRoot;
            const auto* anchor = SemanticsSpace(node, *live);
            if (anchor && !node.config.onClick) return node.boundsInRoot;
            ui::Size size{float(live->InnerSize().width), float(live->InnerSize().height)};
            const auto transform = anchor ? live->SpaceToRoot(anchor, &size) : live->InnerToRoot();
            const float x = std::max(0.f, (minimumPx - size.width) / 2), y = std::max(0.f, (minimumPx - size.height) / 2);
            auto box = Project(transform, {-x, -y, size.width + x, size.height + y});

            // Clipping layers limit bounds but can leave enough room to preserve the minimum
            // target around a partially clipped child (NodeCoordinator.rectInParent).
            for (const auto* layout = live; layout; layout = layout->Parent()) {
                const auto modifiers = layout->ModifierNodes();
                auto at = layout == live ? std::ranges::find(modifiers, anchor) : modifiers.end();
                while (at != modifiers.begin()) {
                    const auto* m = *--at;
                    if (!m->ClipsChildren() || !layout->IsModifierPlaced(m)) continue;
                    ui::Size clipSize;
                    const auto clipSpace = layout->SpaceToRoot(m, &clipSize);
                    auto local = MapRect(box, [&](ui::Offset p) { return ui::LayoutNode::UnmapPoint(clipSpace, p); });
                    auto allowance = [&](float start, float end) {
                        const float missing = (minimumPx - (end - start)) / 2;
                        return missing > 0 ? start - missing : std::max(-minimumPx / 2, std::max(start, std::min(0.f, end - minimumPx)));
                    };
                    const bool outside = local.right < 0 || local.bottom < 0 || local.left > clipSize.width || local.top > clipSize.height;
                    const float left = outside ? 0 : allowance(local.left, local.right);
                    const float top = outside ? 0 : allowance(local.top, local.bottom);
                    local.left = std::max(local.left, left); local.top = std::max(local.top, top);
                    local.right = std::min(local.right, std::min(clipSize.width + minimumPx, std::max(clipSize.width, left + minimumPx)));
                    local.bottom = std::min(local.bottom, std::min(clipSize.height + minimumPx, std::max(clipSize.height, top + minimumPx)));
                    if (local.Width() <= 0 || local.Height() <= 0) return {};
                    box = Project(clipSpace, local);
                }
            }
            return box;
        }
        std::shared_ptr<const text::TextLayoutResult> TextLayout(const ui::SemanticsNode& node) {
            if (node.config.text.empty()) throw AssertionError("No text found on node");
            auto layout = node.config.getTextLayoutResult ? node.config.getTextLayoutResult() : nullptr;
            if (!layout || std::ranges::find(node.config.text, layout->LayoutInput().text.Text()) == node.config.text.end())
                throw AssertionError("No text layout matching the node's text");
            return layout;
        }
        std::optional<text::Range<text::LinkAnnotation>> FirstLink(const text::TextLayoutResult& layout, const LinkMatcher& matches) {
            const auto& text = layout.LayoutInput().text;
            for (auto& link : text.GetLinkAnnotations(0, text.Length()))
                if (link.start < link.end && (!matches || matches(link))) return std::move(link);
            return std::nullopt;
        }
    }

    void AssertIsEqualTo(ui::Dp actual, ui::Dp expected, std::string_view subject, ui::Dp tolerance) {
        if (!WithinTolerance(actual, expected, tolerance))
            throw AssertionError(std::format("Actual {} is {}.dp, expected {}.dp (tolerance: {}.dp)", subject, actual.value, expected.value, tolerance.value));
    }
    ui::Dp SemanticsNodeInteraction::BoundsTolerance(float explicitTolerance) const {
        return ui::Dp(explicitTolerance).TakeOrElse(m_Test->m_Options.boundsAssertionTolerance).TakeOrElse(ui::Dp(0.5f));
    }
    ui::Rect SemanticsNodeInteraction::GetBoundsInRoot() const {
        const auto& node = *FetchOne("Failed to retrieve bounds of the node.").node;
        return ToDp(node.boundsInRoot, DensityOf(LiveLayout(m_Test->Owner(), node.id), m_Test->Density()));
    }
    ui::Rect SemanticsNodeInteraction::GetUnclippedBoundsInRoot() const {
        const auto& node = *FetchOne("Failed to retrieve bounds of the node.").node;
        return ToDp(node.unclippedBoundsInRoot, DensityOf(LiveLayout(m_Test->Owner(), node.id), m_Test->Density()));
    }
    ui::Rect SemanticsNodeInteraction::GetTouchBoundsInRoot() const {
        const auto& node = *FetchOne("Failed to retrieve touch bounds of the node.").node;
        const auto* live = LiveLayout(m_Test->Owner(), node.id);
        const float density = DensityOf(live, m_Test->Density());
        const float minimum = m_Test->Owner().Config().minimumTouchTargetSize.value * density;
        return ToDp(TouchBounds(node, live, minimum), density);
    }
    ui::Dp SemanticsNodeInteraction::GetAlignmentLinePosition(const ui::AlignmentLine& line) const {
        const auto& node = *FetchOne("Failed to retrieve alignment line position.").node;
        const auto* live = LiveLayout(m_Test->Owner(), node.id);
        if (!live) return ui::Dp::Unspecified();
        const auto* m = SemanticsSpace(node, *live);
        const int pos = (m ? live->CoordinatesOf(m) : live->InnerCoordinates()).Get(line);
        return pos == ui::AlignmentLine::Unspecified ? ui::Dp::Unspecified() : ui::Dp(float(pos) / DensityOf(live, m_Test->Density()));
    }
    std::optional<ui::Rect> SemanticsNodeInteraction::GetFirstLinkBounds(const LinkMatcher& matches) const {
        const auto node = FetchSemanticsNode("Failed to retrieve bounds of the link.");
        const auto layout = TextLayout(node);
        const auto link = FirstLink(*layout, matches);
        if (!link || layout->LineCount() == 0) return std::nullopt;
        const int line = layout->LineForOffset(link->start);
        const int end = std::min(layout->LineEnd(line), link->end);
        if (end <= link->start) return std::nullopt;
        const auto first = layout->BoundingBox(link->start), last = layout->BoundingBox(end - 1);
        return ui::Rect{std::min(first.x, last.x), first.y, std::max(first.x + first.w, last.x + last.w), first.y + first.h};
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformFirstLinkClick(const LinkMatcher& matches) {
        const auto node = FetchSemanticsNode("Failed to click the link.");
        const auto link = FirstLink(*TextLayout(node), matches);
        if (!link) throw AssertionError("Failed to click the link: no link matches the predicate");
        if (link->item.listener && *link->item.listener) (*link->item.listener)(link->item);
        else if (link->item.kind == text::LinkAnnotation::Kind::Url) m_Test->Owner().OpenUri(link->item.url);
        m_Test->WaitForIdleImplicitly();
        return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertWidthIsEqualTo(float dp, float tol) {
        AssertIsEqualTo(ui::Dp(GetUnclippedBoundsInRoot().Width()), ui::Dp(dp), "width", BoundsTolerance(tol)); return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertHeightIsEqualTo(float dp, float tol) {
        AssertIsEqualTo(ui::Dp(GetUnclippedBoundsInRoot().Height()), ui::Dp(dp), "height", BoundsTolerance(tol)); return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertTouchWidthIsEqualTo(float dp, float tol) {
        AssertIsEqualTo(ui::Dp(GetTouchBoundsInRoot().Width()), ui::Dp(dp), "touch width", BoundsTolerance(tol)); return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertTouchHeightIsEqualTo(float dp, float tol) {
        AssertIsEqualTo(ui::Dp(GetTouchBoundsInRoot().Height()), ui::Dp(dp), "touch height", BoundsTolerance(tol)); return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertWidthIsAtLeast(float dp, float tol) {
        const float w = GetUnclippedBoundsInRoot().Width();
        if (!(w > dp || WithinTolerance(ui::Dp(w), ui::Dp(dp), BoundsTolerance(tol))))
            throw AssertionError(std::format("Actual width is {}.dp, expected at least {}.dp", w, dp));
        return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertHeightIsAtLeast(float dp, float tol) {
        const float h = GetUnclippedBoundsInRoot().Height();
        if (!(h > dp || WithinTolerance(ui::Dp(h), ui::Dp(dp), BoundsTolerance(tol))))
            throw AssertionError(std::format("Actual height is {}.dp, expected at least {}.dp", h, dp));
        return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertPositionInRootIsEqualTo(float left, float top, float tol) {
        const auto b = GetUnclippedBoundsInRoot();
        AssertIsEqualTo(ui::Dp(b.left), ui::Dp(left), "left", BoundsTolerance(tol));
        AssertIsEqualTo(ui::Dp(b.top), ui::Dp(top), "top", BoundsTolerance(tol));
        return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertLeftPositionInRootIsEqualTo(float dp, float tol) {
        AssertIsEqualTo(ui::Dp(GetUnclippedBoundsInRoot().left), ui::Dp(dp), "left", BoundsTolerance(tol)); return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertTopPositionInRootIsEqualTo(float dp, float tol) {
        AssertIsEqualTo(ui::Dp(GetUnclippedBoundsInRoot().top), ui::Dp(dp), "top", BoundsTolerance(tol)); return *this;
    }
}
