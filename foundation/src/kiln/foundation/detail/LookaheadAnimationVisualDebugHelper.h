#pragma once

#include "kiln/foundation/LookaheadAnimationVisualDebug.h"
#include "kiln/animation/Spec.h"
#include "kiln/ui/LayoutNode.h"

namespace kiln::foundation { class TextMeasurer; }

namespace kiln::foundation::detail {
    const LookaheadAnimationVisualDebugConfig& VisualDebugConfig(const ui::ModifierNode& node);
    void DrawProgressIndicator(ui::DrawScope& draw, ui::Size size, std::int64_t startNanos);
    std::string MatchLabel(std::string_view key, int matches);

    class LookaheadAnimationVisualDebugHelper {
    public:
        void CalculatePath(const anim::SpecPtr& spec, ui::Rect from, ui::Rect to, anim::Vec velocity = {});
        void DrawInactive(ui::DrawScope& draw, const ui::ModifierNode& node, ui::Size size, std::string_view label);
        void DrawMismatch(ui::DrawScope& draw, const ui::ModifierNode& node, ui::Size size, std::string_view label, int matches);
        void DrawActive(ui::DrawScope& draw, const ui::ModifierNode& node, ui::Rect current, ui::Rect target, std::uint64_t key, std::string_view label);
    private:
        void Label(ui::DrawScope& draw, const ui::ModifierNode& node, ui::Color color, std::string_view label, bool mismatch = false);
        std::shared_ptr<TextMeasurer> m_Measurer;
        gfx::Path m_Path;
        ui::Offset m_Delta;
    };
}
