#include "Check.h"
#include "kiln/media/CameraSessionQuery.h"

using namespace kiln::media;

TEST(CameraSessionQueryDoesNotInferSupportAndPassesExplicitDescriptors) {
    struct Reset { ~Reset() { detail::SetCameraSessionQuery({}); } } reset;
    using Kind = CameraSessionStreamKind;
    using Support = CameraSessionSupport;
    CameraSessionStream streams[]{ { Kind::Preview, { 1280, 720 }, "4", 1, 1 }, { Kind::Encoder, { 1280, 720 }, "5", 2, 3 } };
    const CameraSessionParameters parameters{ StabilizationMode::Preview, std::pair{ 30, 60 }, false };
    CHECK(QueryCameraSessionSupport("camera", streams, parameters) == Support::Unknown);
    int calls = 0;
    auto answer = Support::Unsupported;
    detail::SetCameraSessionQuery([&](std::string_view id, std::span<const CameraSessionStream> outputs, const CameraSessionParameters& p) {
        ++calls;
        CHECK(id == "camera" && outputs.size() == 2);
        CHECK(outputs[0].physicalCameraId == "4" && outputs[0].streamUseCase == 1);
        CHECK(outputs[1].kind == Kind::Encoder && outputs[1].size.width == 1280 && outputs[1].dynamicRangeProfile == 2);
        CHECK(p.stabilization == StabilizationMode::Preview && p.targetFps && p.targetFps->first == 30 && p.targetFps->second == 60);
        return answer;
    });
    CHECK(QueryCameraSessionSupport("camera", streams, parameters) == Support::Unsupported);
    answer = Support::Supported;
    CHECK(QueryCameraSessionSupport("camera", streams, parameters) == Support::Supported);
    answer = Support::Unknown;
    CHECK(QueryCameraSessionSupport("camera", streams, parameters) == Support::Unknown);
    auto invalid = parameters;
    invalid.targetFps = std::pair{ 60, 30 };
    CHECK(QueryCameraSessionSupport("camera", streams, invalid) == Support::Unknown);
    streams[1].kind = Kind::Recorder;
    CHECK(QueryCameraSessionSupport("camera", streams, parameters) == Support::Unknown); // No physical processor.
    streams[1].dynamicRangeProfile = 1;
    CHECK(QueryCameraSessionSupport("camera", streams, parameters) == Support::Unknown);
    streams[1].physicalCameraId.clear();
    invalid = parameters;
    invalid.highSpeed = true;
    CHECK(QueryCameraSessionSupport("camera", streams, invalid) == Support::Unknown);
    streams[0].size.width = 0;
    CHECK(QueryCameraSessionSupport("camera", streams, parameters) == Support::Unknown);
    CHECK(calls == 3);
}

TEST(CameraSessionQueryKeepsHdrOnlyOnTenBitCapableTargets) {
    struct Reset { ~Reset() { detail::SetCameraSessionQuery({}); } } reset;
    using Kind = CameraSessionStreamKind;
    const CameraSessionStream streams[]{
        {Kind::Preview, {1280,720}, {}, 2}, {Kind::P010, {640,480}, {}, 2},
        {Kind::EmbeddedPreview, {1280,720}, {}, 2}, {Kind::PrivateAnalysis, {640,480}, {}, 2},
        {Kind::Encoder, {1280,720}, {}, 2}, {Kind::Recorder, {1280,720}, {}, 2},
        {Kind::JpegUltraHdr, {4000,3000}, "4", 2, 2}, {Kind::Jpeg, {4000,3000}, {}, 2},
        {Kind::Yuv, {640,480}, {}, 2}, {Kind::Raw, {4000,3000}, {}, 2},
    };
    detail::SetCameraSessionQuery([&](std::string_view, std::span<const CameraSessionStream> normalized, const CameraSessionParameters&) {
        CHECK(normalized.size() == std::size(streams));
        for (std::size_t i = 0; i < normalized.size(); ++i) {
            const auto& s = normalized[i];
            CHECK(s.dynamicRangeProfile == (i < 6 ? 2 : 1));
            CHECK(s.size == streams[i].size && s.kind == streams[i].kind &&
                  s.physicalCameraId == streams[i].physicalCameraId && s.streamUseCase == streams[i].streamUseCase);
        }
        return CameraSessionSupport::Supported;
    });
    CHECK(QueryCameraSessionSupport("camera", streams) == CameraSessionSupport::Supported);
    CHECK(streams[6].dynamicRangeProfile == 2);
}
