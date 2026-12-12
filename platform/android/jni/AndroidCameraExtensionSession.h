#pragma once

#include "kiln/media/Camera.h"

namespace kiln::android {
    bool IsExtensionCamera(std::uint64_t handle);
    std::uint64_t OpenExtensionCamera(const std::string& id, media::ExtensionMode mode, media::CameraHost::Callbacks callbacks);
    bool ConfigureExtensionCamera(std::uint64_t handle, const media::CameraOutputs& outputs);
    void CaptureExtensionCamera(std::uint64_t handle, int quality, int orientation,
                                kiln::Function<void(std::vector<std::uint8_t>, std::string)> done);
    void CloseExtensionCamera(std::uint64_t handle);
    bool SetExtensionStrength(std::uint64_t handle, int strength);
    media::ImageCaptureLatencyEstimate RealtimeExtensionCaptureLatency(std::uint64_t handle);
}
