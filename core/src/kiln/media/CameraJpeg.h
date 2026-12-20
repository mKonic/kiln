#pragma once

#include "kiln/graphics/Image.h"
#include "kiln/ui/Geometry.h"
#include <kiln/Function.h>

#include <optional>
#include <span>
#include <vector>

namespace kiln::media::detail {
    std::optional<ui::IntSize> CameraJpegRasterSize(std::span<const std::uint8_t>);
    struct CameraJpegViewPort {
        ui::IntRect crop;
        int rotationDegrees;
    };
    // Camera2 may rotate pixels instead of setting an orientation tag. This crop is in the
    // actual JPEG raster rather than the pre-rotation Camera2 Surface dimensions.
    std::optional<CameraJpegViewPort> MapCameraJpegViewPort(std::span<const std::uint8_t>, ui::IntRect crop,
        ui::IntSize sensorSize, int requestedRotation);

    // Region in the original sensor geometry. Keeps the original JPEG orientation and exposure
    // metadata, but updates dimensions and discards a stale EXIF thumbnail.
    std::vector<std::uint8_t> CropCameraJpeg(std::span<const std::uint8_t>, ui::IntRect crop, ui::IntSize sensorSize,
        int rotationDegrees, const kiln::Function<std::vector<std::uint8_t>(const gfx::ImageBitmap&)>& encode);

    std::vector<std::uint8_t> FinishCroppedCameraJpeg(std::span<const std::uint8_t> source,
        std::vector<std::uint8_t> encoded, ui::IntSize size, bool retainsGainMap);
}
