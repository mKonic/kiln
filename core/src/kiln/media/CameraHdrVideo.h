#pragma once

#include "kiln/media/Camera.h"
#include "kiln/media/CameraDynamicRange.h"

namespace kiln::media {
    struct HdrVideoProfile {
        Quality quality = Quality::Sd;
        ui::IntSize size;
        DynamicRange range;
        std::string codecName, mimeType;
        int codecProfile = 0;
        int frameRate = 0, bitRate = 0;
        int minimumBitRate = 0, maximumBitRate = 0;
        bool operator==(const HdrVideoProfile&) const = default;
    };

    // An encoder selected for a declared Camera2 HDR range and PRIVATE output size.
    // Ten-bit surface capture requires a hardware-accelerated encoder. Capabilities
    // are not a guarantee that a particular combination of outputs will configure.
    std::vector<HdrVideoProfile> AvailableHdrVideoProfiles(std::string_view cameraId);
    std::vector<HdrVideoProfile> AvailableHdrVideoProfiles(std::string_view cameraId, HdrVideoProfileSource source);

    struct HdrVideoSelection {
        CameraDynamicRangeProfile camera;
        HdrVideoProfile encoder;
    };

    // Select a matching camera/encoder pair, respecting output profiles already bound
    // to the same session. An unspecified encoding still requires HDR in this API.
    std::optional<HdrVideoSelection> SelectHdrVideoProfile(const CameraDynamicRangeCapabilities& camera,
        std::span<const HdrVideoProfile> encoders, const QualitySelector& quality, DynamicRange requested,
        std::span<const std::uint64_t> attached = {});

    namespace detail {
        // A zero rate keeps the declared profile rate. A requested rate requires a fresh
        // codec size/rate and format check, not a rewrite of an existing selection.
        std::vector<HdrVideoProfile> HdrVideoProfilesAtRate(std::string_view cameraId, int frameRate, HdrVideoProfileSource source);
        using HdrVideoQuery = kiln::Function<std::vector<HdrVideoProfile>(std::string_view, int, HdrVideoProfileSource)>;
        void SetHdrVideoQuery(HdrVideoQuery query);
    }
}
