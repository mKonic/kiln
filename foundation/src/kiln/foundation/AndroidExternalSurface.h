#pragma once

// AndroidExternalSurface / AndroidEmbeddedExternalSurface (foundation
// AndroidExternalSurface.android.kt): a surface the app renders into itself (a video decoder, a
// camera, its own GL or Vulkan), sized and placed like any element.
//   - AndroidExternalSurface: a surface of its own, composited by the system. Behind (the
//     default) and MediaOverlay sit below the content, which leaves a hole over the element;
//     OnTop sits above it. Cheapest for video; content cannot draw over an OnTop surface.
//   - AndroidEmbeddedExternalSurface: frames drawn inside the content (clips, alpha, overlapping
//     content and `transform` apply), at a copy's cost.
// onInit sets the callbacks once: onSurface runs as a task when the surface exists (cancelled
// when it goes), with onChanged / onDestroyed for its size and end. On a host without external
// surfaces (the desktop dev host), onSurface never runs.

#include "kiln/foundation/Compose.h"
#include <kiln/Function.h>
#include "kiln/runtime/Task.h"
#include "kiln/ui/ExternalSurface.h"

#include <array>
#include <functional>
#include <optional>

namespace kiln::foundation {

    // The surface (an ANativeWindow* on Android in nativeWindow), valid until destroyed.
    using Surface = ui::PlatformSurface;

    // SurfaceScope: the size and end of the surface onSurface got.
    class SurfaceScope {
    public:
        virtual ~SurfaceScope() = default;
        virtual void OnChanged(kiln::Function<void(Surface, int width, int height)> onChanged) = 0;
        virtual void OnDestroyed(kiln::Function<void(Surface)> onDestroyed) = 0;
    };
    // SurfaceCoroutineScope: a SurfaceScope whose task stops when the surface goes.
    class SurfaceCoroutineScope : public SurfaceScope {
    public:
        virtual bool IsActive() const = 0;
    };

    class AndroidExternalSurfaceScope {
    public:
        virtual ~AndroidExternalSurfaceScope() = default;
        virtual void OnSurface(kiln::Function<rt::Task<>(SurfaceCoroutineScope&, Surface, int width, int height)> onSurface) = 0;
    };

    // ChildSurfaceHostScope: what OnChildSurfaceHost's task gets to show another window's content (a
    // SurfaceControlViewHost's, this process's or another's) in the element. The Java objects are
    // jobjects as void*, good until the session ends. Main thread only.
    class ChildSurfaceHostScope {
    public:
        virtual ~ChildSurfaceHostScope() = default;
        virtual void* Env() const = 0;       // the main thread's JNIEnv*
        virtual void* Context() const = 0;   // the window's Context
        // What a SurfaceControlViewHost is made with: the IBinder (null when the window takes no
        // input), or on API 35 and up the InputTransferToken (null below), and the Display.
        virtual void* HostToken() const = 0;
        virtual void* InputTransferToken() const = 0;
        virtual void* Display() const = 0;
        // The size the content should have: surfaceSize, else the element's, in pixels.
        virtual ui::IntSize Size() const = 0;
        virtual void OnSizeChanged(kiln::Function<void(ui::IntSize)> onSizeChanged) = 0;
        // Shows a SurfacePackage (a jobject), or nothing when null. kiln owns the package now: it
        // releases it when another replaces it and when the session ends (at once if it has).
        // Its touches go to it directly only OnTop; under the content the window gets them, to pass
        // on by WindowManager.transferTouchGesture (API 35).
        virtual void SetChildSurfacePackage(void* surfacePackage) = 0;
        virtual bool IsActive() const = 0;
    };

    // AndroidExternalSurfaceHostScope: AndroidExternalSurface's onInit.
    class AndroidExternalSurfaceHostScope : public AndroidExternalSurfaceScope {
    public:
        // Runs as a task while the element is in a window and has a size. Unlike OnSurface it goes
        // on while the app is in the background, so what it shows comes back with it. Returning
        // keeps the package shown; when the session ends (the element leaves), the package is
        // released first, then the task cancelled, so release what made it when the task's locals go.
        // The content is over the surface OnSurface draws into.
        virtual void OnChildSurfaceHost(kiln::Function<rt::Task<>(ChildSurfaceHostScope&)> onHost) = 0;
    };

    // AndroidExternalSurfaceZOrder: Behind, MediaOverlay (over Behind surfaces), OnTop.
    enum class AndroidExternalSurfaceZOrder : int { Behind = 0, MediaOverlay = 1, OnTop = 2 };

    // surfaceSize 0x0: the buffer follows the element's size.
    void AndroidExternalSurface(const Modifier& modifier = {}, bool isOpaque = true, ui::IntSize surfaceSize = {},
                                AndroidExternalSurfaceZOrder zOrder = AndroidExternalSurfaceZOrder::Behind, bool isSecure = false,
                                kiln::Function<void(AndroidExternalSurfaceHostScope&)> onInit = {}, rt::Key key = {});
    namespace detail {
        // An embedded surface on an element whose measure is someone else's (AndroidView): its
        // frames drawn over the element. Call it in composition (it remembers its state).
        Modifier EmbeddedSurface(const Modifier& modifier, bool isOpaque, kiln::Function<void(AndroidExternalSurfaceScope&)> onInit, rt::Key key = {});
    }

    // transform: a 3x3 row-major matrix for the frames within the element (null: identity).
    void AndroidEmbeddedExternalSurface(const Modifier& modifier = {}, bool isOpaque = true, ui::IntSize surfaceSize = {},
                                        std::optional<std::array<float, 9>> transform = std::nullopt,
                                        kiln::Function<void(AndroidExternalSurfaceScope&)> onInit = {}, rt::Key key = {});

}
