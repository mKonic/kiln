#include "kiln/media/CameraResolution.h"

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <stdexcept>

namespace kiln::media::detail {
    namespace {
        using ui::IntSize;
        std::int64_t Area(IntSize s) { return std::int64_t(s.width) * s.height; }
        bool Positive(IntSize s) { return s.width > 0 && s.height > 0; }

        struct Ratio {
            int width, height;
            bool operator==(const Ratio&) const = default;
            float Value() const { return float(width) / float(height); }
        };
        Ratio Reduce(IntSize s) {
            const int gcd = std::gcd(s.width, s.height);
            return {s.width / gcd, s.height / gcd};
        }

        bool Matches(IntSize size, Ratio ratio) {
            if (std::int64_t(size.width) * ratio.height == std::int64_t(size.height) * ratio.width) return true;
            if (Area(size) < 640 * 480) return false;
            auto intersects = [](int dimension, int aligned, int numerator, int denominator) {
                const auto projected = std::int64_t(dimension) * numerator;
                return projected > std::int64_t(std::max(0, aligned - 16)) * denominator &&
                       projected < (std::int64_t(aligned) + 16) * denominator;
            };
            const bool alignedWidth = size.width % 16 == 0, alignedHeight = size.height % 16 == 0;
            return (alignedWidth && intersects(alignedHeight ? size.height - 16 : size.height, size.width, ratio.width, ratio.height)) ||
                   (alignedHeight && intersects(alignedWidth ? size.width - 16 : size.width, size.height, ratio.height, ratio.width));
        }

        void ApplyBound(std::vector<IntSize>& sizes, const ResolutionStrategy& strategy) {
            const auto bound = strategy.bound;
            if (!Positive(bound)) throw std::invalid_argument("Camera resolution bound must have positive dimensions.");
            const auto rule = strategy.fallback;
            if (rule == ResolutionFallback::None) {
                std::erase_if(sizes, [&](auto size) { return size != bound; });
            } else if (rule == ResolutionFallback::ClosestHigher || rule == ResolutionFallback::ClosestHigherThenLower) {
                const auto cut = std::find_if_not(sizes.rbegin(), sizes.rend(), [&](auto size) {
                    return size.width < bound.width || size.height < bound.height;
                }).base();
                std::reverse(sizes.begin(), cut);
                if (rule == ResolutionFallback::ClosestHigher) sizes.erase(cut, sizes.end());
            } else {
                const auto cut = std::find_if_not(sizes.begin(), sizes.end(), [&](auto size) {
                    return size.width > bound.width || size.height > bound.height;
                });
                std::reverse(sizes.begin(), cut);
                if (rule == ResolutionFallback::ClosestLower) sizes.erase(sizes.begin(), cut);
                else std::rotate(sizes.begin(), cut, sizes.end());
            }
        }

        struct Group {
            Ratio ratio;
            std::vector<IntSize> sizes;
        };
        struct Mapping {
            float w, h;
            float Area() const { return w * h; }
            float Overlap(Mapping other) const { return std::min(w, other.w) * std::min(h, other.h); }
            bool Covers(Mapping other) const { return w >= other.w && h >= other.h; }
        };
        Mapping CropMapping(Ratio ratio, Ratio sensor) {
            if (ratio.Value() == sensor.Value()) return {float(sensor.width), float(sensor.height)};
            if (ratio.Value() > sensor.Value()) return {float(sensor.width), float(ratio.height) * float(sensor.width) / float(ratio.width)};
            return {float(ratio.width) * float(sensor.height) / float(ratio.height), float(sensor.height)};
        }
    }

    std::vector<ui::IntSize> OrderCameraResolutions(const ResolutionSelector& selector, std::span<const ui::IntSize> normal,
            std::span<const ui::IntSize> high, ui::IntSize sensorSize, ui::IntSize maximum, int rotationDegrees) {
        std::vector<ui::IntSize> sizes(normal.begin(), normal.end());
        if (selector.preferHigherResolution) sizes.insert(sizes.end(), high.begin(), high.end());
        std::erase_if(sizes, [](auto s) { return !Positive(s); });
        std::ranges::stable_sort(sizes, std::greater{}, Area);

        const auto sensor = Positive(sensorSize) ? Reduce(sensorSize) : Ratio{4,3};
        auto preferred = selector.aspect == ResolutionAspectRatio::Ratio16By9 ? Ratio{16,9} : Ratio{4,3};
        if (sensor.width < sensor.height) std::swap(preferred.width, preferred.height);
        std::vector<Group> groups{{{4,3}, {}}, {{16,9}, {}}};
        for (auto size : sizes) {
            if (std::ranges::none_of(groups, [&](const auto& group) { return Matches(size, group.ratio); }))
                groups.push_back({Reduce(size), {}});
        }
        if (selector.aspectFallback == AspectRatioFallback::None)
            std::erase_if(groups, [&](const auto& group) { return group.ratio != preferred; });
        const auto target = CropMapping(preferred, sensor);
        std::ranges::stable_sort(groups, [&](const auto& lhs, const auto& rhs) {
            const auto l = CropMapping(lhs.ratio, sensor), r = CropMapping(rhs.ratio, sensor);
            const bool a = l.Covers(target), b = r.Covers(target);
            if (a != b) return a;
            return a ? l.Area() < r.Area() : l.Overlap(target) > r.Overlap(target);
        });

        std::vector<ui::IntSize> ordered;
        for (auto& group : groups) {
            for (auto size : sizes) {
                if (Positive(maximum) && Area(size) > Area(maximum)) continue;
                if (Matches(size, group.ratio)) group.sizes.push_back(size);
            }
            if (selector.strategy) ApplyBound(group.sizes, *selector.strategy);
            for (auto size : group.sizes)
                if (std::ranges::find(ordered, size) == ordered.end()) ordered.push_back(size);
        }
        if (!selector.filter) return ordered;
        auto filtered = selector.filter(ordered, rotationDegrees);
        for (auto size : filtered)
            if (std::ranges::find(ordered, size) == ordered.end())
                throw std::invalid_argument("Camera resolution filter must return a subset of its candidates.");
        return filtered;
    }
}
