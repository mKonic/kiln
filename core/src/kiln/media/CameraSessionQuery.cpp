#include "CameraSessionQuery.h"

#include <algorithm>

namespace kiln::media {
    namespace {
        detail::CameraSessionQuery& Query() {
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
            if (stream.kind == CameraSessionStreamKind::Recorder &&
                (parameters.highSpeed || stream.dynamicRangeProfile != 1 || !stream.physicalCameraId.empty())) return false;
            return stream.kind >= CameraSessionStreamKind::Preview && stream.kind <= CameraSessionStreamKind::Recorder &&
                stream.size.width > 0 && stream.size.height > 0 && stream.dynamicRangeProfile > 0 && stream.streamUseCase >= 0;
        })) return CameraSessionSupport::Unknown;
        return Query()(cameraId, streams, parameters);
    }

    void detail::SetCameraSessionQuery(CameraSessionQuery query) { Query() = std::move(query); }
}
