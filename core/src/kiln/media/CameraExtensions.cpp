#include "kiln/media/CameraExtensions.h"

#include <utility>

namespace kiln::media {
    namespace {
        CameraExtensionQuery& Query() {
            static CameraExtensionQuery query;
            return query;
        }
    }

    void SetCameraExtensionQuery(CameraExtensionQuery query) { Query() = std::move(query); }

    std::optional<CameraExtensionCapabilities> ExtensionCapabilities(std::string_view cameraId, ExtensionMode mode) {
        if (cameraId.empty() || int(mode) <= int(ExtensionMode::None) || !Query()) return std::nullopt;
        return Query()(cameraId, mode);
    }

    bool IsExtensionAvailable(std::string_view cameraId, ExtensionMode mode) {
        // Pinned ExtensionsManager never asks its vendor library about the normal mode.
        return mode == ExtensionMode::None || ExtensionCapabilities(cameraId, mode).has_value();
    }
}
