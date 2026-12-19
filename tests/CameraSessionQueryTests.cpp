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
    CHECK(QueryCameraSessionSupport("camera", streams, parameters) == Support::Unknown); // No HDR or physical processor.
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
