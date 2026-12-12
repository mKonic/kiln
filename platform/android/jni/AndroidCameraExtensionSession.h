#pragma once

#include "kiln/media/Camera.h"

namespace kiln::android {
    bool IsExtensionCamera(std::uint64_t handle);
    std::uint64_t OpenExtensionCamera(const std::string& id, media::ExtensionMode mode, media::CameraHost::Callbacks callbacks);
    bool ConfigureExtensionCamera(std::uint64_t handle, const media::CameraOutputs& outputs, const media::CameraRequest& request);
    void UpdateExtensionRequest(std::uint64_t handle, const media::CameraRequest& request);
    void TriggerExtensionRequest(std::uint64_t handle, const media::CameraRequest& request, media::CameraTrigger trigger);
    void CaptureExtensionCamera(std::uint64_t handle, const media::CameraRequest& request, int quality, int orientation,
                                media::CameraHost::StillCallbacks callbacks);
    void CloseExtensionCamera(std::uint64_t handle);
    std::optional<bool> ExtensionRecordingRealtime(std::uint64_t handle, const media::detail::CameraCompositor* processor);
    bool SetExtensionStrength(std::uint64_t handle, int strength);
    media::ImageCaptureLatencyEstimate RealtimeExtensionCaptureLatency(std::uint64_t handle);
}
