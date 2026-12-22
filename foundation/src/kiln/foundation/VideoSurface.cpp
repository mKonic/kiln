#include "kiln/foundation/VideoSurface.h"

#include "kiln/foundation/AndroidExternalSurface.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Subtitles.h"
#include "kiln/runtime/Composition.h"
#include "kiln/ui/Configuration.h"

#if defined(__ANDROID__)
#include "kiln/foundation/AndroidView.h"
#include "kiln/jvm/Jvm.h"
#endif

#include <memory>

namespace kiln::foundation {

    void VideoSurface(const Modifier& modifier, media::Player& player, bool keepAspectRatio, bool showSubtitles) {
        VideoSurface(modifier, player, VideoSurfaceOptions{ .keepAspectRatio = keepAspectRatio, .showSubtitles = showSubtitles });
    }

    void VideoSurface(const Modifier& modifier, media::Player& player, VideoSurfaceOptions options) {
        // Only its shape: the position changes a few times a second.
        const float shape = rt::CollectPartAsState(player.StateFlow(), [](const media::PlayerState& s) {
            // PlayerView: the shown size with its pixel aspect ratio.
            if (s.videoSize.width > 0 && s.videoSize.height > 0) return float(s.videoSize.width) * s.videoSize.pixelWidthHeightRatio / float(s.videoSize.height);
            if (s.videoWidth <= 0 || s.videoHeight <= 0) return 0.0f;
            const bool turned = s.rotationDegrees % 180 != 0;
            return turned ? float(s.videoHeight) / float(s.videoWidth) : float(s.videoWidth) / float(s.videoHeight);
        }).Get();
        Modifier m = modifier;
        if (options.keepAspectRatio && shape > 0) m = AspectRatio(m, shape);
        media::Player* p = &player;
        // PlayerView: the subtitles over the picture, in the same frame.
        Box(m, Alignment::TopStart(), false, [p, options = std::move(options)] {
            // One window for as long as the element is there: another player takes it over from the
            // one before (which may be gone already), as Media3's PlayerSurface does.
            struct Output {
                media::detail::VideoOutput player;
                Surface window;
            };
            auto& comp = *rt::Composition::Current();
            auto output = comp.Remember<std::shared_ptr<Output>>([p] { return std::make_shared<Output>(media::detail::VideoOutputOf(*p)); });
            comp.SideEffect([output, now = media::detail::VideoOutputOf(*p)] {
                if (output->player.id == now.id) return;
                const auto before = std::exchange(output->player, now);
                if (!output->window.nativeWindow) return;
                before.setSurface({});
                now.setSurface(output->window);
            });
            if (options.protectedPlayback) {
#if defined(__ANDROID__)
                auto& c = *rt::Composition::Current();
                const auto& binding = c.Remember<media::detail::ProtectedVideoBinding>([p] {
                    return media::detail::BindProtectedVideoView(*p);
                }, rt::Keys(p));
                AndroidView(AndroidViewClass("dev.kiln.KilnProtectedVideoView"), MatchParentSize(Modifier{}), {
                    .update = [binding](void* e, void* v) {
                        auto* env = static_cast<JNIEnv*>(e);
                        auto view = static_cast<jobject>(v);
                        const jvm::Local<jclass> cls(env->GetObjectClass(view), env);
                        env->CallVoidMethod(view, env->GetMethodID(cls.get(), "bindPlayer", "(J)V"), jlong(binding.token));
                    },
                    .onRelease = [](void* e, void* v) {
                        auto* env = static_cast<JNIEnv*>(e);
                        auto view = static_cast<jobject>(v);
                        const jvm::Local<jclass> cls(env->GetObjectClass(view), env);
                        env->CallVoidMethod(view, env->GetMethodID(cls.get(), "releasePlayer", "()V"));
                    },
                    .acceptsPointerInput = false,
                });
#endif
            } else AndroidExternalSurface(MatchParentSize(Modifier{}), true, {}, AndroidExternalSurfaceZOrder::Behind, false, [output](AndroidExternalSurfaceScope& scope) {
                scope.OnSurface([output](SurfaceCoroutineScope& surface, Surface window, int, int) -> rt::Task<> {
                    output->window = window;
                    output->player.setSurface(window);
                    // The decoder lets go of the window before it goes.
                    surface.OnDestroyed([output](Surface) {
                        output->window = {};
                        output->player.setSurface({});
                    });
                    co_return;
                });
            });
            if (options.showSubtitles) Subtitles(MatchParentSize(Modifier{}), *p, options.subtitles);
        });
    }

    namespace {
        // PreviewView's ScaleGestureDetector: two or more fingers spreading or pinching, past the
        // touch slop; one finger is left alone (a parent scrolls).
        rt::Task<> DetectPinch(PointerInputScope& s, kiln::Function<void(float zoom)> onZoom) {
            for (;;) {
                auto e = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                int pressed = 0;
                for (const auto& c : e->changes) pressed += c.pressed ? 1 : 0;
                if (pressed < 2) continue;
                float zoom = 1;
                bool pastSlop = false;
                const float slop = s.Config().touchSlop;
                for (;;) {
                    pressed = 0;
                    bool consumed = false;
                    for (const auto& c : e->changes) {
                        pressed += c.pressed ? 1 : 0;
                        consumed = consumed || c.IsConsumed();
                    }
                    if (pressed < 2 || consumed) break;
                    const float change = CalculateZoom(*e);
                    if (!pastSlop) {
                        zoom *= change;
                        pastSlop = std::abs(1 - zoom) * CalculateCentroidSize(*e, false) > slop;
                    }
                    if (pastSlop) {
                        if (change != 1) onZoom(change);
                        for (auto& c : e->changes) if (!(c.position == c.previousPosition)) c.Consume();
                    }
                    e = co_await s.AwaitPointerEvent(PointerEventPass::Main);
                }
            }
        }
    }

    void CameraPreview(const Modifier& modifier, media::Camera& camera, CameraPreviewOptions options) {
        auto& c = *rt::Composition::Current();
        const auto stream = options.stream;
        const bool secondary = stream == media::CameraPreviewStream::Secondary;
        const ui::IntSize size = camera.PreviewSize(stream);
        if (secondary && size.width <= 0) return;  // No second physical preview bound.
        const int displayRotation = c.Read(ui::LocalConfiguration).displayRotation;
        const int rotation = camera.PreviewRotationDegrees(displayRotation, stream);
        c.SideEffect([&camera, displayRotation] { camera.SetTargetRotation(displayRotation); });
        const auto& mirrorFlow = camera.PreviewMirrorModeFlow();
        const auto mirrorMode = rt::CollectAsState(mirrorFlow, rt::Key(std::int64_t(reinterpret_cast<std::uintptr_t>(mirrorFlow.Identity())))).Get();
        const bool mirror = media::MirrorsLens(mirrorMode, camera.PreviewLensFacing(stream));
        const auto crop = rt::CollectAsState(camera.PreviewCropFlow(stream)).Get();
        const auto displaySize = crop.right > crop.left && crop.bottom > crop.top
            ? ui::IntSize{crop.right - crop.left, crop.bottom - crop.top} : size;
        // The frames come in the sensor's orientation (an image reader takes no transform from
        // the camera) and are turned here, as CameraX turns a TextureView's.
        auto& elementSize = RememberState(ui::IntSize{});
        // Viewfinder clips to its bounds: a box of another shape crops the picture around its middle.
        Modifier m = ClipToBounds(modifier);
        if (displaySize.width > 0 && displaySize.height > 0)
            m = AspectRatio(m, rotation % 180 != 0 ? float(displaySize.height) / float(displaySize.width) : float(displaySize.width) / float(displaySize.height));
        m = OnSizeChanged(m, [&elementSize](ui::IntSize s) { elementSize.Set(s); });
        media::Camera* cam = &camera;
        auto binding = camera.PreviewBinding(stream);
        struct PreviewGeometry {
            decltype(binding.geometry) publish;
            Surface window;
            ui::IntSize element;
            int rotation = 0;
            bool visible = false;
            void Update() const { if (window.nativeWindow) publish(window, visible ? element : ui::IntSize{}, rotation); }
        };
        const auto key = rt::Key(std::int64_t(binding.key));
        if (binding.beginSurfaceSetup) c.DisposableEffect({}, [begin = std::move(binding.beginSurfaceSetup)] {
            return [setup = begin()] {};
        }, key);
        std::shared_ptr<PreviewGeometry> geometry;
        if (binding.geometry) {
            geometry = c.Remember<std::shared_ptr<PreviewGeometry>>([&] {
                return std::make_shared<PreviewGeometry>(PreviewGeometry{ std::move(binding.geometry) });
            }, {}, key);
            m = OnVisibilityChanged(m, [geometry](bool visible) {
                geometry->visible = visible;
                geometry->Update();
            }, 0, 0.0f);
        }
        // CameraController's gestures: a tap focuses and meters there, a pinch zooms (twice as fast).
        if (options.tapToFocus) {
            using FocusCallback = kiln::Function<void(bool)>;
            auto onFocus = c.Remember<std::shared_ptr<FocusCallback>>([] { return std::make_shared<FocusCallback>(); }, {}, key);
            c.SideEffect([onFocus, callback = std::move(options.onTapToFocus)] { *onFocus = callback; });
            const bool nativeDisplay = binding.hlgDisplayOwner != nullptr;
            m = PointerInput(m, rt::Keys{ binding.key, rotation, mirror, size.width, size.height, crop.left, crop.top, crop.right, crop.bottom },
                [cam, rotation, mirror, size, crop, onFocus, nativeDisplay, &elementSize](PointerInputScope& scope) -> rt::Task<> {
                // Only this gesture's coroutine owns the report function. A camera result may
                // still arrive after the preview is removed or tap-to-focus is disabled.
                const auto report = std::make_shared<FocusCallback>([onFocus](bool focused) {
                    if (auto callback = *onFocus) callback(focused);
                });
                co_await DetectTapGestures(scope, { .onTap = [cam, rotation, mirror, size, crop, report = std::weak_ptr(report), nativeDisplay, &elementSize](Offset tap) {
                    media::MeteringPoint af = media::detail::ViewPortMeteringPoint(tap, elementSize.Get(), rotation, mirror, size, crop, nativeDisplay);
                    media::MeteringPoint ae = af;
                    af.size = 1.0f / 6.0f;
                    ae.size = af.size * 1.5f;
                    auto action = media::FocusMeteringAction::Of(af, media::kMeteringAf);
                    action.AddPoint(ae, media::kMeteringAe);
                    cam->StartFocusAndMetering(std::move(action), [report](std::optional<media::FocusMeteringResult> r, std::optional<media::CameraError> error) {
                        if (error && error->kind == media::CameraError::Kind::OperationCanceled) return;
                        if (auto callback = report.lock()) (*callback)(r && r->isFocusSuccessful);
                    });
                } });
            });
        }
        if (options.pinchToZoom) {
            m = PointerInput(m, rt::Keys{ binding.key }, [cam](PointerInputScope& scope) -> rt::Task<> {
                co_await DetectPinch(scope, [cam](float zoom) {
                    const media::ZoomState z = cam->State().zoom;
                    const float faster = zoom > 1 ? 1 + (zoom - 1) * 2 : 1 - (1 - zoom) * 2;
                    cam->SetZoomRatio(std::clamp(z.zoomRatio * faster, z.minZoomRatio, z.maxZoomRatio));
                });
            });
        }
#if defined(__ANDROID__)
        if (binding.hlgDisplayOwner) {
            const auto handle = rt::CollectAsState(*binding.hlgDisplayOwner).Get();
            // A retiring Camera2 session can still own the old view's BufferQueue. Do not
            // feed that same window to the replacement, or temporarily mount an SDR preview.
            AndroidView(AndroidViewClass("dev.kiln.KilnCameraHlgView"), m, {
                .update = [handle, processed = binding.hlgDisplayProcessed, size = displaySize, rotation](void* e, void* v) {
                    auto* env = static_cast<JNIEnv*>(e);
                    auto view = static_cast<jobject>(v);
                    jvm::Local<jclass> cls(env->GetObjectClass(view), env);
                    env->CallVoidMethod(view, env->GetMethodID(cls.get(), "bindCamera", "(JIIIZ)V"),
                                        jlong(handle), jint(size.width), jint(size.height), jint(rotation), jboolean(processed));
                },
                .onRelease = [](void* e, void* v) {
                    auto* env = static_cast<JNIEnv*>(e);
                    auto view = static_cast<jobject>(v);
                    jvm::Local<jclass> cls(env->GetObjectClass(view), env);
                    env->CallVoidMethod(view, env->GetMethodID(cls.get(), "releaseCamera", "()V"));
                },
                .acceptsPointerInput = false,
                // A rotated processor must get a fresh window, not reconnect while an old
                // Camera2 session still owns the earlier processor on the same SurfaceView.
            }, rt::Key(std::int64_t(c.CompositeKey(key) ^ c.CompositeKey(rt::Key(std::int64_t(handle))) ^
                                      (binding.hlgDisplayProcessed ? std::uint64_t(2 * (rotation + 1) + mirror) : 0))));
            return;
        }
#endif
        if (!binding.update) return;
        std::optional<std::array<float, 9>> transform;
        const ui::IntSize e = elementSize.Get();
        if (e.width > 0 && e.height > 0) transform = media::CroppedPreviewTransform(rotation, mirror, e, size, crop);
        if (geometry) c.SideEffect([geometry, e, rotation] {
            geometry->element = e;
            geometry->rotation = rotation;
            geometry->Update();
        });
        AndroidEmbeddedExternalSurface(m, true, size, transform, [update = std::move(binding.update), size, geometry](AndroidExternalSurfaceScope& scope) {
            scope.OnSurface([update, size, geometry](SurfaceCoroutineScope& surface, Surface window, int, int) -> rt::Task<> {
                update(window, size, true);
                if (geometry) {
                    geometry->window = window;
                    geometry->Update();
                }
                surface.OnDestroyed([update, geometry](Surface destroyed) {
                    if (geometry && geometry->window == destroyed) geometry->window = {};
                    update(destroyed, {}, false);
                });
                co_return;
            });
        }, key);
    }

    void CameraPreview(const Modifier& modifier, media::ConcurrentCameraComposition& camera) {
        auto& c = *rt::Composition::Current();
        const int rotation = c.Read(ui::LocalConfiguration).displayRotation;
        const auto size = camera.PreviewSize(rotation);
        if (size.width <= 0 || size.height <= 0) return;
        struct Binding { ui::PlatformSurface window; int rotation = 0; };
        // The camera may close before this content lets go of its window.
        const auto weak = camera.Weak();
        const auto key = rt::Key(std::int64_t(reinterpret_cast<std::intptr_t>(weak.lock().get())));
        auto binding = c.Remember<std::shared_ptr<Binding>>([] { return std::make_shared<Binding>(); }, {}, key);
        c.SideEffect([weak, binding, rotation] {
            if (std::exchange(binding->rotation, rotation) != rotation && binding->window.nativeWindow)
                if (const auto cam = weak.lock()) (*cam)->SetPreviewSurface(binding->window, rotation);
        });
        auto m = AspectRatio(ClipToBounds(modifier), float(size.width) / float(size.height));
        AndroidEmbeddedExternalSurface(m, true, size, {}, [weak, binding](AndroidExternalSurfaceScope& scope) {
            scope.OnSurface([weak, binding](SurfaceCoroutineScope& lifetime, Surface window, int, int) -> rt::Task<> {
                binding->window = window;
                if (const auto cam = weak.lock()) (*cam)->SetPreviewSurface(window, binding->rotation);
                lifetime.OnDestroyed([weak, binding](Surface destroyed) {
                    if (binding->window != destroyed) return;
                    binding->window = {};
                    if (const auto cam = weak.lock()) (*cam)->SetPreviewSurface({});
                });
                co_return;
            });
        }, key);
    }

    void CameraPreview(const Modifier& modifier, const std::string& cameraId, kiln::Function<void(std::string)> onError) {
        auto& c = *rt::Composition::Current();
        auto& camera = c.RememberNew<media::Camera>(rt::Keys{ cameraId }, {}, cameraId);
        // Errors as they come (the camera failed, or the permission is missing).
        const media::CameraState& s = rt::CollectAsState(camera.StateFlow()).Get();
        auto handler = std::make_shared<kiln::Function<void(std::string)>>(std::move(onError));
        c.LaunchedEffect(rt::Keys{ s.errorMessage }, [handler, message = s.errorMessage]() -> rt::Task<> {
            if (!message.empty() && *handler) (*handler)(message);
            co_return;
        });
        CameraPreview(modifier, camera, { .tapToFocus = false, .pinchToZoom = false });
    }

}
