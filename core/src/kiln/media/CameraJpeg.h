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

    // Compose optional display-space flips onto the original EXIF orientation (or the
    // packet rotation when the HAL did not supply it). The return value is a TIFF tag (1–8).
    std::optional<int> CameraSavedJpegOrientation(std::span<const std::uint8_t>, ui::IntSize sensorSize,
        int requestedRotation, bool horizontal, bool vertical);

    // Region in the original sensor geometry. Keeps the original JPEG orientation and exposure
    // metadata, but updates dimensions and discards a stale EXIF thumbnail.
    std::vector<std::uint8_t> CropCameraJpeg(std::span<const std::uint8_t>, ui::IntRect crop, ui::IntSize sensorSize,
        int rotationDegrees, const kiln::Function<std::vector<std::uint8_t>(const gfx::ImageBitmap&)>& encode);

    std::vector<std::uint8_t> FinishCroppedCameraJpeg(std::span<const std::uint8_t> source,
        std::vector<std::uint8_t> encoded, ui::IntSize size, bool retainsGainMap);
    std::vector<std::uint8_t> ReplaceCameraJpegExif(std::vector<std::uint8_t> originalRaster,
        std::span<const std::uint8_t> rewrittenExifCopy, bool retainsGainMap);
}
