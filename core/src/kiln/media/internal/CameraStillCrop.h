#pragma once

#include "kiln/media/internal/CameraAnalysisTransform.h"

namespace kiln::media::detail {
    // CameraX ImageUtil.computeCropRectFromAspectRatio: round the constrained dimension,
    // then truncate the centered leading margin. No stream-resolution changes.
    inline ui::IntRect CenteredStillCrop(ui::IntSize resolution, ui::IntSize aspect) {
        if (resolution.width <= 0 || resolution.height <= 0 || aspect.width <= 0 || aspect.height <= 0) return {};
        const auto w = resolution.width, h = resolution.height;
        const auto a = std::int64_t(aspect.width), b = std::int64_t(aspect.height);
        const auto round = [](std::int64_t numerator, std::int64_t denominator) {
            return std::max(1, int((numerator + denominator / 2) / denominator));
        };
        if (a * h > b * w) {
            const int height = round(b * w, a), top = (h - height) / 2;
            return { 0, top, w, top + height };
        }
        const int width = round(a * h, b), left = (w - width) / 2;
        return { left, 0, left + width, h };
    }

    inline ui::IntSize RotateStillCropAspect(ui::IntSize aspect, int turn) {
        const auto degrees = AnalysisQuarterTurn(turn);
        if (degrees < 0) return {};
        return degrees % 180 == 0 ? aspect : ui::IntSize{ aspect.height, aspect.width };
    }
}
