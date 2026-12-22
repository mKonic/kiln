#include "kiln/foundation/CallbackSurfaces.h"

#include "kiln/runtime/Composition.h"
#include "kiln/runtime/Task.h"

#include <algorithm>
#include <memory>
#include <stdexcept>

namespace kiln::foundation {

    namespace {
        using Latest = std::shared_ptr<SurfaceViewOptions>;
        rt::Task<> Show(SurfaceCoroutineScope& scope, Surface surface, int width, int height, Latest latest) {
            scope.OnChanged([latest](Surface s, int w, int h) { if (latest->onChanged) latest->onChanged(s.nativeWindow, w, h); });
            scope.OnDestroyed([latest](Surface s) { if (latest->onDestroyed) latest->onDestroyed(s.nativeWindow); });
            if (latest->onCreated) latest->onCreated(surface.nativeWindow, width, height);
            co_return;
        }
        kiln::Function<rt::Task<>(SurfaceCoroutineScope&, Surface, int, int)> Shows(Latest latest) {
            return [latest = std::move(latest)](SurfaceCoroutineScope& scope, Surface s, int w, int h) { return Show(scope, s, w, h, latest); };
        }
        Latest LatestOf(const SurfaceViewOptions& options) {
            auto& latest = rt::Composition::Current()->Remember<Latest>([] { return std::make_shared<SurfaceViewOptions>(); });
            *latest = options;
            return latest;
        }
    }

    void ChildSurfaceHost::OnSizeChanged(kiln::Function<void(int, int)> f) {
        m_S.OnSizeChanged([f = std::move(f)](ui::IntSize s) { if (f) f(s.width, s.height); });
    }

    void ExternalSurface(const Modifier& modifier, const SurfaceViewOptions& options, AndroidExternalSurfaceZOrder zOrder, bool isSecure,
                         kiln::Function<void(ChildSurfaceHost&)> onChildHost, rt::Key key) {
        rt::Composition::Current()->Section([&] {
            const Latest latest = LatestOf(options);
            AndroidExternalSurface(modifier, options.isOpaque, options.bufferSize, zOrder, isSecure, [latest, onChildHost](AndroidExternalSurfaceHostScope& scope) {
                scope.OnSurface(Shows(latest));
                if (!onChildHost) return;
                scope.OnChildSurfaceHost([onChildHost](ChildSurfaceHostScope& s) -> rt::Task<> {
                    // The host lives as long as this does.
                    return [](ChildSurfaceHostScope& s, kiln::Function<void(ChildSurfaceHost&)> f) -> rt::Task<> {
                        ChildSurfaceHost host(s);
                        f(host);
                        co_await rt::AwaitCancellation{};
                    }(s, onChildHost);
                });
            });
        }, key);
    }
    void EmbeddedExternalSurface(const Modifier& modifier, const SurfaceViewOptions& options, rt::Key key) {
        const auto& transform = options.transform;
        if (!transform.empty() && transform.size() != 9) throw std::invalid_argument("a surface's transform has nine numbers");
        std::optional<std::array<float, 9>> matrix;
        if (!transform.empty()) std::ranges::copy(transform, matrix.emplace().begin());
        rt::Composition::Current()->Section([&] {
            const Latest latest = LatestOf(options);
            AndroidEmbeddedExternalSurface(modifier, options.isOpaque, options.bufferSize, matrix, [latest](AndroidExternalSurfaceScope& scope) { scope.OnSurface(Shows(latest)); });
        }, key);
    }

}
