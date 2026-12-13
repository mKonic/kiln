// CameraX DynamicRangeResolver and the Camera2 dynamic-range profile map.
#include "Check.h"
#include "kiln/media/CameraDynamicRange.h"
#include "kiln/media/CameraHdrVideo.h"

#include <array>

using namespace kiln::media;

namespace {
    using E = DynamicRangeEncoding;
    constexpr DynamicRange sdr{ E::Sdr, 8 }, hlg{ E::Hlg, 10 }, hdr10{ E::Hdr10, 10 }, dv10{ E::DolbyVision, 10 };
    constexpr std::uint64_t kSdr = 1, kHlg = 2, kHdr10 = 4, kDvRef = 0x10, kDvOem = 0x40;

    auto Resolve(const CameraDynamicRangeCapabilities& caps, std::initializer_list<DynamicRange> requests,
                 std::initializer_list<std::uint64_t> attached = {}) {
        return ResolveCameraDynamicRanges(caps, { requests.begin(), requests.size() }, { attached.begin(), attached.size() });
    }
}

TEST(CameraDynamicRangeUsesRealProfileIdsAndPreservesConstraints) {
    struct Reset { ~Reset() { detail::SetCameraDynamicRangeQuery({}); } } reset;
    detail::SetCameraDynamicRangeQuery([](std::string_view id) -> CameraDynamicRangeCapabilities {
        if (id != "0") return {};
        return { { { dv10, kDvRef }, { dv10, kDvOem, kDvOem, true }, { sdr, kSdr },
                   { hlg, 0x1000 }, { hlg, kHlg }, { hlg, kHlg } }, 0x1000 };
    });
    const auto caps = AvailableCameraDynamicRanges("0");
    CHECK(caps.profiles.size() == 4 && caps.recommendedTenBitProfile == 0);
    CHECK(caps.profiles[2].id == kDvOem && caps.profiles[2].companionMask == kDvOem && caps.profiles[2].extraLatency);
    auto selected = Resolve(caps, { dv10 });
    CHECK(selected && selected->front().id == kDvOem);
    CHECK(AvailableCameraDynamicRanges("missing").profiles.empty());
    CHECK(!detail::Camera2DynamicRange(kSdr | kHlg));
    CHECK((detail::Camera2DynamicRange(0x400) == DynamicRange{ E::DolbyVision, 8 }));
}

TEST(CameraDynamicRangeResolvesSpecifiedPeersBeforeHdrAndSdrDefaults) {
    CameraDynamicRangeCapabilities caps{ { { sdr, kSdr }, { hlg, kHlg }, { hdr10, kHdr10 } }, kHdr10 };
    const DynamicRange anyHdr{ E::HdrUnspecified, 0 };
    auto selected = Resolve(caps, { {}, anyHdr, hlg });
    CHECK(selected && selected->size() == 3 && (*selected)[0].range == hlg && (*selected)[1].range == hlg);
    selected = Resolve(caps, { {}, anyHdr });
    CHECK(selected && (*selected)[0].range == hdr10 && (*selected)[1].range == hdr10);
    selected = Resolve(caps, { {}, { E::Sdr, 0 } });
    CHECK(selected && (*selected)[0].range == sdr && (*selected)[1].range == sdr);
    selected = Resolve(caps, { {} }, { kHlg });
    CHECK(selected && selected->front().range == hlg);
    caps.recommendedTenBitProfile = 0;
    selected = Resolve(caps, { anyHdr });
    CHECK(selected && selected->front().range == hlg);
    CHECK(!Resolve(caps, { { E::HdrUnspecified, 8 } }));
    CHECK(!Resolve(caps, { { E::Sdr, 10 } }));
}

TEST(CameraDynamicRangeHonorsBidirectionalCompanionConstraints) {
    const CameraDynamicRangeCapabilities caps{
        { { sdr, kSdr, kSdr | kHlg }, { hlg, kHlg, kSdr | kHlg }, { hdr10, kHdr10, kHdr10 } }, kHdr10 };
    const DynamicRange anyHdr{ E::HdrUnspecified, 10 };
    auto selected = Resolve(caps, { anyHdr, sdr });
    CHECK(selected && selected->front().range == hlg);
    CHECK(!Resolve(caps, { hdr10, sdr }));
    CHECK(!Resolve(caps, { hdr10 }, { kSdr }));
    CHECK(!Resolve(caps, {}, { kSdr, kHdr10 }));
    CHECK(!Resolve(caps, {}, { 0x1000 }));
    auto same = Resolve(caps, { hdr10, {} });
    CHECK(same && (*same)[1].range == hdr10);
    // Unknown bits in a nonempty companion mask are not permission to mix known profiles.
    const CameraDynamicRangeCapabilities unknown{{ { sdr, kSdr }, { hlg, kHlg, 0x1000 } }};
    CHECK(!Resolve(unknown, { sdr, hlg }));
}

TEST(CameraHdrVideoRequiresAnEncoderForTheSameDeclaredCameraRange) {
    const CameraDynamicRangeCapabilities camera{
        { { sdr, kSdr, kSdr | kHlg }, { hlg, kHlg }, { hdr10, kHdr10, kHdr10 } }, kHdr10 };
    const HdrVideoProfile hd{ Quality::Hd, { 1280, 720 }, hlg, "codec", "video/hevc", 2, 30, 5'000'000, 1, 30'000'000 };
    auto fhd = hd;
    fhd.quality = Quality::Fhd;
    fhd.size = { 1920, 1080 };
    auto hdr10Encoder = fhd;
    hdr10Encoder.range = hdr10;
    hdr10Encoder.codecProfile = 4096;
    const std::array profiles{ hd, fhd, hdr10Encoder };
    auto selected = SelectHdrVideoProfile(camera, profiles, {}, {});
    CHECK(selected && selected->camera.id == kHdr10 && selected->encoder == hdr10Encoder);
    const std::array preview{ kSdr };
    selected = SelectHdrVideoProfile(camera, profiles, {}, {}, preview);
    CHECK(selected && selected->camera.id == kHlg && selected->encoder == fhd);
    CHECK(!SelectHdrVideoProfile(camera, profiles, {}, hdr10, preview));
    CHECK(!SelectHdrVideoProfile(camera, profiles, {}, sdr));
    CHECK(!SelectHdrVideoProfile(camera, {}, {}, hlg));
    CHECK(!SelectHdrVideoProfile(camera, std::span(&hd, 1), {}, hdr10));
    selected = SelectHdrVideoProfile(camera, profiles, { .qualities = { Quality::Hd } }, hlg);
    CHECK(selected && selected->encoder == hd);
    // An attached HDR profile can constrain negotiation even if there is no encoder for it.
    auto mix = camera;
    mix.profiles[2].companionMask = kHdr10 | kHlg;
    const std::array existing{ kHdr10 };
    selected = SelectHdrVideoProfile(mix, std::span(&hd, 1), {}, {}, existing);
    CHECK(selected && selected->camera.id == kHlg);
}
