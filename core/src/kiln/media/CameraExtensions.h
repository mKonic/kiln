#pragma once

#include "kiln/ui/Geometry.h"
#include <kiln/Function.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace kiln::media {
    // CameraX's numeric order, not android.hardware.camera2's. Vendor-defined modes use
    // the device's integer value directly.
    enum class ExtensionMode { None = 0, Bokeh = 1, Hdr = 2, Night = 3, FaceRetouch = 4, Auto = 5 };

    struct CameraExtensionControls {
        bool zoomRatio = false, cropRegion = false;
        bool autofocus = false, afRegions = false, aeRegions = false, awbRegions = false;
        bool flash = false, torch = false, exposureCompensation = false;
        bool aeLock = false, awbLock = false;
        bool operator==(const CameraExtensionControls&) const = default;
    };

    struct CameraExtensionCapabilities {
        std::vector<ui::IntSize> previewSizes, jpegSizes, yuvSizes, jpegRSizes;
        bool strengthAvailable = false, currentModeAvailable = false;
        bool postviewAvailable = false, captureProcessProgressAvailable = false;
        CameraExtensionControls controls;
        bool operator==(const CameraExtensionCapabilities&) const = default;
    };

    // Stock Camera2 reports these sizes and controls for the specified camera/mode.
    // None and unsupported extensions have no extension-specific capabilities.
    std::optional<CameraExtensionCapabilities> ExtensionCapabilities(std::string_view cameraId, ExtensionMode mode);
    bool IsExtensionAvailable(std::string_view cameraId, ExtensionMode mode);

    struct CaptureLatencyRange {
        std::int64_t minimumMs = 0, maximumMs = 0;
        bool operator==(const CaptureLatencyRange&) const = default;
    };

    // Characteristics estimate for the extension's largest supported JPEG size, independent of an open
    // session. Empty when the mode or the platform's estimate is unavailable.
    std::optional<CaptureLatencyRange> EstimatedCaptureLatencyRange(std::string_view cameraId, ExtensionMode mode);

    using CameraExtensionQuery = kiln::Function<std::optional<CameraExtensionCapabilities>(std::string_view, ExtensionMode)>;
    using CameraExtensionLatencyQuery = kiln::Function<std::optional<CaptureLatencyRange>(std::string_view, ExtensionMode, ui::IntSize)>;
    void SetCameraExtensionQuery(CameraExtensionQuery query);
    void SetCameraExtensionLatencyQuery(CameraExtensionLatencyQuery query);
}
