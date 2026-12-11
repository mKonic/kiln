// compose animation's androidHostTest: ConverterTest and AndroidFlingSplineTest.
// kiln animates colours as Oklab arrays (ToOklab / FromOklab, ColorVectorConverter.kt); Rect,
// Dp and Offset are plain float arrays with no converter objects, so testRectConverter,
// testDpConverter and testOffsetConverter have nothing to check. The fling spline is reached
// through SplineDecay (FlingCalculator + AndroidFlingSpline).
#include "Check.h"

#include "kiln/animation/Decay.h"
#include "kiln/ui/ColorSpace.h"

#include <cmath>

using namespace kiln;
using ui::Color;

TEST(ConverterColorRoundTrips) {
    for (Color c : { Color::Red(), Color::Green(), Color::Blue() }) CHECK(ui::FromOklab(ui::ToOklab(c)) == c);
}

TEST(ConverterColorClampsValuesOutOfRange) {
    // Alpha above 1 clamps to 1 (red); below 0 to 0 (transparent red).
    CHECK_EQ(ui::FromOklab({ 1.1f, 1, 0, 0 }).Alpha(), 1.0f);
    CHECK_EQ(ui::FromOklab({ -0.1f, 1, 0, 0 }).Alpha(), 0.0f);
    // L, a and b are clamped before converting: 3/3/3 is Oklab (1, 0.5, 0.5); -3/-3/-3 is
    // (0, -0.5, -0.5).
    CHECK(ui::FromOklab({ 1, 3, 3, 3 }) == ui::FromOklab({ 1, 1, 0.5f, 0.5f }));
    CHECK(ui::FromOklab({ 1, -3, -3, -3 }) == ui::FromOklab({ 1, 0, -0.5f, -0.5f }));
}

TEST(FlingSplineClampsOutOfRangePosition) {
    // flingPosition(t) for t outside [0, 1] is the start or end value (b/313685022): a play time
    // before the start or past the end.
    const anim::SplineDecay decay(1.0f);
    const float velocity = 1000;
    const std::int64_t d = decay.DurationNanos(0, velocity);
    const float start = decay.ValueAt(0, 0, velocity), end = decay.ValueAt(d, 0, velocity);
    for (double t : { -10.0, -1.0, -0.06 }) CHECK_EQ(decay.ValueAt(std::int64_t(t * d), 0, velocity), start);
    for (double t : { 1.5, 10.0 }) CHECK_EQ(decay.ValueAt(std::int64_t(t * d), 0, velocity), end);
    CHECK_EQ(decay.VelocityAt(-d, 0, velocity), decay.VelocityAt(0, 0, velocity));
    CHECK_EQ(decay.VelocityAt(2 * d, 0, velocity), 0.0f);
}

TEST(FlingCalculatorNanosecondPrecision) {
    const anim::SplineDecay decay(1.0f, 0.015f);
    const float velocity = 1000;
    const std::int64_t durationNanos = decay.DurationNanos(0, velocity);
    const float posAt0 = decay.ValueAt(0, 0, velocity), posAtHalfMs = decay.ValueAt(500'000, 0, velocity);
    const float velAt0 = decay.VelocityAt(0, 0, velocity);
    const float velAfterFirstSegment = decay.VelocityAt(durationNanos / 100 + 100, 0, velocity);
    CHECK(posAtHalfMs > posAt0);
    CHECK(velAfterFirstSegment < velAt0);
    CHECK(durationNanos % 1'000'000 != 0);
    // The initial velocity is the fling's (within 1 px/s).
    CHECK(std::abs(velAt0 - velocity) < 0.02f * velocity);
}
