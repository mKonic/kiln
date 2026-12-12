#pragma once

#include <cmath>
#include <optional>

namespace kiln::media::detail {
    // Android's OrientationEventListener converts gravity to a device angle. CameraX's
    // RotationProvider then snaps to the nearest surface rotation with a 10-degree dead band.
    inline std::optional<int> CameraAutoRotation(float x, float y, float z, std::optional<int> current) {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || (x == 0 && y == 0 && z == 0) ||
            (x * x + y * y) * 4 < z * z) return current;
        constexpr float degrees = 57.29577957855f;
        const float angle = std::atan2(y, -x) * degrees;
        const int orientation = (450 - int(std::floor(angle + .5f))) % 360;
        if (!current) {
            if (orientation < 45 || orientation >= 315) return 0;
            if (orientation < 135) return 270;
            if (orientation < 225) return 180;
            return 90;
        }
        if (orientation < 40 || orientation >= 320) return 0;
        if (orientation >= 50 && orientation < 130) return 270;
        if (orientation >= 140 && orientation < 220) return 180;
        if (orientation >= 230 && orientation < 310) return 90;
        return current;
    }
}
