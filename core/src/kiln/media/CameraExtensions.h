#pragma once

#include "kiln/ui/Geometry.h"
#include <kiln/Function.h>

#include <optional>
#include <string_view>
#include <vector>

namespace kiln::media {
    // CameraX's numeric order, not android.hardware.camera2's. Vendor-defined modes use
    // the device's integer value directly.
    enum class ExtensionMode { None = 0, Bokeh = 1, Hdr = 2, Night = 3, FaceRetouch = 4, Auto = 5 };

    struct CameraExtensionCapabilities {
        std::vector<ui::IntSize> previewSizes, jpegSizes, yuvSizes, jpegRSizes;
        bool strengthAvailable = false, currentModeAvailable = false;
        bool postviewAvailable = false, captureProcessProgressAvailable = false;
        bool operator==(const CameraExtensionCapabilities&) const = default;
    };

    // Stock Camera2 reports these sizes and controls for the specified camera/mode.
    // None and unsupported extensions have no extension-specific capabilities.
    std::optional<CameraExtensionCapabilities> ExtensionCapabilities(std::string_view cameraId, ExtensionMode mode);
    bool IsExtensionAvailable(std::string_view cameraId, ExtensionMode mode);

    using CameraExtensionQuery = kiln::Function<std::optional<CameraExtensionCapabilities>(std::string_view, ExtensionMode)>;
    void SetCameraExtensionQuery(CameraExtensionQuery query);
}
