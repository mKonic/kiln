#pragma once

#include "kiln/media/CameraHighSpeed.h"

namespace kiln::android {
    bool IsHighSpeedCamera(std::uint64_t handle);
    bool IsHighSpeedCameraOpen(std::uint64_t handle);
    std::uint64_t OpenHighSpeedCamera(const std::string& id, const media::HighSpeedVideoProfile& profile, bool withPreview,
                                      media::CameraHost::Callbacks callbacks);
    bool ConfigureHighSpeedCamera(std::uint64_t handle, const media::CameraOutputs& outputs, const media::CameraRequest& request);
    bool SetHighSpeedEncoder(std::uint64_t handle, ui::PlatformSurface output);
    void UpdateHighSpeedRequest(std::uint64_t handle, const media::CameraRequest& request, std::optional<media::CameraTrigger> trigger = {});
    void CloseHighSpeedCamera(std::uint64_t handle);
}
