#pragma once

#include "kiln/Function.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace kiln::media {
    enum class DynamicRangeEncoding { Unspecified, Sdr, HdrUnspecified, Hlg, Hdr10, Hdr10Plus, DolbyVision };

    struct DynamicRange {
        DynamicRangeEncoding encoding = DynamicRangeEncoding::Unspecified;
        int bitDepth = 0; // zero means unspecified
        bool operator==(const DynamicRange&) const = default;
    };

    struct CameraDynamicRangeProfile {
        DynamicRange range;
        std::uint64_t id = 0; // the platform's single-bit Camera2 profile ID
        std::uint64_t companionMask = 0; // zero means unconstrained
        bool extraLatency = false;
        bool operator==(const CameraDynamicRangeProfile&) const = default;
    };

    struct CameraDynamicRangeCapabilities {
        std::vector<CameraDynamicRangeProfile> profiles;
        std::uint64_t recommendedTenBitProfile = 0;
    };

    // Camera output profiles, not guarantees of encoder or display support.
    CameraDynamicRangeCapabilities AvailableCameraDynamicRanges(std::string_view cameraId);

    // The result follows the input order. Within each specificity class, requests
    // are considered in input order (highest priority first). Attached IDs stay fixed.
    // A codec or display may restrict the profiles available to newly requested outputs.
    std::optional<std::vector<CameraDynamicRangeProfile>> ResolveCameraDynamicRanges(
        const CameraDynamicRangeCapabilities&, std::span<const DynamicRange> requested,
        std::span<const std::uint64_t> attached = {}, std::uint64_t allowedNewProfiles = UINT64_MAX);

    namespace detail {
        using CameraDynamicRangeQuery = kiln::Function<CameraDynamicRangeCapabilities(std::string_view)>;
        void SetCameraDynamicRangeQuery(CameraDynamicRangeQuery query);
        // CameraX's mapping of Camera2 profile bits; unknown IDs have no range.
        std::optional<DynamicRange> Camera2DynamicRange(std::uint64_t id);
    }
}
