#pragma once

// Headless display-list inspection. Only the replay pass of a draw without a renderer
// reports commands. Bounds are local, before clipping, and the transform maps them to root.
#include "kiln/ui/Draw.h"

namespace kiln::ui::detail {
    struct DrawInspection {
        virtual ~DrawInspection() = default;
        virtual void Rectangle(const gfx::Matrix&, Rect, Color) {}
        virtual void RoundRectangle(const gfx::Matrix&, Rect, Color) {}
        virtual void BrushRectangle(const gfx::Matrix&, Rect, const gfx::Brush&, float) {}
        virtual void Path(const gfx::Matrix&, const gfx::Path&, const gfx::Brush&, const gfx::Stroke*) {}
        virtual void Paragraph(const gfx::Matrix&, Rect) {}
        virtual void Layer(const gfx::Matrix&, Rect, float) {}
        virtual void Image(const gfx::Matrix&, Rect, const gfx::ImageBitmap&, gfx::FilterQuality) {}
        virtual void Vertices(const gfx::Matrix&, const gfx::Vertices&, const gfx::Brush&, gfx::BlendMode) {}
        virtual void Backdrop(const gfx::Matrix&, Rect, const std::vector<DrawScope::LayerBlur>&, Offset) {}
        virtual void Lighting(const gfx::Matrix&, Rect, const std::vector<float>&) {}
        virtual void Glass(const gfx::Matrix&, const std::vector<GlassPiece>&, const GlassOptics&) {}
        inline static thread_local DrawInspection* current = nullptr;
    };
}
