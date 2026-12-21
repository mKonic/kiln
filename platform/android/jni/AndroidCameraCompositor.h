#pragma once

#include "kiln/media/Camera.h"

namespace kiln::android {
    std::shared_ptr<media::detail::CameraCompositor> CreateCameraCompositor(std::span<const ui::IntSize> sizes,
                                                                          kiln::Function<void()> failed);
    std::shared_ptr<media::detail::CameraCompositor> CreateHdrPreviewCompositor(ui::IntSize size, std::uint64_t profile,
                                                                                kiln::Function<void()> failed);
    void InstallCameraOverlay();   // OverlayEffect's frames
}
