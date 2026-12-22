#pragma once

// Surfaces of the app's own to draw in with OpenGL, Vulkan or a decoder, as plain values and
// callbacks, for languages without C++'s classes and coroutines (the C API, kiln++ and Rust). C++
// apps use AndroidExternalSurface.h.

#include "kiln/LongLived.h"
#include "kiln/foundation/AndroidExternalSurface.h"
#include "kiln/foundation/Compose.h"

#include <vector>

namespace kiln::foundation {

    // Another process's content in this surface (AndroidExternalSurfaceHostScope): what a
    // SurfaceControlViewHost over there needs. The pointers are JNI's: the main thread's JNIEnv*, and
    // jobjects. It is there until the surface goes.
    class ChildSurfaceHost : public LongLived {
    public:
        explicit ChildSurfaceHost(ChildSurfaceHostScope& s) : m_S(s) {}
        void* Env() const { return m_S.Env(); }
        void* Context() const { return m_S.Context(); }
        void* HostToken() const { return m_S.HostToken(); }
        void* InputTransferToken() const { return m_S.InputTransferToken(); }
        void* Display() const { return m_S.Display(); }
        ui::IntSize Size() const { return m_S.Size(); }
        void OnSizeChanged(kiln::Function<void(int width, int height)> onSizeChanged);
        void SetPackage(void* surfacePackage) { m_S.SetChildSurfacePackage(surfacePackage); }
    private:
        ChildSurfaceHostScope& m_S;
    };

    // A window is an ANativeWindow*. It is the app's to draw in, from any thread, from onCreated until
    // onDestroyed returns.
    struct SurfaceViewOptions {
        kiln::Function<void(void* window, int width, int height)> onCreated, onChanged;
        kiln::Function<void(void* window)> onDestroyed;
        bool isOpaque = true;
        ui::IntSize bufferSize;             // px of its pictures; none: that of its place
        std::vector<float> transform;       // of an embedded one: a 3 x 3 matrix by rows
    };
    // A surface of its own, below the window's content or above it.
    void ExternalSurface(const Modifier& modifier = {}, const SurfaceViewOptions& options = {},
                         AndroidExternalSurfaceZOrder zOrder = AndroidExternalSurfaceZOrder::Behind, bool isSecure = false,
                         kiln::Function<void(ChildSurfaceHost& host)> onChildHost = {}, rt::Key key = {});
    // Drawn with the content, which can clip, turn and fade it.
    void EmbeddedExternalSurface(const Modifier& modifier = {}, const SurfaceViewOptions& options = {}, rt::Key key = {});

}
