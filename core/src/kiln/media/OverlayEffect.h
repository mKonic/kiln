#pragma once

#include "kiln/media/CameraEffect.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>

namespace kiln::ui {
    class DrawScope;
    class Owner;
}

namespace kiln::media {
    // Frame: a camera frame about to be drawn by an OverlayEffect.
    class OverlayFrame {
    public:
        ui::IntSize Size() const { return m_Stream->size; }
        std::int64_t TimestampNanos() const { return m_TimestampNs; }   // an analyzed ImageFrame's of the same moment
        // The frame, and what is drawn over it, is as the sensor sees it: turned this much clockwise
        // it is upright on a display in this rotation. A front camera's preview is mirrored after that.
        int RotationDegrees(int displayRotation = 0) const;
        bool FrontFacing() const { return m_Stream->frontFacing; }
        // From the sensor's active array to this frame, row by row; none if the camera doesn't say.
        const std::optional<std::array<float, 9>>& SensorToBufferTransform() const { return m_Stream->sensorToBuffer; }
        // Replaces the overlay, in this frame's pixels. Left alone, the last one stays: drawing again
        // costs time, so do it only for something new.
        void DrawOverlay(const kiln::Function<void(ui::DrawScope&)>& draw);

    private:
        friend class OverlayEffect;
        OverlayFrame(const SurfaceProcessor::Stream& stream, std::int64_t timestampNs, const ui::Owner& owner)
            : m_Stream(&stream), m_Owner(&owner), m_TimestampNs(timestampNs) {}
        const SurfaceProcessor::Stream* m_Stream;
        const ui::Owner* m_Owner;
        std::int64_t m_TimestampNs;
        std::optional<gfx::ImageBitmap> m_Overlay;
    };

    // OverlayEffect: draws over the camera's frames. Everything runs on the main thread. `owner` is
    // the window whose fonts and density the drawing uses (ui::LocalOwner), and has to outlive this.
    class OverlayEffect {
    public:
        enum class DrawResult { Success = 1, FrameNotFound = 2, InvalidSurface = 3, CancelledByCaller = 4 };
        // With a queue, frames wait for DrawFrame, which draws the one an analysis is for; when more
        // than `queueDepth` wait, the oldest is drawn. 0: frames are drawn as they come.
        OverlayEffect(CameraEffectTargets targets, int queueDepth, const ui::Owner& owner, kiln::Function<void(const std::string&)> onError = {});
        ~OverlayEffect();
        OverlayEffect(const OverlayEffect&) = delete;
        OverlayEffect& operator=(const OverlayEffect&) = delete;

        const std::shared_ptr<CameraEffect>& Effect() const { return m_Effect; }   // for CameraOptions::effects
        int QueueDepth() const;
        // Called before each frame is drawn; false drops the frame.
        void SetOnDraw(kiln::Function<bool(OverlayFrame&)> onDraw);
        void ClearOnDraw() { SetOnDraw({}); }
        // Draws the waiting frame with this time, and forgets the older ones.
        void DrawFrame(std::int64_t timestampNs, kiln::Function<void(DrawResult)> done = {});

    private:
        struct Processor;
        std::shared_ptr<Processor> m_Processor;
        std::shared_ptr<CameraEffect> m_Effect;
    };

    namespace detail {
        // The platform's part: keeps the frames and draws them with the overlay.
        class OverlayStream {
        public:
            virtual ~OverlayStream() = default;
            virtual ui::PlatformSurface Input() const = 0;
            virtual void SetAsks(bool asks) = 0;   // false: frames are drawn without onFrame
            // Answers onFrame's `ask`: draw the frame or drop it, with a new overlay (premultiplied) if any.
            virtual void Answer(int ask, bool draw, const std::optional<gfx::ImageBitmap>& overlay) = 0;
            virtual void DrawFrame(std::int64_t timestampNs, int call) = 0;
            virtual void Close() = 0;              // nothing is drawn after this
        };
        // `ask` 0: there is no frame for this `call` of DrawFrame. `call` 0: a frame whose turn it is. Main thread.
        using OverlayFrameCallback = kiln::Function<void(std::int64_t timestampNs, int ask, int call)>;
        using OverlayStreamFactory = kiln::Function<std::shared_ptr<OverlayStream>(const SurfaceProcessor::Stream&, int queueDepth, OverlayFrameCallback)>;
        void SetOverlayStreamFactory(OverlayStreamFactory factory);
    }
}
