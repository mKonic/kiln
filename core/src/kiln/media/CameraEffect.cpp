#include "kiln/media/CameraEffect.h"

#include "kiln/media/CameraComposition.h"

#include <algorithm>
#include <stdexcept>

namespace kiln::media::detail {
    namespace {
        struct EffectCompositor final : CameraCompositor {
            std::shared_ptr<CameraCompositor> inner;
            std::shared_ptr<CameraEffect> effect;
            SurfaceProcessor::Stream stream;
            ui::PlatformSurface input;

            ~EffectCompositor() override { Close(); }
            ui::PlatformSurface Input(int) const override { return input; }
            bool SetPreview(ui::PlatformSurface s, const CameraLayerTransforms& t) override { return inner->SetPreview(s, t); }
            bool SetEncoder(ui::PlatformSurface s, const CameraLayerTransforms& t) override { return inner->SetEncoder(s, t); }
            bool SetComposition(std::span<const CameraCompositionSettings> s) override { return inner->SetComposition(s); }
            bool Snapshot(const CameraLayerTransforms& t, SnapshotCallback done) override { return inner->Snapshot(t, std::move(done)); }
            void Close() override {
                if (std::exchange(input, {}).nativeWindow) effect->surfaceProcessor->Stop(stream);
                inner->Close();
            }
        };

        // Where the JPEG's metadata segments end (the first that is neither APPn nor a comment), and
        // the EXIF ones among them.
        struct Metadata {
            std::vector<std::uint8_t> exif;
            std::vector<std::uint8_t> picture;   // the JPEG without them
        };
        Metadata SplitExif(std::span<const std::uint8_t> jpeg) {
            if (jpeg.size() < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) throw std::runtime_error("The picture is not a JPEG.");
            constexpr std::uint8_t kExif[]{ 'E', 'x', 'i', 'f', 0, 0 };
            Metadata out;
            out.picture.assign(jpeg.begin(), jpeg.begin() + 2);
            std::size_t at = 2;
            while (at + 4 <= jpeg.size() && jpeg[at] == 0xFF && ((jpeg[at + 1] & 0xF0) == 0xE0 || jpeg[at + 1] == 0xFE)) {
                const std::size_t end = at + 2 + (std::size_t(jpeg[at + 2]) << 8 | jpeg[at + 3]);
                if (end > jpeg.size() || end < at + 4) break;
                const auto segment = jpeg.subspan(at, end - at);
                const bool exif = segment[1] == 0xE1 && segment.size() >= 10 && std::equal(std::begin(kExif), std::end(kExif), segment.begin() + 4);
                auto& into = exif ? out.exif : out.picture;
                into.insert(into.end(), segment.begin(), segment.end());
                at = end;
            }
            out.picture.insert(out.picture.end(), jpeg.begin() + std::ptrdiff_t(at), jpeg.end());
            return out;
        }
    }

    const char* CameraEffectsProblem(const std::vector<std::shared_ptr<CameraEffect>>& effects) {
        auto taken = CameraEffectTargets::None;
        for (const auto& effect : effects) {
            using enum CameraEffectTargets;
            if (!effect || !effect->surfaceProcessor == !effect->imageProcessor) return "An effect needs either a surface or an image processor.";
            const auto t = effect->targets;
            if (effect->imageProcessor ? t != ImageCapture
                : t != Preview && t != VideoCapture && t != (Preview | VideoCapture) && t != (Preview | ImageCapture) && t != (Preview | VideoCapture | ImageCapture))
                return "The effect cannot apply to this combination of outputs.";
            if ((taken & t) != None) return "Two effects apply to the same output.";
            taken = taken | t;
        }
        return nullptr;
    }

    std::shared_ptr<CameraCompositor> ApplySurfaceEffect(std::shared_ptr<CameraCompositor> inner, std::shared_ptr<CameraEffect> effect,
                                                         SurfaceProcessor::Stream stream) {
        auto out = std::make_shared<EffectCompositor>();
        stream.output = inner->Input(0);
        out->inner = std::move(inner);
        out->effect = std::move(effect);
        out->stream = stream;
        std::string message = "The effect gave the camera no surface.";
        try { out->input = out->effect->surfaceProcessor->Start(stream); }
        catch (const std::exception& e) { message = e.what(); }
        if (out->input.nativeWindow) return out;
        if (out->effect->onError) out->effect->onError(message);
        return {};
    }

    std::vector<std::uint8_t> ProcessJpeg(std::span<const std::uint8_t> jpeg, ImageProcessor& processor, int rotationDegrees,
                                          const kiln::Function<std::vector<std::uint8_t>(const gfx::ImageBitmap&)>& encode) {
        // Decoded without its EXIF data, whose orientation a decoder would otherwise apply.
        const auto parts = SplitExif(jpeg);
        const auto image = gfx::ImageBitmap::Decode(parts.picture);
        if (!image) throw std::runtime_error("The picture cannot be decoded.");
        const auto processed = processor.Process(image, rotationDegrees);
        if (!processed) throw std::runtime_error("The effect returned no picture.");
        auto out = encode ? encode(processed) : std::vector<std::uint8_t>{};
        if (out.size() < 2) throw std::runtime_error("The processed picture cannot be encoded.");
        out.insert(out.begin() + 2, parts.exif.begin(), parts.exif.end());
        return out;
    }
}
