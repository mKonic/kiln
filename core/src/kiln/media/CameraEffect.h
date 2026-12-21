#pragma once

#include "kiln/graphics/Image.h"
#include "kiln/media/CameraComposition.h"
#include "kiln/media/CameraDynamicRange.h"
#include "kiln/ui/ExternalSurface.h"
#include "kiln/ui/Geometry.h"
#include <kiln/Function.h>

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kiln::media {
    // What an effect changes; combine with |.
    enum class CameraEffectTargets : unsigned { None = 0, Preview = 1, VideoCapture = 2, ImageCapture = 4 };
    constexpr CameraEffectTargets operator|(CameraEffectTargets a, CameraEffectTargets b) { return CameraEffectTargets(unsigned(a) | unsigned(b)); }
    constexpr CameraEffectTargets operator&(CameraEffectTargets a, CameraEffectTargets b) { return CameraEffectTargets(unsigned(a) & unsigned(b)); }

    // ImageProcessor: changes pictures.
    class ImageProcessor {
    public:
        virtual ~ImageProcessor() = default;
        // The picture to keep instead, called on a background thread. `image` stands as the sensor saw
        // it: `rotationDegrees` clockwise makes it upright, and goes for the result too. Throwing, or
        // returning no picture, fails the capture.
        virtual gfx::ImageBitmap Process(const gfx::ImageBitmap& image, int rotationDegrees) = 0;
    };

    // SurfaceProcessor: draws the camera's frames changed, with OpenGL or Vulkan. Kiln calls it on
    // the main thread.
    class SurfaceProcessor {
    public:
        struct Stream {
            ui::IntSize size;              // input raster, also the output size unless otherwise specified
            ui::PlatformSurface output;    // draw every frame here, with the time of the one it came from
            CameraEffectTargets targets = CameraEffectTargets::None;
            int sensorOrientation = 0;     // frames come and go as the sensor sees them; Kiln turns them upright
            bool frontFacing = false;      // the preview is mirrored afterwards
            // From the sensor's active array to a frame, row by row; none if the camera doesn't say.
            std::optional<std::array<float, 9>> sensorToBuffer;
            DynamicRange dynamicRange{DynamicRangeEncoding::Sdr, 8};
            std::uint64_t cameraProfile = 1; // Camera2 profile ID, distinct from the encoder format
            // An HLG display effect writes an upright HLG buffer to a real SurfaceView. Unlike
            // camera-direct display, Camera2 will not rotate or mirror that buffer for us.
            ui::IntSize outputSize;        // empty for the ordinary same-geometry processor contract
            int outputRotationDegrees = 0; // clockwise from camera buffer to the display buffer
            bool outputMirrored = false;   // horizontal after rotation
            bool outputMirroredVertically = false; // encoder with a later quarter-turn orientation hint
            ui::IntRect outputCrop;        // sensor-oriented aperture, applied before rotation and mirror
        };
        virtual ~SurfaceProcessor() = default;
        // Opt in only for formats the processor preserves end-to-end. For HDR video the output
        // is the MediaCodec input itself: draw in the stream's transfer function and bit depth,
        // preserve the timestamps, and leave the window colorspace unset to respect its range.
        virtual bool SupportsDynamicRange(DynamicRange range) const {
            return range == DynamicRange{DynamicRangeEncoding::Sdr, 8};
        }
        // Direct HDR targets have no stock post-effect crop stage. Opt in to handling
        // outputCrop while retaining the full input size and its dynamic range.
        virtual bool SupportsOutputCrop() const { return false; }
        // The surface the camera is to draw into, of the stream's size; none refuses it. One processor
        // can have several streams at once, told apart by their output.
        virtual ui::PlatformSurface Start(const Stream& stream) = 0;
        // A direct HDR effect can update a transform without changing its Camera2 input or
        // encoder output. Return false without changing output if a live update is unsupported.
        virtual bool UpdateOutputTransform(const Stream&) { return false; }
        // The camera is done with it: stop drawing to the output before returning.
        virtual void Stop(const Stream& stream) = 0;
    };

    // Optional single-input implementation for grouped HLG Preview | VideoCapture. A session
    // owns the input, even with no outputs, and keeps consuming frames until it is destroyed.
    class SharedSurfaceProcessor : public SurfaceProcessor {
    public:
        class Session {
        public:
            virtual ~Session() = default; // called only after the last Camera2 owner releases the input
            virtual ui::PlatformSurface Input() const = 0;
            // Each target gets its own size and transform. Returning false refuses only that
            // output. Preserve stream timestamps; never send either output back into the input.
            virtual bool AddOutput(const Stream& output) = 0;
            // For a cropped output, update its transform without replacing its surface. A
            // refusal leaves the prior transform in use (for example, during live mirroring).
            virtual bool UpdateOutputTransform(const Stream&) { return false; }
            // Finish the last draw before returning. Safe even if AddOutput failed or threw.
            virtual void RemoveOutput(CameraEffectTargets target) noexcept = 0;
        };
        // `input` describes the sensor stream and has no output surface. Null refuses the session.
        virtual std::unique_ptr<Session> OpenShared(const Stream& input) = 0;
    };

    // CameraEffect: one of the processors, and what it applies to. An ImageProcessor takes pictures
    // only. A SurfaceProcessor takes the preview, recordings or both, and pictures together with the
    // preview: they are then taken from its stream, at that size.
    struct CameraEffect {
        CameraEffectTargets targets = CameraEffectTargets::None;
        std::shared_ptr<SurfaceProcessor> surfaceProcessor;
        std::shared_ptr<ImageProcessor> imageProcessor;
        kiln::Function<void(const std::string& message)> onError;   // main thread
        // Declares the Camera2 consumer returned by Start(), for descriptor-only queries.
        // Leave false if the consumer is not a SurfaceTexture or is not known before opening.
        bool inputIsSurfaceTexture = false;
        bool Has(CameraEffectTargets target) const { return (targets & target) != CameraEffectTargets::None; }
    };

    namespace detail {
        struct DirectHlgDisplay {
            ui::PlatformSurface input;
            std::shared_ptr<void> lease;
        };
        DirectHlgDisplay StartHlgDisplayEffect(std::shared_ptr<CameraEffect> effect, SurfaceProcessor::Stream stream,
                                              std::shared_ptr<void> outputOwner, std::shared_ptr<void> retirement);
        class SharedHlgEffect : public CameraCompositor {
        public:
            virtual bool SetDisplay(ui::PlatformSurface surface, ui::IntSize size, int rotation, bool mirrored,
                                    std::shared_ptr<void> owner, ui::IntRect crop = {}) = 0;
        };
        std::shared_ptr<SharedHlgEffect> StartSharedHlgEffect(std::shared_ptr<CameraEffect> effect, SurfaceProcessor::Stream input,
                                                            std::shared_ptr<void> retirement);
        // UseCaseGroup.Builder.checkEffectTargets and the CameraEffect constructors; null: fine.
        const char* CameraEffectsProblem(const std::vector<std::shared_ptr<CameraEffect>>& effects);

        // A compositor whose input is the effect's, drawing into `inner`'s. Null if the processor refuses.
        std::shared_ptr<CameraCompositor> ApplySurfaceEffect(std::shared_ptr<CameraCompositor> inner, std::shared_ptr<CameraEffect> effect,
                                                             SurfaceProcessor::Stream stream, std::shared_ptr<void> retirement = {});

        // Connect a custom processor directly to a ten-bit encoder without a second RGB copy.
        std::shared_ptr<CameraCompositor> DirectVideoEffect(std::shared_ptr<CameraEffect> effect, SurfaceProcessor::Stream stream,
                                                            std::shared_ptr<void> retirement);

        // Route the already composed preview and video through separate processors. The geometry
        // passed to the factory is upright for each output; no one sensor owns the result.
        using OutputEffectStage = kiln::Function<std::shared_ptr<CameraCompositor>(ui::IntSize, const std::shared_ptr<CameraEffect>&)>;
        std::shared_ptr<CameraCompositor> ApplyCameraOutputEffects(std::shared_ptr<CameraCompositor> inner,
            std::array<ui::IntSize, 2> sizes, std::array<std::shared_ptr<CameraEffect>, 2> effects, OutputEffectStage makeStage);

        // BitmapEffect: the picture decoded, processed and encoded again with its EXIF data. Throws
        // if any of it fails.
        std::vector<std::uint8_t> ProcessJpeg(std::span<const std::uint8_t> jpeg, ImageProcessor& processor, int rotationDegrees,
                                              const kiln::Function<std::vector<std::uint8_t>(const gfx::ImageBitmap&)>& encode);
    }
}
