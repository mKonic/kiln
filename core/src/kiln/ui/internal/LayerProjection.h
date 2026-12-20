#pragma once

#include "kiln/graphics/Path.h"
#include "kiln/ui/Geometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

namespace kiln::ui::detail {
    // DrawScope keeps its offscreen images in flat framebuffer coordinates, even for a 3D
    // layer. Each open projective layer has a map from those pixels to its parent's target.
    using LayerProjection = std::array<double, 9>;
    inline constexpr LayerProjection IdentityProjection{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };

    inline LayerProjection MultiplyProjection(const LayerProjection& a, const LayerProjection& b) {
        LayerProjection out{};
        for (int i = 0; i < 9; ++i) {
            const int r = i / 3 * 3, c = i % 3;
            out[i] = a[r] * b[c] + a[r + 1] * b[c + 3] + a[r + 2] * b[c + 6];
        }
        return out;
    }

    inline std::optional<LayerProjection> InvertProjection(const LayerProjection& a) {
        LayerProjection out{
            a[4] * a[8] - a[5] * a[7], a[2] * a[7] - a[1] * a[8], a[1] * a[5] - a[2] * a[4],
            a[5] * a[6] - a[3] * a[8], a[0] * a[8] - a[2] * a[6], a[2] * a[3] - a[0] * a[5],
            a[3] * a[7] - a[4] * a[6], a[1] * a[6] - a[0] * a[7], a[0] * a[4] - a[1] * a[3],
        };
        const double det = a[0] * out[0] + a[1] * out[3] + a[2] * out[6];
        if (!std::isfinite(det) || std::abs(det) < 1e-12) return std::nullopt;
        for (double& v : out) v /= det;
        return out;
    }

    inline std::optional<LayerProjection> DeviceProjection(const gfx::Matrix& parent, const std::array<float, 9>& local) {
        const LayerProjection p{ parent.a, parent.c, parent.e, parent.b, parent.d, parent.f, 0, 0, 1 };
        const auto inv = InvertProjection(p);
        if (!inv || !std::ranges::all_of(local, [](float v) { return std::isfinite(v); })) return std::nullopt;
        LayerProjection h;
        std::ranges::copy(local, h.begin());
        return MultiplyProjection(p, MultiplyProjection(h, *inv));
    }

    inline double ProjectionDepth(const LayerProjection& m, Offset p) {
        return m[6] * p.x + m[7] * p.y + m[8];
    }

    inline std::optional<Offset> ProjectPoint(const LayerProjection& m, Offset p) {
        const double w = ProjectionDepth(m, p);
        if (!std::isfinite(w) || w <= 1e-7) return std::nullopt;
        const float x = float((m[0] * p.x + m[1] * p.y + m[2]) / w);
        const float y = float((m[3] * p.x + m[4] * p.y + m[5]) / w);
        if (!std::isfinite(x) || !std::isfinite(y)) return std::nullopt;
        return Offset{ x, y };
    }

    inline std::optional<Rect> ProjectRect(const LayerProjection& m, Rect r) {
        const auto tl = ProjectPoint(m, { r.left, r.top });
        const auto tr = ProjectPoint(m, { r.right, r.top });
        const auto bl = ProjectPoint(m, { r.left, r.bottom });
        const auto br = ProjectPoint(m, { r.right, r.bottom });
        // A footprint crossing the camera plane is not bounded by its four corners.
        if (!tl || !tr || !bl || !br) return std::nullopt;
        return Rect{ std::min({ tl->x, tr->x, bl->x, br->x }), std::min({ tl->y, tr->y, bl->y, br->y }),
                     std::max({ tl->x, tr->x, bl->x, br->x }), std::max({ tl->y, tr->y, bl->y, br->y }) };
    }

    // Plane of visible source pixels before a projective layer is composited. Clip in
    // homogeneous coordinates: inverting the parent rectangle itself isn't bounded
    // if it straddles the projected horizon.
    inline std::vector<Offset> VisibleFlatPolygon(const LayerProjection& map, Rect source, Rect destination) {
        if (source.Empty() || destination.Empty() || !source.IsFinite() || !destination.IsFinite()) return {};
        struct Point { double x, y; };
        using Plane = std::array<double, 3>;
        auto side = [&](int row, double boundary, double sign) {
            return Plane{ sign * (map[row] - boundary * map[6]), sign * (map[row+1] - boundary * map[7]),
                          sign * (map[row+2] - boundary * map[8]) };
        };
        const std::array planes{ Plane{map[6], map[7], map[8] - 1e-6}, side(0, destination.left, 1),
            side(0, destination.right, -1), side(3, destination.top, 1), side(3, destination.bottom, -1) };
        std::vector<Point> polygon{{source.left, source.top}, {source.right, source.top},
            {source.right, source.bottom}, {source.left, source.bottom}};
        std::vector<Point> clipped;
        clipped.reserve(9);
        for (const Plane& plane : planes) {
            if (polygon.empty()) break;
            const auto distance = [&](Point p) { return plane[0] * p.x + plane[1] * p.y + plane[2]; };
            Point previous = polygon.back();
            double before = distance(previous);
            for (const Point point : polygon) {
                const double now = distance(point);
                if ((now < 0) != (before < 0)) {
                    const double t = before / (before - now);
                    clipped.push_back({ std::lerp(previous.x, point.x, t), std::lerp(previous.y, point.y, t) });
                }
                if (now >= 0) clipped.push_back(point);
                previous = point;
                before = now;
            }
            polygon.swap(clipped);
            clipped.clear();
        }
        std::vector<Offset> result;
        result.reserve(polygon.size());
        for (auto p : polygon) result.push_back({ float(p.x), float(p.y) });
        return result;
    }

    inline Rect FlatPolygonBounds(std::span<const Offset> polygon) {
        if (polygon.empty()) return {};
        Rect r{ polygon[0].x, polygon[0].y, polygon[0].x, polygon[0].y };
        for (Offset p : polygon)
            r = { std::min(r.left,p.x), std::min(r.top,p.y), std::max(r.right,p.x), std::max(r.bottom,p.y) };
        return r;
    }
}
