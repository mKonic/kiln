#include "kiln/media/CameraHighSpeed.h"
#include "kiln/PlatformPart.h"

#include <algorithm>
#include <array>
#include <tuple>

namespace kiln::media {
    namespace {
        constexpr std::array highSpeedQualities{ Quality::Uhd, Quality::Fhd, Quality::Hd, Quality::Sd };

        CameraHighSpeedQuery& Query() {
            KILN_PLATFORM_PART(camera);
            static CameraHighSpeedQuery query;
            return query;
        }
        bool Valid(const HighSpeedVideoProfile& p) {
            return std::ranges::find(highSpeedQualities, p.quality) != highSpeedQualities.end() &&
                   p.size.width > 0 && p.size.height > 0 && p.profileFps > 0 && p.profileBitRate > 0 &&
                   p.framesPerSecond.minimum > 0 && p.framesPerSecond.maximum >= 120 &&
                   p.framesPerSecond.minimum <= p.framesPerSecond.maximum;
        }
        std::int64_t Area(ui::IntSize s) { return std::int64_t(s.width) * s.height; }
    }

    void SetCameraHighSpeedQuery(CameraHighSpeedQuery query) { Query() = std::move(query); }
    std::vector<HighSpeedVideoProfile> AvailableHighSpeedVideoProfiles(std::string_view cameraId) {
        std::vector<HighSpeedVideoProfile> profiles;
        if (!Query() || cameraId.empty()) return profiles;
        for (const auto& p : Query()(cameraId)) {
            if (!Valid(p)) continue;
            if (!std::ranges::any_of(profiles, [&](const auto& existing) {
                return existing.quality == p.quality && existing.size == p.size && existing.framesPerSecond == p.framesPerSecond;
            })) profiles.push_back(p);
        }
        return profiles;
    }

    std::optional<HighSpeedVideoProfile> SelectHighSpeedVideoProfile(std::span<const HighSpeedVideoProfile> profiles,
        const QualitySelector& selector, std::optional<HighSpeedFrameRate> requested, bool withPreview) {
        const auto usable = [&](const auto& p) {
            return Valid(p) && (!withPreview || p.framesPerSecond.minimum == p.framesPerSecond.maximum) &&
                   (!requested || p.framesPerSecond == *requested);
        };
        std::vector<Quality> supported;
        for (auto quality : highSpeedQualities)
            if (std::ranges::any_of(profiles, [&](const auto& p) { return p.quality == quality && usable(p); })) supported.push_back(quality);
        const auto prioritized = selector.PrioritizedQualities(supported);
        if (prioritized.empty()) return {};

        // As in the supported size solver, the video quality and size come first. Resolve
        // the preferred FPS against actual ranges for that size rather than spoofing 120 fps.
        const auto quality = prioritized.front();
        ui::IntSize size{};
        for (const auto& p : profiles)
            if (p.quality == quality && usable(p) && Area(p.size) > Area(size)) size = p.size;
        int ceiling = 0;
        for (const auto& p : profiles)
            if (p.quality == quality && p.size == size && usable(p)) ceiling = std::max(ceiling, p.framesPerSecond.maximum);
        const int target = std::min(120, ceiling);
        const auto score = [&](HighSpeedFrameRate fps) {
            const int distance = std::max({ fps.minimum - target, target - fps.maximum, 0 });
            const int width = fps.maximum - fps.minimum;
            // Same overlap length for the singleton default: prefer a narrower intersecting
            // range. For equally distant ranges on opposite sides, prefer the higher one.
            return std::tuple(distance, distance == 0 ? 0 : (fps.maximum < target ? 1 : 0), width, -fps.minimum);
        };
        const HighSpeedVideoProfile* selected = nullptr;
        for (const auto& p : profiles) {
            if (p.quality != quality || p.size != size || !usable(p)) continue;
            if (!selected || score(p.framesPerSecond) < score(selected->framesPerSecond)) selected = &p;
        }
        return selected ? std::optional(*selected) : std::nullopt;
    }
}
