#pragma once

#include "kiln/media/Camera.h"
#include <span>
#include <string_view>

namespace kiln::media {
    struct HighSpeedFrameRate {
        int minimum = 0, maximum = 0;
        bool operator==(const HighSpeedFrameRate&) const = default;
    };

    struct HighSpeedVideoProfile {
        Quality quality = Quality::Sd;
        ui::IntSize size;
        HighSpeedFrameRate framesPerSecond;
        int profileFps = 0, profileBitRate = 0;
        bool operator==(const HighSpeedVideoProfile&) const = default;
    };

    // Declared constrained sensor sizes/rates with a matching video recording profile.
    // A regular high frame rate is not a constrained high-speed mode.
    std::vector<HighSpeedVideoProfile> AvailableHighSpeedVideoProfiles(std::string_view cameraId);

    // Preview + encoder need identical dimensions and a fixed range. Unspecified FPS uses
    // CameraX's 120 FPS preference; an explicit range must be declared for the chosen size.
    std::optional<HighSpeedVideoProfile> SelectHighSpeedVideoProfile(std::span<const HighSpeedVideoProfile> profiles,
        const QualitySelector& selector, std::optional<HighSpeedFrameRate> requestedFps, bool withPreview);

    using CameraHighSpeedQuery = kiln::Function<std::vector<HighSpeedVideoProfile>(std::string_view cameraId)>;
    void SetCameraHighSpeedQuery(CameraHighSpeedQuery query);
}
