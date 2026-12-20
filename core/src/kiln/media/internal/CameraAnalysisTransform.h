#pragma once

#include "kiln/media/Camera.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <string_view>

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

    // CameraUseCaseAdapter uses the inverse of a centered fit of the buffer into the active array.
    // With rotated output, ImageAnalysisAbstractAnalyzer uses setConcat(original, processor).
    inline std::optional<std::array<float, 9>> AnalysisSensorToBuffer(ui::IntRect sensor, ui::IntSize size, int angle) {
        if (sensor.Empty() || size.width <= 0 || size.height <= 0) return std::nullopt;
        const float w = float(size.width), h = float(size.height);
        const float sw = float(sensor.Width()), sh = float(sensor.Height());
        const float s = std::max(w / sw, h / sh);
        const float x = (w - s * sw) / 2 - s * float(sensor.left);
        const float y = (h - s * sh) / 2 - s * float(sensor.top);
        switch (angle) {
            case 90: return std::array<float, 9>{ 0, -s, s * h + x, s, 0, y, 0, 0, 1 };
            case 180: return std::array<float, 9>{ -s, 0, s * w + x, 0, -s, s * h + y, 0, 0, 1 };
            case 270: return std::array<float, 9>{ 0, s, x, -s, 0, s * w + y, 0, 0, 1 };
            default: return std::array<float, 9>{ s, 0, x, 0, s, y, 0, 0, 1 };
        }
    }

    inline std::array<float, 9> InvertAnalysisTransform(const std::array<float, 9>& a) {
        const float det = a[0] * a[4] - a[1] * a[3]; // Nonzero for the validated active array and buffer.
        return { a[4] / det, -a[1] / det, (a[1] * a[5] - a[4] * a[2]) / det,
            -a[3] / det, a[0] / det, (a[3] * a[2] - a[0] * a[5]) / det, 0, 0, 1 };
    }

    inline std::optional<std::array<float, 9>> AnalysisSensorToView(ui::IntRect sensor, ui::IntSize buffer,
                                                                     ui::IntSize element, int rotation, bool mirror, ui::IntRect crop = {}) {
        auto a = AnalysisSensorToBuffer(sensor, buffer, 0);
        if (!a || element.width <= 0 || element.height <= 0 || AnalysisQuarterTurn(rotation) < 0) return {};
        auto b = CroppedPreviewTransform(rotation, mirror, element, buffer, crop);
        const float sx = float(element.width) / float(buffer.width), sy = float(element.height) / float(buffer.height);
        // CameraPreview draws the full buffer stretched into the element, then transforms it.
        const float bx = b[0] * sx, by = b[1] * sy, dx = b[3] * sx, dy = b[4] * sy;
        return std::array<float, 9>{ bx * (*a)[0], by * (*a)[4], bx * (*a)[2] + by * (*a)[5] + b[2],
            dx * (*a)[0], dy * (*a)[4], dx * (*a)[2] + dy * (*a)[5] + b[5], 0, 0, 1 };
    }

    inline bool CoversAnalysisPlane(const ImagePlane& plane, int w, int h, int bytes) {
        if (!plane.data || w <= 0 || h <= 0 || plane.rowStride <= 0 || plane.pixelStride < bytes) return false;
        const auto endOfRow = std::uint64_t(w - 1) * plane.pixelStride + bytes;
        return endOfRow <= std::uint64_t(plane.rowStride) && std::uint64_t(h - 1) * plane.rowStride + endOfRow <= plane.size;
    }

    inline bool NeedsAnalysisPixelShift(std::string_view manufacturer, std::string_view brand, std::string_view model) {
        auto equal = [](std::string_view a, std::string_view b) {
            const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c; };
            return std::ranges::equal(a, b, [&](char x, char y) { return lower(x) == lower(y); });
        };
        auto vendor = [&](std::string_view candidate) { return equal(manufacturer, candidate) || equal(brand, candidate); };
        return (vendor("Motorola") && equal(model, "MotoG3")) ||
            (vendor("Samsung") && (equal(model, "SM-G532F") || equal(model, "SM-J700F") ||
                                   equal(model, "SM-A920F") || equal(model, "SM-J415F"))) ||
            (vendor("Xiaomi") && equal(model, "Mi A1"));
    }

    inline bool ShiftAnalysisPlanes(ImageFrame& frame, std::vector<std::uint8_t>& storage) {
        if (frame.format != AnalysisFormat::Yuv420 || frame.planeCount != 3 || frame.width <= 0 || frame.height <= 0) return false;
        const int w = frame.width, h = frame.height, cw = w / 2 + w % 2, ch = h / 2 + h % 2;
        const auto capacity = std::uint64_t(w) * h + 2 * std::uint64_t(cw) * ch;
        if (capacity > storage.max_size()) return false;
        for (int p = 0; p < 3; ++p)
            if (!CoversAnalysisPlane(frame.planes[p], p ? cw : w, p ? ch : h, 1)) return false;
        storage.resize(std::size_t(capacity));
        std::size_t offset = 0;
        for (int p = 0; p < 3; ++p) {
            const auto input = frame.planes[p];
            const int pw = p ? cw : w, ph = p ? ch : h;
            auto* output = storage.data() + offset;
            for (int row = 0; row < ph; ++row) {
                auto* dest = output + std::size_t(row) * pw;
                const auto start = std::size_t(row) * input.rowStride;
                for (int col = 0; col + 1 < pw; ++col)
                    dest[col] = input.data[start + std::size_t(col + 1) * input.pixelStride];
                // CameraX repairs the right edge from the end of the stride. A truncated final
                // row need not expose padding. In that case keep the last available sample.
                const auto last = start + std::max((pw - 1) * input.pixelStride, input.rowStride - input.pixelStride);
                dest[pw - 1] = input.data[last < input.size ? last : start + std::size_t(pw - 1) * input.pixelStride];
            }
            const auto bytes = std::size_t(pw) * ph;
            frame.planes[p] = { output, bytes, pw, 1 };
            offset += bytes;
        }
        return true;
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
            if (!CoversAnalysisPlane(plane, pw, ph, bytes) || (transpose ? ph : pw) > std::numeric_limits<int>::max() / bytes)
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

    inline bool ConvertAnalysisToNv21(ImageFrame& frame, std::vector<std::uint8_t>& storage) {
        if (frame.format != AnalysisFormat::Yuv420 || frame.planeCount != 3 || frame.width <= 0 || frame.height <= 0) return false;
        const int w = frame.width, h = frame.height;
        const int cw = w / 2 + w % 2, ch = h / 2 + h % 2;
        if (cw > std::numeric_limits<int>::max() / 2) return false;
        const int uvStride = cw * 2;
        const auto& y = frame.planes[0];
        const auto& u = frame.planes[1];
        const auto& v = frame.planes[2];
        if (!CoversAnalysisPlane(y, w, h, 1) || !CoversAnalysisPlane(u, cw, ch, 1) ||
            !CoversAnalysisPlane(v, cw, ch, 1)) return false;
        // Existing NV21 may use padded rows. Borrow it only if V exposes the entire VU row.
        if (y.pixelStride == 1 && u.pixelStride == 2 && v.pixelStride == 2 && v.rowStride == u.rowStride &&
            v.rowStride >= uvStride && std::uintptr_t(u.data) - std::uintptr_t(v.data) == 1 &&
            std::uint64_t(ch - 1) * v.rowStride + uvStride <= v.size) {
            frame.format = AnalysisFormat::Nv21;
            return true;
        }
        const auto ySize = std::uint64_t(w) * h, uvSize = std::uint64_t(uvStride) * ch;
        if (ySize + uvSize > storage.max_size()) return false;
        storage.resize(std::size_t(ySize + uvSize));
        auto* luma = storage.data();
        auto* chroma = luma + ySize;
        for (int row = 0; row < h; ++row) {
            const auto* input = y.data + std::size_t(row) * y.rowStride;
            auto* output = luma + std::size_t(row) * w;
            if (y.pixelStride == 1) std::memcpy(output, input, std::size_t(w));
            else for (int col = 0; col < w; ++col) output[col] = input[std::size_t(col) * y.pixelStride];
        }
        for (int row = 0; row < ch; ++row) {
            const auto* uRow = u.data + std::size_t(row) * u.rowStride;
            const auto* vRow = v.data + std::size_t(row) * v.rowStride;
            auto* output = chroma + std::size_t(row) * uvStride;
            for (int col = 0; col < cw; ++col) {
                output[2 * col] = vRow[std::size_t(col) * v.pixelStride];
                output[2 * col + 1] = uRow[std::size_t(col) * u.pixelStride];
            }
        }
        frame.planes[0] = { luma, std::size_t(ySize), w, 1 };
        frame.planes[1] = { chroma + 1, std::size_t(uvSize - 1), uvStride, 2 };
        frame.planes[2] = { chroma, std::size_t(uvSize), uvStride, 2 };
        frame.format = AnalysisFormat::Nv21;
        return true;
    }
}
