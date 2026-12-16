#pragma once

#include "kiln/media/Camera.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace kiln::media::detail {
    inline int AnalysisQuarterTurn(int degrees) {
        const int angle = (degrees % 360 + 360) % 360;
        return angle % 90 == 0 ? angle : -1;
    }

    inline ui::IntRect AnalysisBufferCrop(ui::IntRect crop, ui::IntSize size) {
        if (size.width <= 0 || size.height <= 0) return {};
        const ui::IntRect full{ 0, 0, size.width, size.height };
        if (crop.Empty()) return full;
        crop.left = std::clamp(crop.left, 0, size.width);
        crop.top = std::clamp(crop.top, 0, size.height);
        crop.right = std::clamp(crop.right, 0, size.width);
        crop.bottom = std::clamp(crop.bottom, 0, size.height);
        return crop.Empty() ? full : crop;
    }

    inline ui::IntRect RotateAnalysisCrop(ui::IntRect r, ui::IntSize size, int angle) {
        const auto [w, h] = size;
        switch (angle) {
            case 90: return { h - r.bottom, r.left, h - r.top, r.right };
            case 180: return { w - r.right, h - r.bottom, w - r.left, h - r.top };
            case 270: return { r.top, w - r.right, r.bottom, w - r.left };
            default: return r;
        }
    }

    // A different buffer owns the rotated planes. An invalid source leaves the original frame intact.
    inline bool RotateAnalysisPlanes(ImageFrame& frame, int angle, std::vector<std::uint8_t>& storage) {
        if (angle == 0) return true;
        const bool transpose = angle == 90 || angle == 270;
        if ((!transpose && angle != 180) || frame.width <= 0 || frame.height <= 0) return false;
        const bool rgba = frame.format == AnalysisFormat::Rgba8888;
        if (frame.planeCount != (rgba ? 1 : 3)) return false;
        const int bytes = rgba ? 4 : 1;
        const int w = frame.width, h = frame.height;
        const int cw = w / 2 + w % 2, ch = h / 2 + h % 2;
        std::uint64_t size = 0;
        for (int p = 0; p < frame.planeCount; ++p) {
            const auto& plane = frame.planes[p];
            const int pw = p == 0 ? w : cw, ph = p == 0 ? h : ch;
            if (!plane.data || plane.rowStride <= 0 || plane.pixelStride < bytes ||
                (transpose ? ph : pw) > std::numeric_limits<int>::max() / bytes) return false;
            const auto endOfRow = std::uint64_t(pw - 1) * plane.pixelStride + bytes;
            if (endOfRow > std::uint64_t(plane.rowStride) || std::uint64_t(ph - 1) * plane.rowStride + endOfRow > plane.size)
                return false;
            size += std::uint64_t(pw) * ph * bytes;
        }
        if (size > storage.max_size()) return false;
        storage.resize(std::size_t(size));
        std::size_t offset = 0;
        for (int p = 0; p < frame.planeCount; ++p) {
            const auto& plane = frame.planes[p];
            const int pw = p == 0 ? w : cw, ph = p == 0 ? h : ch;
            const int ow = transpose ? ph : pw, oh = transpose ? pw : ph;
            auto* const dest = storage.data() + offset;
            for (int y = 0; y < oh; ++y) {
                auto* out = dest + std::size_t(y) * ow * bytes;
                for (int x = 0; x < ow; ++x, out += bytes) {
                    const int sx = angle == 90 ? y : angle == 180 ? pw - 1 - x : pw - 1 - y;
                    const int sy = angle == 90 ? ph - 1 - x : angle == 180 ? ph - 1 - y : x;
                    const auto* src = plane.data + std::size_t(sy) * plane.rowStride + std::size_t(sx) * plane.pixelStride;
                    if (bytes == 1) *out = *src;
                    else std::memcpy(out, src, 4);
                }
            }
            const auto planeSize = std::size_t(ow) * oh * bytes;
            frame.planes[p] = { dest, planeSize, ow * bytes, bytes };
            offset += planeSize;
        }
        if (transpose) std::swap(frame.width, frame.height);
        return true;
    }
}
