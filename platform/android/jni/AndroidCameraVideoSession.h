#pragma once

#include "kiln/media/CameraHdrVideo.h"
#include "kiln/media/CameraHighSpeed.h"

namespace kiln::android {
    bool SupportsHlgDisplay();
    std::uint64_t OpenHlgPreview(const std::string& id, ui::IntSize size, const media::HdrVideoSelection* video, bool sharedInput,
                                 media::CameraHost::Callbacks callbacks);
    bool IsDirectVideoCamera(std::uint64_t handle);
    bool IsDirectVideoCameraOpen(std::uint64_t handle);
    std::uint64_t OpenHighSpeedCamera(const std::string& id, const media::HighSpeedVideoProfile& profile, bool withPreview,
                                      media::CameraHost::Callbacks callbacks);
    std::uint64_t OpenHdrVideoCamera(const std::string& id, const media::HdrVideoSelection& profile, bool withSdrPreview,
                                     media::CameraHost::Callbacks callbacks);
    std::uint64_t OpenRegularPreviewCamera(const std::string& id, ui::IntSize size, const media::CameraOutputs& outputs,
                                           ui::IntSize encoder, media::CameraHost::Callbacks callbacks);
    void CaptureRegularCameraJpeg(std::uint64_t handle, const media::CameraRequest& request, int quality, int orientation,
                                  media::CameraHost::StillCallbacks callbacks);
    bool ConfigureDirectVideoCamera(std::uint64_t handle, const media::CameraOutputs& outputs, const media::CameraRequest& request);
    bool UsesSensorRecordingClock(std::uint64_t handle);
    bool DirectVideoSensorRealtime(std::uint64_t handle);
    struct SensorVideoSource {
        std::uint64_t recording;
        bool persistent;
        kiln::Function<bool(std::int64_t, bool)> started;
        kiln::Function<bool(std::uint64_t)> released;
    };
    bool SetDirectVideoEncoder(std::uint64_t handle, ui::PlatformSurface output, ui::IntSize size = {},
                               kiln::Function<void()> failed = {}, SensorVideoSource* source = nullptr, bool processedTarget = false,
                               const std::shared_ptr<void>& inputLease = {}, int outputTransform = 0, ui::IntRect sensorCrop = {});
    // 0: rejected; 1: updated in-place; 2: waiting for a new sensor-timed source.
    int SetDirectVideoEncoderTransform(std::uint64_t handle, int outputTransform, SensorVideoSource& source);
    void UpdateDirectVideoRequest(std::uint64_t handle, const media::CameraRequest& request, std::optional<media::CameraTrigger> trigger = {});
    void CloseDirectVideoCamera(std::uint64_t handle);
}
