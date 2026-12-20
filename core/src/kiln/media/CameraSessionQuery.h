#pragma once

#include "kiln/media/Camera.h"

#include <span>
#include <string_view>
#include <utility>

namespace kiln::media {
    enum class CameraSessionSupport { Unknown = -1, Unsupported = 0, Supported = 1 };
    enum class CameraSessionStreamKind {
        Preview, // SurfaceHolder; use EmbeddedPreview for Kiln's GPU ImageReader viewfinder.
        Encoder, Yuv, PrivateAnalysis, Jpeg, JpegUltraHdr, Raw, P010, EmbeddedPreview,
        Recorder, // VideoCapture: SurfaceTexture on affected cameras, MediaCodec otherwise.
        ProcessedPreview, // A SurfaceTexture used by a preview-only effect.
        ProcessedVideo, // Camera2 feeds a SurfaceTexture before VideoCapture (possibly shared with Preview).
    };

    struct CameraSessionStream {
        CameraSessionStreamKind kind = CameraSessionStreamKind::Preview;
        ui::IntSize size;
        std::string physicalCameraId;
        // Pass a Camera2 profile ID, not a color space. YUV, JPEG (including JPEG/R), and RAW use STANDARD.
        std::int64_t dynamicRangeProfile = 1;
        std::int64_t streamUseCase = 0;       // Camera2 DEFAULT; the stream role is optional.
    };

    struct CameraSessionParameters {
        std::optional<StabilizationMode> stabilization;
        std::optional<std::pair<int, int>> targetFps; // minimum, maximum
        bool highSpeed = false;
    };

    // Asks CameraDeviceSetup about this exact combination without opening a camera or allocating
    // surfaces. Android 15+ with a query-capable camera. It can make a blocking platform call.
    // Unknown includes platform/service unavailability and malformed descriptors; it is not a veto.
    // Supported describes the Camera2 combination, not encoder, display, or extension support.
    CameraSessionSupport QueryCameraSessionSupport(std::string_view cameraId, std::span<const CameraSessionStream> streams,
                                                   const CameraSessionParameters& parameters = {});

    namespace detail {
        using CameraSessionQuery = kiln::Function<CameraSessionSupport(std::string_view, std::span<const CameraSessionStream>,
                                                                      const CameraSessionParameters&)>;
        void SetCameraSessionQuery(CameraSessionQuery query);
    }
}
