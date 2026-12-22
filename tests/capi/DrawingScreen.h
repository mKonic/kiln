// One screen, written in kiln++ (KilnppDrawing.cpp) and in Rust (rust/src/drawing.rs), that must draw
// the same in both: paints with blending, strokes with path effects, groups, text, meshes, painters,
// recorded layers, cached drawing and particles; and paths measured, moved and joined.
#pragma once

#include "../Check.h"

#include "kiln/test/ComposeUiTest.h"
#include "kiln/ui/DrawInspection.h"
#include "kiln/ui/Locals.h"

#include <cmath>
#include <string>
#include <vector>

namespace drawing_screen {
    // What was drawn, by colour.
    struct Probe : kiln::ui::detail::DrawInspection {
        struct Shape { kiln::ui::Rect bounds; uint32_t argb; bool dashed; kiln::gfx::BlendMode blend; };
        std::vector<Shape> shapes;
        std::vector<float> layers;
        int paragraphs = 0, meshes = 0;
        static kiln::ui::Rect Map(const kiln::gfx::Matrix& m, kiln::ui::Rect r) {
            const auto a = m.Map({ r.left, r.top }), b = m.Map({ r.right, r.bottom });
            return { a.x, a.y, b.x, b.y };
        }
        void Rectangle(const kiln::gfx::Matrix& m, kiln::ui::Rect r, kiln::ui::Color c) override { shapes.push_back({ Map(m, r), c.argb, false, {} }); }
        void BrushRectangle(const kiln::gfx::Matrix& m, kiln::ui::Rect r, const kiln::gfx::Brush& b, float) override {
            if (!b.colors.empty()) shapes.push_back({ Map(m, r), b.colors.front().argb, false, {} });
        }
        void Path(const kiln::gfx::Matrix& m, const kiln::gfx::Path& p, const kiln::gfx::Brush& b, const kiln::gfx::Stroke* s) override {
            if (!b.colors.empty()) shapes.push_back({ Map(m, p.Bounds()), b.colors.front().argb, s && s->pathEffect, {} });
        }
        void RoundRectangle(const kiln::gfx::Matrix& m, kiln::ui::Rect r, kiln::ui::Color c) override { shapes.push_back({ Map(m, r), c.argb, false, {} }); }
        void Paragraph(const kiln::gfx::Matrix&, kiln::ui::Rect) override { ++paragraphs; }
        void Layer(const kiln::gfx::Matrix&, kiln::ui::Rect, float alpha) override { layers.push_back(alpha); }
        void Vertices(const kiln::gfx::Matrix&, const kiln::gfx::Vertices&, const kiln::gfx::Brush&, kiln::gfx::BlendMode) override { ++meshes; }
        const Shape* Find(uint32_t argb) const {
            for (const auto& s : shapes) if (s.argb == argb) return &s;
            return nullptr;
        }
    };
}

inline void CheckDrawingScreen(void (*content)()) {
    using namespace drawing_screen;
    kiln::test::ComposeUiTest rule;
    // As the app does: the particles' sprites are drawn for the window they are in.
    rule.SetContent([&rule, content] { kiln::rt::Composition::Current()->Provide(kiln::ui::LocalOwner, &rule.Owner(), [content] { content(); }); });
    rule.WaitForIdle();
    const auto bounds = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; };
    const auto says = [&](const char* tag) {
        const auto& t = rule.OnNodeWithTag(tag).FetchSemanticsNode().config.text;
        return t.empty() ? std::string() : std::string(t.front());
    };
    const auto near = [](float a, float b) { return std::abs(a - b) <= 1.5f; };
    const float px = bounds("ten").Width() / 10;

    CHECK_EQ(says("paths"), std::string("70 long, at 30 0, moved to 10 5 40 45, joined 30 wide"));
    CHECK_EQ(says("measured"), std::string("1 line"));

    Probe probe;
    const auto draw = [&] {
        probe = {};
        auto* previous = std::exchange(kiln::ui::detail::DrawInspection::current, &probe);
        rule.Owner().Draw({});
        kiln::ui::detail::DrawInspection::current = previous;
    };
    draw();
    const auto canvas = bounds("canvas");
    // A plain rectangle, a dashed circle, a path blended in.
    const auto* red = probe.Find(0xFFFF0000);
    CHECK(red != nullptr);
    if (red) {
        CHECK(near(red->bounds.left, canvas.left) && near(red->bounds.top, canvas.top));
        CHECK(near(red->bounds.right - red->bounds.left, 10 * px));
    }
    const auto* blue = probe.Find(0xFF0000FF);
    CHECK(blue != nullptr && blue->dashed);
    const auto* green = probe.Find(0xFF00FF00);
    CHECK(green != nullptr);
    if (green) CHECK(near(green->bounds.right - green->bounds.left, 30 * px));
    // Drawn together at half strength.
    bool half = false;
    for (float a : probe.layers) half = half || std::abs(a - 0.5f) < 0.01f;
    CHECK(half);
    CHECK(probe.Find(0xFFFFFF00) != nullptr);   // inside the group
    CHECK(probe.paragraphs >= 1);
    CHECK(probe.meshes >= 2);                    // the mesh and the mesh gradient
    CHECK(probe.Find(0xFF00FFFF) != nullptr);    // a painter
    CHECK(probe.Find(0xFFFF00FF) != nullptr);    // recorded in a layer, drawn from it
    const auto* cached = probe.Find(0xFF808080);  // drawn by the cache
    CHECK(cached != nullptr);
    if (cached) CHECK(near(cached->bounds.right - cached->bounds.left, bounds("cached").Width()));

    const auto* shaped = probe.Find(0xFF123456);  // in a shape of the app's own
    CHECK(shaped != nullptr);
    if (shaped) CHECK(near(shaped->bounds.right - shaped->bounds.left, bounds("shaped").Width() / 2));
    CHECK_EQ(says("speed"), std::string("1000 px/s"));
    const auto* marked = probe.Find(0xFF654321);  // behind "this" only
    CHECK(marked != nullptr);
    if (marked) CHECK(marked->bounds.left > bounds("marked").left + 5 && marked->bounds.right < bounds("marked").right - 5);
    const auto* drawn = probe.Find(0xFF765432);   // over the whole text: 14 letters
    CHECK(drawn != nullptr);
    if (drawn) CHECK(near(drawn->bounds.right - drawn->bounds.left, 14));
    CHECK(near(bounds("at the left").left, bounds("around").left));   // not mirrored

    // Particles: spawned by hand, then drawn.
    // Particles: spawned by hand, drawn while they live, gone after a tenth of a second.
    CHECK_EQ(says("particles"), std::string("0 of 10"));
    const int before = probe.meshes;
    rule.MainClock().autoAdvance = false;
    rule.OnNodeWithTag("spawn").PerformClick();
    rule.MainClock().AdvanceTimeByFrame();
    CHECK_EQ(says("particles"), std::string("3 of 10"));
    draw();
    CHECK(probe.meshes > before);   // the sprites as well now
    rule.MainClock().autoAdvance = true;
    rule.WaitForIdle();
    CHECK_EQ(says("gone"), std::string("3 gone"));
}
