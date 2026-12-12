// material-color-utilities cpp/quantize/{celebi,wsmeans}_test.cc. Check the color maps
// returned for ARGB inputs, not raster output.
#include "Check.h"
#include "cpp/quantize/celebi.h"
#include "cpp/quantize/lab.h"

using namespace material_color_utilities;

TEST(CelebiQuantizesTransparentColorsByRgb) {
    const auto single = QuantizeCelebi({ 0x20f93013 }, 1);
    CHECK_EQ(single.color_to_count.size(), 1u);
    CHECK_EQ(single.color_to_count.at(0xfff93013), 1u);
    CHECK_EQ(single.input_pixel_to_cluster_pixel.at(0x20f93013), 0xfff93013u);
    const auto same = QuantizeCelebi({ 0x00ff0000, 0x80ff0000, 0xffff0000, 0xffff0000 }, 16);
    CHECK_EQ(same.color_to_count.size(), 1u);
    CHECK_EQ(same.color_to_count.at(0xffff0000), 4u);
    CHECK_EQ(same.input_pixel_to_cluster_pixel.size(), 3u);
    CHECK(QuantizeCelebi({}, 256).color_to_count.empty());
    CHECK(QuantizeCelebi({ 0xffffffff }, 0).input_pixel_to_cluster_pixel.empty());
}

TEST(WsmeansUsesOnlyTheSuppliedStartingClusters) {
    constexpr Argb red = 0xffff0000, green = 0xff00ff00, blue = 0xff0000ff;
    const auto none = QuantizeWsmeans({ red, green }, {}, 256);
    CHECK(none.color_to_count.empty() && none.input_pixel_to_cluster_pixel.empty());
    const auto one = QuantizeWsmeans({ red, green, blue }, { red }, 256);
    CHECK_EQ(one.color_to_count.size(), 1u);
    if (!one.color_to_count.empty()) CHECK_EQ(one.color_to_count.begin()->second, 3u);
    const auto two = QuantizeWsmeans({ red, red, blue }, { red, blue }, 256);
    CHECK_EQ(two.color_to_count.size(), 2u);
    CHECK_EQ(two.color_to_count.at(red), 2u);
    CHECK_EQ(two.color_to_count.at(blue), 1u);
}

TEST(QuantizerLabRoundTripsEachComponentValue) {
    for (unsigned i = 0; i < 256; ++i) {
        const Argb color = 0xff000000u | (i << 16) | ((255 - i) << 8) | ((i * 73) & 255);
        CHECK_EQ(IntFromLab(LabFromInt(color)), color);
    }
}
