#include "CameraSessionQuery.h"
#include "kiln/PlatformPart.h"

#include <algorithm>

namespace kiln::media {
    namespace {
        constexpr bool RequiresStandardProfile(const CameraSessionStream& stream) {
            using Kind = CameraSessionStreamKind;
            return stream.kind == Kind::Yuv || stream.kind == Kind::Jpeg ||
                stream.kind == Kind::JpegUltraHdr || stream.kind == Kind::Raw;
        }

        detail::CameraSessionQuery& Query() {
            KILN_PLATFORM_PART(camera);
            static detail::CameraSessionQuery query;
            return query;
        }
    }

    CameraSessionSupport QueryCameraSessionSupport(std::string_view cameraId, std::span<const CameraSessionStream> streams,
                                                   const CameraSessionParameters& parameters) {
        if (cameraId.empty() || streams.empty() || !Query()) return CameraSessionSupport::Unknown;
        if (parameters.targetFps && (parameters.targetFps->first <= 0 || parameters.targetFps->second < parameters.targetFps->first))
            return CameraSessionSupport::Unknown;
        if (parameters.stabilization && (*parameters.stabilization < StabilizationMode::Off || *parameters.stabilization > StabilizationMode::Preview))
            return CameraSessionSupport::Unknown;
        if (!std::ranges::all_of(streams, [&](const auto& stream) {
            if ((stream.kind == CameraSessionStreamKind::Recorder || stream.kind == CameraSessionStreamKind::ProcessedVideo) &&
                (parameters.highSpeed || !stream.physicalCameraId.empty())) return false;
            return stream.kind >= CameraSessionStreamKind::Preview && stream.kind <= CameraSessionStreamKind::ProcessedVideo &&
                stream.size.width > 0 && stream.size.height > 0 && stream.dynamicRangeProfile > 0 && stream.streamUseCase >= 0;
        })) return CameraSessionSupport::Unknown;
        // JPEG/R carries a gain map, but its Camera2 BLOB surface is not a ten-bit target.
        const auto needsStandard = [](const CameraSessionStream& s) {
            return s.dynamicRangeProfile != 1 && RequiresStandardProfile(s);
        };
        if (!std::ranges::any_of(streams, needsStandard)) return Query()(cameraId, streams, parameters);
        std::vector<CameraSessionStream> normalized(streams.begin(), streams.end());
        for (auto& stream : normalized) if (needsStandard(stream)) stream.dynamicRangeProfile = 1;
        return Query()(cameraId, normalized, parameters);
    }

    void detail::SetCameraSessionQuery(CameraSessionQuery query) { Query() = std::move(query); }
}
