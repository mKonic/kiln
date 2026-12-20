#pragma once

#include "kiln/media/Camera.h"

namespace kiln::media::detail {
    // Camera2 FLASH_STATE is an exposure result. These public values match CameraX ImageInfo,
    // not its internal CameraCaptureMetaData enum and not the request's flash/torch settings.
    constexpr FlashState Camera2FlashState(int value) {
        switch (value) {
            case 0: // UNAVAILABLE
            case 1: // CHARGING
                return FlashState::Unavailable;
            case 2: // READY
                return FlashState::NotFired;
            case 3: // FIRED
            case 4: // PARTIAL
                return FlashState::Fired;
            default:
                return FlashState::Unknown;
        }
    }
}
