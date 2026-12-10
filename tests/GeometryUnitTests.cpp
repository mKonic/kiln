// ui-geometry / ui-unit operations, ported from RoundRectTest, RectTest, OffsetTest, IntOffsetTest,
// IntRectTest and TextUnitTest.
#include "Check.h"

#include <limits>

#include "kiln/graphics/Path.h"
#include "kiln/text/TextStyle.h"
#include "kiln/ui/Geometry.h"

using namespace kiln;
using ui::Offset;
using ui::Rect;

TEST(RoundRectContainsScalesItsRadii) {
    auto check = [](float s) {
        gfx::RoundRect r{ Rect{ 1, 1, 2, 2 }, { 0.5f * s, 0.5f * s }, { 0.25f * s, 0.25f * s }, { 0.25f * s, 0.75f * s }, { 0, 0 } };
        CHECK(!r.Contains({ 1.0f, 1.0f }));
        CHECK(!r.Contains({ 1.1f, 1.1f }));
        CHECK(r.Contains({ 1.15f, 1.15f }));
        CHECK(!r.Contains({ 2.0f, 1.0f }));
        CHECK(!r.Contains({ 1.93f, 1.07f }));
        CHECK(!r.Contains({ 1.97f, 1.7f }));
        CHECK(r.Contains({ 1.7f, 1.97f }));
        CHECK(r.Contains({ 1.0f, 1.99f }));
    };
    check(1);
    check(10000);   // testRoundRectContainsLargeRadii
}

TEST(RectInflateOverlapsAndDimensions) {
    const Rect r{ 0, 0, 10, 20 };
    CHECK_EQ(r.Inflate(5), (Rect{ -5, -5, 15, 25 }));
    CHECK_EQ(r.Deflate(2), (Rect{ 2, 2, 8, 18 }));
    CHECK(r.Overlaps({ 5, 5, 15, 15 }));
    CHECK(!r.Overlaps({ 10, 0, 20, 20 }));   // touching edges do not overlap
    CHECK_EQ(r.MaxDimension(), 20.0f);
    CHECK_EQ((Rect{ 10, 0, 0, 5 }).MinDimension(), 5.0f);   // magnitudes
    CHECK(r.IsFinite() && !r.IsInfinite());
    CHECK((Rect{ 0, 0, INFINITY, 1 }).IsInfinite());
    CHECK(!(Rect{ 0, NAN, 1, 1 }).IsFinite());
    const ui::IntRect ir{ 0, 0, 10, 10 };
    CHECK_EQ(ir.Inflate(1), (ui::IntRect{ -1, -1, 11, 11 }));
    CHECK(ir.Overlaps({ 9, 9, 12, 12 }) && !ir.Overlaps({ 10, 0, 12, 10 }));
    CHECK_EQ((ui::IntRect{ 0, 0, -30, 4 }).MaxDimension(), 30);
}

TEST(OffsetAndIntOffsetArithmetic) {
    const Offset o{ 3, 4 };
    CHECK_EQ(o.GetDistance(), 5.0f);
    CHECK_EQ(o.GetDistanceSquared(), 25.0f);
    CHECK_EQ(-o, (Offset{ -3, -4 }));
    CHECK_EQ(o * 2, (Offset{ 6, 8 }));
    CHECK_EQ(o / 2, (Offset{ 1.5f, 2 }));
    CHECK_EQ((Offset{ 5, -7 } % 3), (Offset{ 2, -1 }));
    CHECK(o.IsValid() && (Offset{ INFINITY, 0 }).IsValid() && !(Offset{ NAN, 0 }).IsValid());
    const ui::IntOffset i{ 10, -10 };
    CHECK_EQ(i * 0.25f, (ui::IntOffset{ 3, -2 }));   // 2.5 -> 3, -2.5 -> -2 (round half up)
    CHECK_EQ(i / 4.0f, (ui::IntOffset{ 3, -2 }));
    CHECK_EQ(i % 3, (ui::IntOffset{ 1, -1 }));
    CHECK_EQ(-i, (ui::IntOffset{ -10, 10 }));
    CHECK_EQ((ui::IntSize{ 3, 5 } * 2), (ui::IntSize{ 6, 10 }));
    CHECK_EQ((ui::DpSize{ ui::Dp(4), ui::Dp(8) } / 2), (ui::DpSize{ ui::Dp(2), ui::Dp(4) }));
    const ui::Density d{ 2, 1 };
    CHECK_EQ(d.ToDpSize({ 10, 20 }), (ui::DpSize{ ui::Dp(5), ui::Dp(10) }));
    CHECK(!d.ToDpSize(ui::Size::Unspecified()).Specified());
    CHECK_EQ(text::ToSp(d, ui::Dp(16)), text::Sp(16));
    CHECK_EQ(text::ToSp(d, 32.0f), text::Sp(16));
}

TEST(TextUnitArithmeticKeepsTheUnit) {
    CHECK_EQ(text::Sp(3) * 2, text::Sp(6));
    CHECK_EQ(text::Em(3) / 2, text::Em(1.5f));
    CHECK_EQ(-text::Sp(3), text::Sp(-3));
    CHECK(text::Sp(1) < text::Sp(2));
    CHECK_THROWS(text::Sp(1) < text::Em(2));
    CHECK_THROWS(text::TextUnit::Unspecified() * 2);
}

TEST(RoundJavaSaturatesAsMathRound) {
    CHECK_EQ(kiln::ui::RoundJava(2.5f), 3);
    CHECK_EQ(kiln::ui::RoundJava(-2.5f), -2);
    CHECK_EQ(kiln::ui::RoundJava(float(std::numeric_limits<int>::max())), std::numeric_limits<int>::max());
    CHECK_EQ(kiln::ui::RoundJava(-3e9f), std::numeric_limits<int>::min());
    CHECK_EQ(kiln::ui::RoundJava(std::numeric_limits<float>::quiet_NaN()), 0);
}

TEST(GeometryLerpAndMixedOffsetArithmetic) {
    // RectTest.lerp, SizeTest.testSizeLerp; RoundRect and CornerRadius (an Offset) componentwise.
    CHECK(ui::Lerp(Rect{ 0, 0, 100, 100 }, Rect{ 50, 50, 200, 200 }, 0.5f) == (Rect{ 25, 25, 150, 150 }));
    CHECK(ui::Lerp(ui::Size{ 100, 200 }, ui::Size{ 300, 500 }, 0.5f) == (ui::Size{ 200, 350 }));
    CHECK(ui::Lerp(Offset{ 0, 10 }, Offset{ 10, 30 }, 0.25f) == (Offset{ 2.5f, 15 }));
    const gfx::RoundRect a = gfx::RoundRect::Uniform({ 0, 0, 10, 10 }, 2), b = gfx::RoundRect::Uniform({ 10, 10, 30, 30 }, 6);
    CHECK(gfx::Lerp(a, b, 0.5f) == gfx::RoundRect::Uniform({ 5, 5, 20, 20 }, 4));
    // IntOffset.kt: Offset ± IntOffset and IntOffset ± Offset are Offsets.
    CHECK((Offset{ 1.5f, 2 } + ui::IntOffset{ 1, 2 }) == (Offset{ 2.5f, 4 }));
    CHECK((Offset{ 1.5f, 2 } - ui::IntOffset{ 1, 2 }) == (Offset{ 0.5f, 0 }));
    CHECK((ui::IntOffset{ 1, 2 } + Offset{ 0.5f, 0.25f }) == (Offset{ 1.5f, 2.25f }));
    CHECK((ui::IntOffset{ 1, 2 } - Offset{ 0.5f, 0.25f }) == (Offset{ 0.5f, 1.75f }));
}
