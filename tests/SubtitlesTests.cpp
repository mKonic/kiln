// The Subtitles composable (media3's SubtitlePainter): image cues.
#include "Check.h"
#include "DrawInspection.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Subtitles.h"
#include "kiln/test/ComposeUiTest.h"

#include <cmath>
#include <limits>
#include <vector>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using media::Cue;
using ui::Dp;

// SubtitlePainter.setupBitmapLayout: an image cue sized by `size` (and bitmapHeight, else its
// aspect ratio), placed at its position and line by their anchors, drawn filtered.
TEST(SubtitlesDrawImageCuesAtTheirAnchors) {
    std::vector<std::uint8_t> px(20 * 10 * 4, 0xFF);
    const gfx::ImageBitmap image = gfx::ImageBitmap::FromPixels(20, 10, px);
    media::CueGroup group;
    Cue keepsAspect;
    keepsAspect.bitmap = image;
    keepsAspect.position = 0.5f;
    keepsAspect.positionAnchor = Cue::kAnchorTypeMiddle;
    keepsAspect.line = 0.25f;
    keepsAspect.lineType = Cue::kLineTypeFraction;
    keepsAspect.lineAnchor = Cue::kAnchorTypeStart;
    keepsAspect.size = 0.5f;
    Cue givenHeight = keepsAspect;
    givenHeight.position = 1.0f;
    givenHeight.positionAnchor = Cue::kAnchorTypeEnd;
    givenHeight.line = 1.0f;
    givenHeight.lineAnchor = Cue::kAnchorTypeEnd;
    givenHeight.size = 0.25f;
    givenHeight.bitmapHeight = 0.5f;
    group.cues = { keepsAspect, givenHeight };
    DrawInspection draw;
    ComposeUiTest rule;
    rule.SetContent([&] { Subtitles(SizeMod({}, Dp(200), Dp(100)), group); });
    rule.WaitForIdle();
    draw.Capture(rule);
    CHECK_EQ(draw.images.size(), std::size_t(2));
    const float density = rule.Density();
    const int w = int(std::lround(200 * density)), h = int(std::lround(100 * density));
    if (draw.images.size() == 2) {
        // Half the width, the image's aspect ratio; centred on x, its top at a quarter down.
        const int width = int(std::lround(w * 0.5f)), height = int(std::lround(width * 0.5f));
        const auto& a = draw.images[0];
        CHECK(a.image == image && a.quality == gfx::FilterQuality::Medium);
        CHECK(std::abs(a.bounds.left - float(int(std::lround(w * 0.5f - float(width / 2))))) < 0.5f);
        CHECK(std::abs(a.bounds.top - float(int(std::lround(h * 0.25f)))) < 0.5f);
        CHECK(std::abs(a.bounds.Width() - float(width)) < 0.5f && std::abs(a.bounds.Height() - float(height)) < 0.5f);
        // A quarter wide and half high, in the bottom right corner.
        const auto& b = draw.images[1];
        const int bw = int(std::lround(w * 0.25f)), bh = int(std::lround(h * 0.5f));
        CHECK(std::abs(b.bounds.right - float(w)) < 0.5f && std::abs(b.bounds.bottom - float(h)) < 0.5f);
        CHECK(std::abs(b.bounds.Width() - float(bw)) < 0.5f && std::abs(b.bounds.Height() - float(bh)) < 0.5f);
    }
}

TEST(SubtitlesSkipsImageCuesWithUnusableGeometry) {
    const std::vector<std::uint8_t> rgba(4, 255);
    Cue valid;
    valid.bitmap = gfx::ImageBitmap::FromPixels(1, 1, rgba);
    valid.position = valid.line = 0.25f;
    valid.size = 0.5f;
    Cue unset = valid, nonfinite = valid, oversized = valid;
    unset.line = Cue::kDimenUnset; // e.g. an image with no usable TTML region
    nonfinite.bitmapHeight = std::numeric_limits<float>::quiet_NaN();
    oversized.size = std::numeric_limits<float>::max();
    media::CueGroup group{ .cues = { unset, nonfinite, oversized, valid } };
    ComposeUiTest rule;
    rule.SetContent([&] { Subtitles(SizeMod({}, Dp(200), Dp(100)), group); });
    rule.WaitForIdle();
    DrawInspection draw;
    draw.Capture(rule);
    CHECK_EQ(draw.images.size(), 1u);
}
