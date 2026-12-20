#include "kiln/media/CameraViewPort.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kiln::media::detail {
    std::vector<ui::IntRect> CameraViewPortCrops(ui::IntRect activeArray, bool frontFacing, int rotationDegrees,
            const CameraViewPort& viewPort, std::span<const ui::IntSize> outputs) {
        struct Rect {
            double left, top, right, bottom;
            double Width() const { return right - left; }
            double Height() const { return bottom - top; }
        };
        struct Buffer {
            Rect sensor;
            ui::IntSize size;
            double scale;
        };
        Rect sensor{double(activeArray.left), double(activeArray.top), double(activeArray.right), double(activeArray.bottom)};
        if (sensor.Width() <= 0 || sensor.Height() <= 0 || viewPort.aspectRatio.width <= 0 ||
                viewPort.aspectRatio.height <= 0 || rotationDegrees % 90 != 0)
            throw std::invalid_argument("A camera viewport needs positive dimensions and a quarter-turn rotation.");
        const int rotation = (rotationDegrees % 360 + 360) % 360;
        std::vector<Buffer> mappings;
        mappings.reserve(outputs.size());
        auto common = sensor;
        for (const auto size : outputs) {
            if (size.width <= 0 || size.height <= 0) throw std::invalid_argument("A viewport output has no size.");
            const double scale = std::min(sensor.Width() / size.width, sensor.Height() / size.height);
            const double halfW = scale * size.width / 2, halfH = scale * size.height / 2;
            const double cx = (sensor.left + sensor.right) / 2, cy = (sensor.top + sensor.bottom) / 2;
            const Rect fitted{cx - halfW, cy - halfH, cx + halfW, cy + halfH};
            common = {std::max(common.left, fitted.left), std::max(common.top, fitted.top),
                std::min(common.right, fitted.right), std::min(common.bottom, fitted.bottom)};
            mappings.push_back({fitted, size, scale});
        }
        auto crop = common;
        if (viewPort.scale != ViewPortScale::Fit) {
            auto aspect = viewPort.aspectRatio;
            if (rotation % 180 != 0) std::swap(aspect.width, aspect.height);
            const double scale = std::min(common.Width() / aspect.width, common.Height() / aspect.height);
            const double w = scale * aspect.width, h = scale * aspect.height;
            const double align = viewPort.scale == ViewPortScale::FillStart ? 0 : viewPort.scale == ViewPortScale::FillEnd ? 1 : 0.5;
            crop.left += (common.Width() - w) * align;
            crop.top += (common.Height() - h) * align;
            crop.right = crop.left + w;
            crop.bottom = crop.top + h;
            const bool mirrored = frontFacing != viewPort.rightToLeft;
            const bool flipX = mirrored ? rotation == 0 || rotation == 270 : rotation == 180 || rotation == 270;
            const bool flipY = mirrored ? rotation == 180 || rotation == 270 : rotation == 90 || rotation == 180;
            if (flipX) {
                const double axis = common.left + common.right;
                const auto left = crop.left;
                crop.left = axis - crop.right;
                crop.right = axis - left;
            }
            if (flipY) {
                const double axis = common.top + common.bottom;
                const auto top = crop.top;
                crop.top = axis - crop.bottom;
                crop.bottom = axis - top;
            }
        }
        std::vector<ui::IntRect> bounds;
        bounds.reserve(mappings.size());
        for (const auto& [fitted, size, scale] : mappings) {
            auto x = [&](double v) { return std::clamp(int(std::floor((v - fitted.left) / scale + 0.5)), 0, size.width); };
            auto y = [&](double v) { return std::clamp(int(std::floor((v - fitted.top) / scale + 0.5)), 0, size.height); };
            // Keep a very thin but valid viewport nonempty after rounding to this buffer.
            const int left = std::min(x(crop.left), size.width - 1), top = std::min(y(crop.top), size.height - 1);
            bounds.push_back({left, top, std::max(left + 1, x(crop.right)), std::max(top + 1, y(crop.bottom))});
        }
        return bounds;
    }
}
