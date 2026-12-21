#include "kiln/media/ConcurrentCamera.h"
#include "kiln/PlatformPart.h"

#include <algorithm>
#include <set>
#include <tuple>
#include <utility>

namespace kiln::media {
    namespace {
        ConcurrentCameraQuery& Query() {
            KILN_PLATFORM_PART(camera);
            static ConcurrentCameraQuery query;
            return query;
        }
        kiln::Function<bool()>& Feature() {
            KILN_PLATFORM_PART(camera);
            static kiln::Function<bool()> feature;
            return feature;
        }
    }

    void SetConcurrentCameraQuery(ConcurrentCameraQuery query, kiln::Function<bool()> platformFeature) {
        Query() = std::move(query);
        Feature() = std::move(platformFeature);
    }

    bool detail::ConcurrentCameraFeatureAvailable() { return Query() && (!Feature() || Feature()()); }

    std::vector<ConcurrentCameraInfo> AvailableConcurrentCameraInfos() {
        if (!Query()) return {};
        auto declared = Query()();
        if (declared.empty()) return {};
        const auto available = Cameras();
        std::set<std::array<std::string, 2>> seen;
        std::vector<ConcurrentCameraInfo> out;
        for (auto& group : declared) {
            if (group.size() != 2 || group[0].empty() || group[1].empty() || group[0] == group[1]) continue;
            if (group[0] > group[1]) std::swap(group[0], group[1]);
            const auto a = std::ranges::find(available, group[0], &CameraInfo::id);
            const auto b = std::ranges::find(available, group[1], &CameraInfo::id);
            if (a != available.end() && b != available.end() && seen.insert({ group[0], group[1] }).second)
                out.push_back({ *a, *b });
        }
        std::ranges::sort(out, [](const ConcurrentCameraInfo& a, const ConcurrentCameraInfo& b) {
            return std::tie(a[0].id, a[1].id) < std::tie(b[0].id, b[1].id);
        });
        return out;
    }
}
