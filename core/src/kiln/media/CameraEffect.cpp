#include "kiln/media/CameraEffect.h"

#include "kiln/media/CameraComposition.h"

#include <algorithm>
#include <stdexcept>

namespace kiln::media::detail {
    namespace {
        struct EffectCompositor final : CameraCompositor {
            std::shared_ptr<void> retirement; // release only after app Stop returns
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

        struct DirectVideoEffectCompositor final : CameraCompositor {
            std::shared_ptr<void> retirement; // leave the marker live through the app's Stop callback
            std::shared_ptr<CameraEffect> effect;
            SurfaceProcessor::Stream stream;
            ui::PlatformSurface input;
            bool closed = false;

            ~DirectVideoEffectCompositor() override { Close(); }
            ui::PlatformSurface Input(int) const override { return input; }
            bool SetPreview(ui::PlatformSurface s, const CameraLayerTransforms&) override { return !s.nativeWindow; }
            bool SetComposition(std::span<const CameraCompositionSettings>) override { return false; }
            bool SetEncoder(ui::PlatformSurface output, const CameraLayerTransforms& t) override {
                if (closed) return !output.nativeWindow;
                if (!output.nativeWindow) { Detach(); return true; }
                auto next = stream;
                next.output = output;
                next.outputRotationDegrees = t[0].rotation;
                next.outputMirrored = t[0].mirror;
                next.outputMirroredVertically = t[0].mirrorVertically;
                next.outputCrop = t[0].sensorCrop;
                next.outputSize = next.outputCrop.Empty() ? next.size : next.outputCrop.GetSize();
                if (t[0].rotation % 180 != 0) std::swap(next.outputSize.width, next.outputSize.height);
                if (stream.output == output) {
                    if (!input.nativeWindow) return false;
                    if (stream.outputRotationDegrees == next.outputRotationDegrees && stream.outputMirrored == next.outputMirrored &&
                            stream.outputMirroredVertically == next.outputMirroredVertically && stream.outputCrop == next.outputCrop) return true;
                    try { if (!effect->surfaceProcessor->UpdateOutputTransform(next)) return false; }
                    catch (...) { return false; }
                    stream = std::move(next);
                    return true;
                }
                Detach();
                stream = std::move(next);
                std::string message = "The HDR effect gave the camera no encoder input.";
                try { input = effect->surfaceProcessor->Start(stream); }
                catch (const std::exception& e) { message = e.what(); }
                if (input.nativeWindow) return true;
                stream.output = {};
                if (effect->onError) effect->onError(message);
                return false;
            }
            void Detach() {
                if (!std::exchange(input, {}).nativeWindow) return;
                auto previous = stream;
                stream.output = {};
                try { effect->surfaceProcessor->Stop(previous); }
                catch (const std::exception& e) { if (effect->onError) effect->onError(e.what()); }
            }
            void Close() override {
                if (!std::exchange(closed, true)) Detach();
            }
        };

        struct SharedHlgCompositor final : SharedHlgEffect {
            struct Route {
                ui::PlatformSurface output;
                std::shared_ptr<void> owner;
                bool attaching = false, discard = false;
            };
            // Last member destroyed: the retry must wait through RemoveOutput and Session teardown.
            std::shared_ptr<void> retirement;
            std::shared_ptr<CameraEffect> effect;
            std::unique_ptr<SharedSurfaceProcessor::Session> session;
            SurfaceProcessor::Stream inputStream;
            ui::PlatformSurface input;
            std::array<Route, 2> outputs;
            bool closed = false;

            ~SharedHlgCompositor() override { Close(); }
            ui::PlatformSurface Input(int slot) const override { return slot == 0 ? input : ui::PlatformSurface{}; }
            bool SetComposition(std::span<const CameraCompositionSettings>) override { return false; }
            bool SetPreview(ui::PlatformSurface s, const CameraLayerTransforms&) override {
                return !s.nativeWindow && SetDisplay({}, {}, 0, false, {}, {});
            }
            bool SetDisplay(ui::PlatformSurface s, ui::IntSize size, int rotation, bool mirrored,
                            std::shared_ptr<void> owner, ui::IntRect crop) override {
                return Connect(0, s, size, rotation, mirrored, false, std::move(owner), crop);
            }
            bool SetEncoder(ui::PlatformSurface s, const CameraLayerTransforms& t) override {
                auto size = t[0].sensorCrop.Empty() ? inputStream.size : t[0].sensorCrop.GetSize();
                if (t[0].rotation % 180 != 0) std::swap(size.width, size.height);
                return Connect(1, s, size, t[0].rotation, t[0].mirror, t[0].mirrorVertically, {}, t[0].sensorCrop);
            }

            static CameraEffectTargets Target(std::size_t slot) {
                return slot == 0 ? CameraEffectTargets::Preview : CameraEffectTargets::VideoCapture;
            }
            void Disconnect(std::size_t slot) noexcept {
                auto& route = outputs[slot];
                if (route.attaching) { route.discard = true; return; }
                if (!std::exchange(route.output, {}).nativeWindow) return;
                auto owner = std::move(route.owner);
                session->RemoveOutput(Target(slot));
            }
            bool Connect(std::size_t slot, ui::PlatformSurface s, ui::IntSize size, int rotation, bool mirror,
                         bool mirrorVertically, std::shared_ptr<void> owner, ui::IntRect crop) {
                if (!s.nativeWindow) { Disconnect(slot); return true; }
                auto& route = outputs[slot];
                if (closed || route.attaching || s == input || s == outputs[1 - slot].output) return false;
                auto description = inputStream;
                description.output = s;
                description.targets = Target(slot);
                description.outputSize = size;
                description.outputRotationDegrees = rotation;
                description.outputMirrored = mirror;
                description.outputMirroredVertically = mirrorVertically;
                description.outputCrop = crop;
                if (route.output == s && !crop.Empty()) {
                    route.attaching = true;
                    bool accepted = false;
                    try { accepted = session->UpdateOutputTransform(description); }
                    catch (...) {}
                    route.attaching = false;
                    const bool retired = std::exchange(route.discard, false) || closed;
                    if (retired) Disconnect(slot);
                    return accepted && !retired;
                }
                Disconnect(slot);
                if (closed) return false;
                route.output = s;
                route.owner = std::move(owner);
                route.attaching = true;
                bool accepted = false;
                std::string message = "The shared HLG effect refused an output.";
                try { accepted = session->AddOutput(description); }
                catch (const std::exception& e) { message = e.what(); }
                catch (...) {}
                route.attaching = false;
                const bool retired = std::exchange(route.discard, false) || closed;
                if (retired || !accepted) Disconnect(slot);
                if (!accepted && !retired && effect->onError) effect->onError(message);
                return accepted && !retired;
            }
            void Close() override {
                if (std::exchange(closed, true)) return;
                Disconnect(0);
                Disconnect(1);
            }
        };

        struct OutputEffectCompositor final : CameraCompositor {
            struct Route {
                ui::IntSize size;
                std::shared_ptr<CameraEffect> effect;
                std::shared_ptr<CameraCompositor> stage;
                ui::IntSize stageSize;
                ui::PlatformSurface output;
            };
            std::shared_ptr<CameraCompositor> inner;
            OutputEffectStage makeStage;
            std::array<Route, 2> routes;
            bool closed = false;

            ~OutputEffectCompositor() override { Close(); }
            ui::PlatformSurface Input(int index) const override { return inner->Input(index); }
            bool SetComposition(std::span<const CameraCompositionSettings> s) override { return !closed && inner->SetComposition(s); }
            bool SetPreview(ui::PlatformSurface s, const CameraLayerTransforms& t) override { return SetOutput(0, s, t); }
            bool SetEncoder(ui::PlatformSurface s, const CameraLayerTransforms& t) override { return SetOutput(1, s, t); }

            bool SetOutput(std::size_t index, ui::PlatformSurface s, const CameraLayerTransforms& transforms) {
                if (closed) return !s.nativeWindow;
                auto& route = routes[index];
                if (!route.effect) return index == 0 ? inner->SetPreview(s, transforms) : inner->SetEncoder(s, transforms);
                const auto connect = [&](ui::PlatformSurface input) {
                    return index == 0 ? inner->SetTimestampedPreview(input, transforms) : inner->SetEncoder(input, transforms);
                };
                if (!s.nativeWindow) {
                    if (!connect({})) return false;
                    if (auto old = std::exchange(route.stage, {})) old->Close();
                    route.output = {};
                    return true;
                }
                auto size = transforms[0].outputRaster;
                if (size.width <= 0 || size.height <= 0) {
                    size = route.size;
                    if (transforms[1].rotation % 180 != 0) std::swap(size.width, size.height);
                }
                auto next = route.stage && size == route.stageSize ? route.stage : makeStage(size, route.effect);
                // Stage one owns the sensor transforms (including preview-only mirroring). Do
                // not apply those again in stage two after the effect has drawn the composed frame.
                const auto attach = [&](CameraCompositor& stage, ui::PlatformSurface output) {
                    return index == 0 ? stage.SetPreview(output, {}) : stage.SetEncoder(output, {});
                };
                if (closed || !next) return false;
                const auto prior = route.stage;
                if (prior && next != prior && !attach(*prior, {})) return false; // only one EGL producer per destination
                if (!attach(*next, s) || !connect(next->Input(0))) {
                    if (next != prior) next->Close();
                    if (prior) attach(*prior, route.output);
                    return false;
                }
                if (next != prior) {
                    if (auto old = std::exchange(route.stage, std::move(next))) old->Close();
                    route.stageSize = size;
                }
                route.output = s;
                return true;
            }

            void Close() override {
                if (std::exchange(closed, true)) return;
                inner->Close();
                for (auto& route : routes) if (auto stage = std::exchange(route.stage, {})) stage->Close();
            }
        };

        // Where the JPEG's metadata segments end (the first that is neither APPn nor a comment), and
        // the EXIF ones among them.
    }

    DirectHlgDisplay StartHlgDisplayEffect(std::shared_ptr<CameraEffect> effect, SurfaceProcessor::Stream stream,
                                           std::shared_ptr<void> outputOwner, std::shared_ptr<void> retirement) {
        struct Lease {
            std::shared_ptr<void> retirement; // stays live through Stop() and output release
            std::shared_ptr<CameraEffect> effect;
            SurfaceProcessor::Stream stream;
            std::shared_ptr<void> outputOwner;
            bool started = false;
            ~Lease() {
                if (!started) return;
                try { effect->surfaceProcessor->Stop(stream); }
                catch (...) { /* Retirement cannot throw through a host's release callback. */ }
            }
        };
        auto owner = std::make_shared<Lease>();
        owner->retirement = std::move(retirement);
        owner->effect = std::move(effect);
        owner->stream = std::move(stream);
        owner->outputOwner = std::move(outputOwner);
        std::string message = "The HLG display effect did not supply a Camera2 input.";
        try {
            const auto input = owner->effect->surfaceProcessor->Start(owner->stream);
            if (input.nativeWindow) {
                owner->started = true;
                if (input != owner->stream.output) return { input, std::move(owner) };
                message = "An HLG display effect cannot use its output as its input.";
            }
        } catch (const std::exception& e) { message = e.what(); }
        if (owner->effect->onError) owner->effect->onError(message);
        return {};
    }

    std::shared_ptr<SharedHlgEffect> StartSharedHlgEffect(std::shared_ptr<CameraEffect> effect, SurfaceProcessor::Stream input,
                                                        std::shared_ptr<void> retirement) {
        const auto processor = std::dynamic_pointer_cast<SharedSurfaceProcessor>(effect->surfaceProcessor);
        if (!processor) return {};
        auto stage = std::make_shared<SharedHlgCompositor>();
        stage->retirement = std::move(retirement);
        stage->effect = std::move(effect);
        stage->inputStream = std::move(input);
        std::string message = "The shared HLG effect did not supply a Camera2 input.";
        try {
            stage->session = processor->OpenShared(stage->inputStream);
            if (stage->session) stage->input = stage->session->Input();
            if (stage->input.nativeWindow) return stage;
        } catch (const std::exception& e) { message = e.what(); }
        catch (...) {}
        if (stage->effect->onError) stage->effect->onError(message);
        return {};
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
                                                         SurfaceProcessor::Stream stream, std::shared_ptr<void> retirement) {
        auto out = std::make_shared<EffectCompositor>();
        out->retirement = std::move(retirement);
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

    std::shared_ptr<CameraCompositor> DirectVideoEffect(std::shared_ptr<CameraEffect> effect, SurfaceProcessor::Stream stream,
                                                        std::shared_ptr<void> retirement) {
        auto out = std::make_shared<DirectVideoEffectCompositor>();
        out->retirement = std::move(retirement);
        out->effect = std::move(effect);
        out->stream = stream;
        return out;
    }

    std::shared_ptr<CameraCompositor> ApplyCameraOutputEffects(std::shared_ptr<CameraCompositor> inner,
            std::array<ui::IntSize, 2> sizes, std::array<std::shared_ptr<CameraEffect>, 2> effects, OutputEffectStage makeStage) {
        auto out = std::make_shared<OutputEffectCompositor>();
        out->inner = std::move(inner);
        out->makeStage = std::move(makeStage);
        for (std::size_t i = 0; i < out->routes.size(); ++i) {
            out->routes[i].size = sizes[i];
            out->routes[i].effect = std::move(effects[i]);
        }
        return out;
    }
}
