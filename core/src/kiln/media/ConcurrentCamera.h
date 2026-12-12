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
    // A configuration or device failure closes both cameras and appears in their StateFlows.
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

    using ConcurrentCameraQuery = kiln::Function<std::vector<std::vector<std::string>>()>;
    void SetConcurrentCameraQuery(ConcurrentCameraQuery query, kiln::Function<bool()> platformFeature = {});
    namespace detail { bool ConcurrentCameraFeatureAvailable(); }
}
