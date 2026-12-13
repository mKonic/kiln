#pragma once

#include "kiln/media/Camera.h"

namespace kiln::android {
    void ReadAndroidRawFormats(media::CameraInfo&);
    bool IsRawCamera(std::uint64_t);
    std::uint64_t OpenRawCamera(const std::string&, media::CameraHost::Callbacks);
    bool ConfigureRawCamera(std::uint64_t, const media::CameraOutputs&, const media::CameraRequest&);
    void UpdateRawCamera(std::uint64_t, const media::CameraRequest&, std::optional<media::CameraTrigger> = {});
    void CaptureRawCamera(std::uint64_t, const media::CameraRequest&, int quality, int orientation, media::CameraHost::RawCallbacks);
    void CloseRawCamera(std::uint64_t);
}
