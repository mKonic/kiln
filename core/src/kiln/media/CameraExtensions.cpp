#include "kiln/media/CameraExtensions.h"
#include "kiln/PlatformPart.h"

#include <algorithm>
#include <utility>

namespace kiln::media {
    namespace {
        CameraExtensionQuery& Query() {
            KILN_PLATFORM_PART(camera);
            static CameraExtensionQuery query;
            return query;
        }
        CameraExtensionLatencyQuery& LatencyQuery() {
            KILN_PLATFORM_PART(camera);
            static CameraExtensionLatencyQuery query;
            return query;
        }
    }

    void SetCameraExtensionQuery(CameraExtensionQuery query) { Query() = std::move(query); }
    void SetCameraExtensionLatencyQuery(CameraExtensionLatencyQuery query) { LatencyQuery() = std::move(query); }

    std::optional<CameraExtensionCapabilities> ExtensionCapabilities(std::string_view cameraId, ExtensionMode mode) {
        if (cameraId.empty() || int(mode) <= int(ExtensionMode::None) || !Query()) return std::nullopt;
        return Query()(cameraId, mode);
    }

    bool IsExtensionAvailable(std::string_view cameraId, ExtensionMode mode) {
        // Pinned ExtensionsManager never asks its vendor library about the normal mode.
        return mode == ExtensionMode::None || ExtensionCapabilities(cameraId, mode).has_value();
    }

    std::optional<CaptureLatencyRange> EstimatedCaptureLatencyRange(std::string_view cameraId, ExtensionMode mode) {
        if (!LatencyQuery()) return std::nullopt;
        const auto caps = ExtensionCapabilities(cameraId, mode);
        if (!caps) return std::nullopt;
        // ExtensionsManager asks for the maximum supported JPEG size.
        const auto largest = std::ranges::max_element(caps->jpegSizes, {}, [](ui::IntSize size) {
            return std::int64_t(size.width) * size.height;
        });
        const auto range = LatencyQuery()(cameraId, mode, largest == caps->jpegSizes.end() ? ui::IntSize{} : *largest);
        if (!range || range->minimumMs < 0 || range->maximumMs < range->minimumMs) return std::nullopt;
        return range;
    }
}
