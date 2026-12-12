#pragma once

#include "kiln/ui/DrawInspection.h"
#include "kiln/test/ComposeUiTest.h"

namespace kiln::test {
    struct DrawInspection : ui::detail::DrawInspection {
        struct Command {
            ui::Rect bounds;
            ui::Color color;
            float stroke = 0;
            bool dashed = false;
            std::optional<ui::Offset> gradientCenter;
        };
        std::vector<Command> commands;
        std::vector<float> layerAlphas;
        std::vector<ui::Rect> paragraphs;
        struct ImageCommand {
            ui::Rect bounds;
            gfx::ImageBitmap image;
            gfx::FilterQuality quality;
        };
        std::vector<ImageCommand> images;
        static ui::Rect Map(const gfx::Matrix& m, ui::Rect r) {
            const auto a = m.Map({ r.left, r.top }), b = m.Map({ r.right, r.bottom });
            return { a.x, a.y, b.x, b.y };
        }
        void Rectangle(const gfx::Matrix& m, ui::Rect bounds, ui::Color color) override {
            commands.push_back({ Map(m, bounds), color });
        }
        void Path(const gfx::Matrix& m, const gfx::Path& path, const gfx::Brush& brush, const gfx::Stroke* stroke) override {
            if (brush.colors.empty()) return;
            Command command{ Map(m, path.Bounds()), brush.colors.front(), stroke ? stroke->width : 0, stroke && stroke->pathEffect };
            if (brush.kind == gfx::Brush::Kind::Radial) command.gradientCenter = brush.center;
            commands.push_back(command);
        }
        void Paragraph(const gfx::Matrix& m, ui::Rect r) override { paragraphs.push_back(Map(m, r)); }
        void Layer(const gfx::Matrix&, ui::Rect, float alpha) override { layerAlphas.push_back(alpha); }
        void Image(const gfx::Matrix& m, ui::Rect r, const gfx::ImageBitmap& image, gfx::FilterQuality quality) override {
            images.push_back({ Map(m, r), image, quality });
        }
        void Capture(ComposeUiTest& rule) {
            paragraphs.clear();
            commands.clear();
            layerAlphas.clear();
            images.clear();
            struct Restore {
                ui::detail::DrawInspection* previous;
                ~Restore() { current = previous; }
            } restore{ std::exchange(current, this) };
            rule.Owner().Draw({});
        }
    };
}
