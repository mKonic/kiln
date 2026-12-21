#pragma once

#include "kiln/graphics/Image.h"
#include "kiln/ui/ExternalSurface.h"
#include <kiln/Function.h>

#include <array>
#include <cstdint>
#include <span>

namespace kiln::media {
    // Scale about the center, then offset in normalized device coordinates (positive y is up).
    // Negative scale mirrors an axis. Radius and border width are fractions of the layer's
    // shorter half-extent. Layers with the same z-order draw in camera order.
    struct CameraCompositionSettings {
        float alpha = 1;
        float offsetX = 0, offsetY = 0;
        float scaleX = 1, scaleY = 1;
        float roundedCornerRatio = 0, borderWidthRatio = 0;
        std::uint32_t borderArgb = 0xFFFFFFFF;
        int zOrder = 0;
    };

    namespace detail {
        struct CameraLayerTransform {
            int rotation = 0; // Clockwise in degrees, in the output's coordinate system.
            bool mirror = false;
            ui::IntRect sensorCrop; // Empty: full input buffer. Applied before rotation and output mirror.
            bool mirrorVertically = false;
            // Optional output raster for an effect behind a composed target, not a sensor size.
            ui::IntSize outputRaster;
            bool operator==(const CameraLayerTransform&) const = default;
        };
        // Encoder buffers with a container orientation hint do not have the display's axes.
        // Horizontal display mirroring at a quarter turn is vertical in that buffer.
        constexpr CameraLayerTransform RecordingBufferTransform(int pixelRotation, int orientationHint,
                                                               ui::IntRect crop, bool displayMirror) {
            const bool vertical = displayMirror && orientationHint % 180 != 0;
            return {pixelRotation, displayMirror && !vertical, crop, vertical};
        }
        // Rotation stays in the remainder; existing EXTERNAL and Snapshot paths can still
        // extract it modulo 360, independently of both reflection bits in the quotient.
        constexpr int PackCameraLayerOrientation(const CameraLayerTransform& t) {
            return (t.rotation % 360 + 360) % 360 + (t.mirror ? 360 : 0) + (t.mirrorVertically ? 720 : 0);
        }
        using CameraLayerTransforms = std::array<CameraLayerTransform, 2>;

        // Owned by one camera group or extension session. Attach encoder and preview separately;
        // removing an output must finish its last draw before the caller frees the window.
        class CameraCompositor {
        public:
            virtual ~CameraCompositor() = default;
            virtual ui::PlatformSurface Input(int index) const = 0;
            virtual bool SetPreview(ui::PlatformSurface surface, const CameraLayerTransforms& transforms) = 0;
            // A preview drawn into a processor, not a display, must retain the sensor timestamp.
            virtual bool SetTimestampedPreview(ui::PlatformSurface, const CameraLayerTransforms&) { return false; }
            virtual bool SetEncoder(ui::PlatformSurface surface, const CameraLayerTransforms& transforms) = 0;
            virtual bool SetComposition(std::span<const CameraCompositionSettings> settings) = 0;
            // A picture of the next frame, upright pixels of the input's size turned by the first
            // transform; none if it fails. False: not supported. The callback comes on the main thread.
            using SnapshotCallback = kiln::Function<void(gfx::ImageBitmap)>;
            virtual bool Snapshot(const CameraLayerTransforms&, SnapshotCallback) { return false; }
            // Called after both cameras close. Idempotent, even if the recorder still holds it.
            virtual void Close() = 0;
        };
    }
}
