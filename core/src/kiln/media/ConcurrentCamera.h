#pragma once

#include "kiln/media/Camera.h"

namespace kiln::media {
    using ConcurrentCameraInfo = std::array<CameraInfo, 2>;

    // The current pairs which Android declares that it can configure together. A pair does
    // not guarantee every preview/still/video size combination is supported.
    std::vector<ConcurrentCameraInfo> AvailableConcurrentCameraInfos();

    struct ConcurrentCameraConfig {
        std::string cameraId;
        CameraOptions options;
    };

    // Two independently configured cameras with a common device-open barrier and lifetime.
    // A device failure can reopen the pair after both old sessions retire. A configuration
    // error closes both cameras and appears in their StateFlows.
    class ConcurrentCamera {
    public:
        static std::unique_ptr<ConcurrentCamera> Open(std::array<ConcurrentCameraConfig, 2> configs,
                                                      CameraError* error = nullptr);
        ~ConcurrentCamera();
        Camera& At(std::size_t index) const { return *m_Cameras.at(index); }
    private:
        ConcurrentCamera() = default;
        std::array<std::unique_ptr<Camera>, 2> m_Cameras;
    };

    struct ConcurrentCompositionOptions {
        VideoCaptureOptions videoCapture;
        std::array<CameraCompositionSettings, 2> layers;
        bool autoRotationEnabled = false;
        // Effects on the upright composited streams, with a separate processor input for each target.
        std::vector<std::shared_ptr<CameraEffect>> effects;
        std::optional<CameraViewPort> viewPort;
    };

    // A declared pair feeding one composited preview and one recording, not two independent
    // recordings. A recoverable device failure reopens both inputs, but ends the current recording.
    class ConcurrentCameraComposition {
    public:
        static std::unique_ptr<ConcurrentCameraComposition> Open(std::array<std::string, 2> cameraIds,
                                                                  ConcurrentCompositionOptions options = {}, CameraError* error = nullptr);
        ~ConcurrentCameraComposition();
        const CameraState& State() const;
        rt::MutableStateFlow<CameraState>& StateFlow();
        ui::IntSize PreviewSize(int displayRotation = 0) const;
        bool SetPreviewSurface(ui::PlatformSurface surface, int displayRotation = 0);
        bool SetCompositionSettings(const std::array<CameraCompositionSettings, 2>& settings);
        Recording StartRecording(RecordingDestination output, RecordingStartOptions options,
                                 kiln::Function<void(const VideoRecordEvent&)> listener);
        // For content that may outlive this: empty once it is closed. Its address is not used again while it is held.
        std::weak_ptr<ConcurrentCameraComposition*> Weak() const { return m_Self; }
    private:
        ConcurrentCameraComposition() = default;
        std::shared_ptr<ConcurrentCameraComposition*> m_Self = std::make_shared<ConcurrentCameraComposition*>(this);
        std::shared_ptr<detail::CameraCompositor> m_Compositor;
        std::unique_ptr<ConcurrentCamera> m_Pair;
    };

    using ConcurrentCameraQuery = kiln::Function<std::vector<std::vector<std::string>>()>;
    void SetConcurrentCameraQuery(ConcurrentCameraQuery query, kiln::Function<bool()> platformFeature = {});
    namespace detail { bool ConcurrentCameraFeatureAvailable(); }
}
