// One screen, written in kiln++ (KilnppLooks.cpp) and in Rust (rust/src/looks.rs), that must look the same
// in both: a blur as strong as a brush says, a light held to an element, the space in a marquee, a style
// that takes from one nobody has read, one that makes its shape anew
// each time, and a snap position of the app's own.
#pragma once

#include "DrawingScreen.h"

inline void CheckLooksScreen(void (*content)()) {
    using namespace kiln;
    test::ComposeUiTest rule;
    rule.SetContent([content] { content(); });
    rule.WaitForIdle();
    const auto bounds = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().boundsInRoot; };
    const auto near = [](float a, float b) { return std::abs(a - b) <= 1.5f; };
    const float px = bounds("ten").Width() / 10;

    struct Probe : drawing_screen::Probe {
        std::vector<ui::DrawScope::LayerBlur> blurs;
        std::vector<std::vector<float>> lit;
        std::vector<float> marquee;
        void Backdrop(const gfx::Matrix&, ui::Rect, const std::vector<ui::DrawScope::LayerBlur>& b, ui::Offset) override { blurs.insert(blurs.end(), b.begin(), b.end()); }
        void Lighting(const gfx::Matrix&, ui::Rect, const std::vector<float>& u) override { lit.push_back(u); }
        void Rectangle(const gfx::Matrix& m, ui::Rect r, ui::Color c) override {
            if (c.argb == 0xFF102030) marquee.push_back(Map(m, r).left);
            drawing_screen::Probe::Rectangle(m, r, c);
        }
    } probe;
    auto* previous = std::exchange(ui::detail::DrawInspection::current, &probe);
    rule.Owner().Draw({});
    ui::detail::DrawInspection::current = previous;

    // As strong as the brush says: clear at the top, and all of 12 dp at the bottom.
    CHECK_EQ(probe.blurs.size(), size_t(1));
    if (probe.blurs.size() == 1) {
        const auto& b = probe.blurs[0];
        CHECK(b.intensity && b.intensity->colors.size() == 2 && b.intensity->colors[0].argb == 0 && b.intensity->colors[1].argb == 0xFF000000);
        CHECK(near(b.maxRadius, 12 * px));
    }

    // The light is 5 dp into the lamp, wherever that is; the surface keeps the material it is given.
    CHECK_EQ(probe.lit.size(), size_t(1));
    if (probe.lit.size() == 1) {
        const auto& u = probe.lit[0];
        const auto lamp = bounds("lamp"), wall = bounds("wall");
        CHECK_EQ(u.size(), size_t(3 * 24));
        CHECK_EQ(u[2 * 24 + 3], 0.5f);
        CHECK(near(u[2 * 24 + 8], lamp.left - wall.left + 5 * px) && near(u[2 * 24 + 9], lamp.top - wall.top + 5 * px));
        CHECK_EQ(u[15], 7.0f);
    }

    // The second copy begins 30 dp before the end of the first.
    CHECK_EQ(probe.marquee.size(), size_t(2));
    if (probe.marquee.size() == 2) CHECK(near(std::abs(probe.marquee[1] - probe.marquee[0]), (110 - 30) * px));

    // The parent only has a style, and nothing reads it.
    CHECK_EQ(rule.OnNodeWithTag("nested").FetchSemanticsNode().config.text.front(), std::string("40 and 25"));
    // Read while composing, a shape made anew is the same shape: this settles.
    CHECK(rule.OnNodeWithTag("runs").FetchSemanticsNode().config.text.front().size() <= 3);

    // A snap position of its own is asked, with the item's place among all.
    rule.OnNodeWithTag("snap").PerformClick();
    rule.WaitForIdle();
    CHECK_EQ(rule.OnNodeWithTag("snap").FetchSemanticsNode().config.text.front(), std::string("Snap 10"));
}
