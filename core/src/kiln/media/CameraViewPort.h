#pragma once

#include "kiln/ui/Geometry.h"
#include <span>
#include <vector>

namespace kiln::media {
    enum class ViewPortScale { FillStart, FillCenter, FillEnd, Fit };

    // A common field of view for the bound camera outputs, expressed in the upright target orientation.
    struct CameraViewPort {
        ui::IntSize aspectRatio;
        int targetRotationDegrees = 0;
        ViewPortScale scale = ViewPortScale::FillCenter;
        bool rightToLeft = false;
    };

    enum class CameraResolutionOutput { Preview, SecondaryPreview, Analysis, Jpeg, Raw, Video };

    struct CameraResolutionInfo {
        ui::IntSize size;       // original camera raster, not the encoded dimensions
        ui::IntRect crop;       // aperture in that raster, before orientation and mirror
        int rotationDegrees;   // clockwise to the use case's target orientation
        bool operator==(const CameraResolutionInfo&) const = default;
    };
    struct CameraVideoViewPortInfo {
        ui::IntSize size;       // original camera raster, not the encoded dimensions
        ui::IntRect crop;       // aperture in that raster, before orientation and mirror
        int rotationDegrees;   // clockwise to the video use case's target orientation
    };

    namespace detail {
        // Sensor-coordinate intersection of each stream, projected back into the individual buffers.
        std::vector<ui::IntRect> CameraViewPortCrops(ui::IntRect activeArray, bool frontFacing, int rotationDegrees,
            const CameraViewPort& viewPort, std::span<const ui::IntSize> outputs);
    }
}
