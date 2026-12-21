#include "kiln/media/CameraDynamicRange.h"
#include "kiln/PlatformPart.h"

#include <algorithm>
#include <array>

namespace kiln::media {
    namespace {
        using E = DynamicRangeEncoding;
        constexpr DynamicRange sdr{ E::Sdr, 8 };
        // DynamicRangeConversions.kt's ordering, with the preferred Dolby Vision
        // OEM profile ahead of its power-optimized and reference counterparts.
        struct Mapping { std::uint64_t id; DynamicRange range; };
        constexpr std::array profiles{
            Mapping{ 0x1, sdr }, Mapping{ 0x2, { E::Hlg, 10 } },
            Mapping{ 0x4, { E::Hdr10, 10 } }, Mapping{ 0x8, { E::Hdr10Plus, 10 } },
            Mapping{ 0x40, { E::DolbyVision, 10 } }, Mapping{ 0x80, { E::DolbyVision, 10 } },
            Mapping{ 0x10, { E::DolbyVision, 10 } }, Mapping{ 0x20, { E::DolbyVision, 10 } },
            Mapping{ 0x400, { E::DolbyVision, 8 } }, Mapping{ 0x800, { E::DolbyVision, 8 } },
            Mapping{ 0x100, { E::DolbyVision, 8 } }, Mapping{ 0x200, { E::DolbyVision, 8 } },
        };

        detail::CameraDynamicRangeQuery& Query() {
            KILN_PLATFORM_PART(camera);
            static detail::CameraDynamicRangeQuery query;
            return query;
        }

        bool Matches(DynamicRange request, DynamicRange range) {
            if (request.bitDepth && request.bitDepth != range.bitDepth) return false;
            if (request.encoding == E::Unspecified) return true;
            if (request.encoding == E::HdrUnspecified) return range.encoding != E::Sdr;
            return request.encoding == range.encoding;
        }

        int Specificity(DynamicRange range) {
            if (range == DynamicRange{}) return 2;
            if (range.encoding == E::Unspecified || range.encoding == E::HdrUnspecified || !range.bitDepth) return 1;
            return 0;
        }

        const CameraDynamicRangeProfile* Find(const CameraDynamicRangeCapabilities& caps, std::uint64_t id) {
            const auto it = std::ranges::find(caps.profiles, id, &CameraDynamicRangeProfile::id);
            return it == caps.profiles.end() ? nullptr : &*it;
        }

        bool Allows(const CameraDynamicRangeProfile& a, const CameraDynamicRangeProfile& b) {
            return a.id == b.id || !a.companionMask || (a.companionMask & b.id);
        }
    }

    namespace detail {
        void SetCameraDynamicRangeQuery(CameraDynamicRangeQuery query) { Query() = std::move(query); }

        std::optional<DynamicRange> Camera2DynamicRange(std::uint64_t id) {
            const auto mapped = std::ranges::find(profiles, id, &Mapping::id);
            return mapped == profiles.end() ? std::nullopt : std::optional{ mapped->range };
        }
    }

    CameraDynamicRangeCapabilities AvailableCameraDynamicRanges(std::string_view cameraId) {
        if (!Query() || cameraId.empty()) return {};
        auto caps = Query()(cameraId);
        CameraDynamicRangeCapabilities result;
        for (const auto& mapping : profiles) {
            if (auto source = Find(caps, mapping.id)) {
                result.profiles.push_back({ mapping.range, mapping.id, source->companionMask, source->extraLatency });
                if (caps.recommendedTenBitProfile == mapping.id && mapping.range.bitDepth == 10)
                    result.recommendedTenBitProfile = mapping.id;
            }
        }
        return result;
    }

    std::optional<std::vector<CameraDynamicRangeProfile>> ResolveCameraDynamicRanges(
        const CameraDynamicRangeCapabilities& caps, std::span<const DynamicRange> requested,
        std::span<const std::uint64_t> attached, std::uint64_t allowedNewProfiles) {
        std::vector<const CameraDynamicRangeProfile*> bound;
        const auto compatible = [&](const CameraDynamicRangeProfile& candidate) {
            return std::ranges::all_of(bound, [&](const auto* other) {
                return Allows(candidate, *other) && Allows(*other, candidate);
            });
        };
        for (auto id : attached) {
            const auto* found = Find(caps, id);
            if (!found || !compatible(*found)) return std::nullopt;
            bound.push_back(found);
        }
        std::vector<CameraDynamicRangeProfile> resolved(requested.size());
        for (int specificity = 0; specificity <= 2; ++specificity) {
            for (std::size_t i = 0; i < requested.size(); ++i) {
                const auto request = requested[i];
                if (Specificity(request) != specificity) continue;
                const CameraDynamicRangeProfile* selected = nullptr;
                const auto tryProfile = [&](const CameraDynamicRangeProfile* candidate) {
                    if (!selected && candidate && (candidate->id & allowedNewProfiles) &&
                        Matches(request, candidate->range) && compatible(*candidate))
                        selected = candidate;
                };
                if (specificity != 0) {
                    // Prefer an already selected HDR profile to changing the range for another use case.
                    for (const auto* other : bound) if (other->range.encoding != E::Sdr) tryProfile(other);
                    tryProfile(Find(caps, 0x1));
                    if (request.encoding == E::HdrUnspecified && (request.bitDepth == 0 || request.bitDepth == 10)) {
                        tryProfile(Find(caps, caps.recommendedTenBitProfile));
                        tryProfile(Find(caps, 0x2)); // HLG is required on ten-bit-capable cameras.
                    }
                }
                for (const auto& mapping : profiles) tryProfile(Find(caps, mapping.id));
                if (!selected) return std::nullopt;
                bound.push_back(selected);
                resolved[i] = *selected;
            }
        }
        return resolved;
    }
}
