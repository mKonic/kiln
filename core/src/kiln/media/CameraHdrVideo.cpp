#include "kiln/media/CameraHdrVideo.h"
#include "kiln/PlatformPart.h"

#include <algorithm>
#include <array>

namespace kiln::media {
    namespace {
        detail::HdrVideoQuery& Query() {
            KILN_PLATFORM_PART(camera);
            static detail::HdrVideoQuery query;
            return query;
        }
        using E = DynamicRangeEncoding;

        bool Valid(const HdrVideoProfile& p) {
            const auto& range = p.range;
            if (range.encoding == E::DolbyVision ? range.bitDepth != 8 && range.bitDepth != 10 : range.bitDepth != 10) return false;
            if (range.encoding != E::Hlg && range.encoding != E::Hdr10 && range.encoding != E::Hdr10Plus &&
                range.encoding != E::DolbyVision) return false;
            return p.quality >= Quality::Sd && p.quality <= Quality::Uhd && p.size.width > 0 && p.size.height > 0 &&
                !p.codecName.empty() && !p.mimeType.empty() && p.codecProfile > 0 && p.frameRate > 0 &&
                p.minimumBitRate > 0 && p.maximumBitRate >= p.minimumBitRate &&
                p.bitRate >= p.minimumBitRate && p.bitRate <= p.maximumBitRate;
        }
    }

    namespace detail {
        void SetHdrVideoQuery(HdrVideoQuery query) { Query() = std::move(query); }
    }

    std::vector<HdrVideoProfile> AvailableHdrVideoProfiles(std::string_view cameraId) {
        return AvailableHdrVideoProfiles(cameraId, HdrVideoProfileSource::CamcorderProfile);
    }

    std::vector<HdrVideoProfile> AvailableHdrVideoProfiles(std::string_view cameraId, HdrVideoProfileSource source) {
        return detail::HdrVideoProfilesAtRate(cameraId, 0, source);
    }

    std::vector<HdrVideoProfile> detail::HdrVideoProfilesAtRate(std::string_view cameraId, int frameRate, HdrVideoProfileSource source) {
        std::vector<HdrVideoProfile> result;
        if (!Query() || cameraId.empty()) return result;
        const auto camera = AvailableCameraDynamicRanges(cameraId);
        if (std::ranges::none_of(camera.profiles, [](const auto& p) { return p.range.encoding != E::Sdr; })) return result;
        for (auto& candidate : Query()(cameraId, frameRate, source)) {
            if (frameRate && candidate.frameRate != frameRate) continue;
            if (Valid(candidate) && std::ranges::find(camera.profiles, candidate.range, &CameraDynamicRangeProfile::range) != camera.profiles.end() &&
                std::ranges::find(result, candidate) == result.end()) result.push_back(std::move(candidate));
        }
        return result;
    }

    std::optional<HdrVideoSelection> SelectHdrVideoProfile(const CameraDynamicRangeCapabilities& camera,
        std::span<const HdrVideoProfile> encoders, const QualitySelector& quality, DynamicRange requested,
        std::span<const std::uint64_t> attached) {
        if (requested.encoding == E::Sdr) return std::nullopt;
        if (requested.encoding == E::Unspecified) requested.encoding = E::HdrUnspecified;
        std::uint64_t encodable = 0;
        for (const auto& profile : camera.profiles) {
            if (std::ranges::any_of(encoders, [&](const auto& e) { return Valid(e) && e.range == profile.range; }))
                encodable |= profile.id;
        }
        const auto choice = ResolveCameraDynamicRanges(camera, std::span(&requested, 1), attached, encodable);
        if (!choice) return std::nullopt;
        const auto& selected = choice->front();
        std::vector<Quality> supported;
        for (const auto& encoder : encoders) {
            if (encoder.range == selected.range && Valid(encoder) && std::ranges::find(supported, encoder.quality) == supported.end())
                supported.push_back(encoder.quality);
        }
        std::ranges::sort(supported, std::greater{});
        const auto priorities = quality.PrioritizedQualities(supported);
        if (priorities.empty()) return std::nullopt;
        for (const auto& encoder : encoders)
            if (encoder.range == selected.range && encoder.quality == priorities.front() && Valid(encoder))
                return HdrVideoSelection{ selected, encoder };
        return std::nullopt;
    }
}
