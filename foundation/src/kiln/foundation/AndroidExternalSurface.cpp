#include "kiln/foundation/AndroidExternalSurface.h"
#include <kiln/Function.h>

#include "kiln/foundation/Semantics.h"
#include "kiln/runtime/Composition.h"
#include "kiln/ui/Draw.h"

#include <cmath>
#include <memory>

namespace kiln::foundation {

    namespace {

        // BaseAndroidExternalSurfaceState: the callbacks onInit set, and the task onSurface runs.
        // ChildSurfaceHostController: one session of onChildSurfaceHost at a time, from when the
        // element is in a window with a size until it leaves.
        class ChildSurfaceController final : public ui::InteropViewClient {
        public:
            explicit ChildSurfaceController(kiln::Function<rt::Task<>(ChildSurfaceHostScope&)> onHost) : m_OnHost(std::move(onHost)) {}
            ~ChildSurfaceController() override { Unbind(); }

            void Bind(ui::LayoutNode& node, int zOrder, ui::IntSize fixedSize) {
                m_Node = &node;
                m_Owner = node.GetOwner();
                if (!m_Owner || !m_Owner->InteropViews().childSurface.create) { m_Owner = nullptr; return; }
                m_Fixed = fixedSize;
                m_ZOrder = zOrder;
                m_Id = m_Owner->AddInteropView(this);
                m_Owner->InteropViews().childSurface.create(m_Id, zOrder, fixedSize);
            }
            void Unbind() {
                if (!m_Owner) return;
                Stop();
                m_Owner->RemoveInteropView(std::exchange(m_Id, 0));
                m_Owner = nullptr;
                m_InWindow = false;
                m_Layout = {};
            }
            void Configure(int zOrder, ui::IntSize fixedSize) {
                if (!m_Owner || (m_ZOrder == zOrder && m_Fixed == fixedSize)) return;
                m_ZOrder = zOrder;
                m_Fixed = fixedSize;
                m_Owner->InteropViews().childSurface.configure(m_Id, zOrder, fixedSize);
                Sync();
            }
            void Place(ui::IntRect bounds, bool visible) {
                if (!m_Owner) return;
                if (const auto& place = m_Owner->InteropViews().place) place(m_Id, bounds, visible);
                if (!visible) return;
                m_Layout = bounds.GetSize();
                Sync();
            }

            void OnWindowAttached(bool attached) override {
                m_InWindow = attached;
                if (attached) Sync();
                else Stop();
            }
            void OnRequestRemeasure() override {}
            void OnRequestDisallowInterceptTouchEvent(bool) override {}
            ui::IntOffset OnNestedPreScroll(int, int, bool) override { return {}; }
            ui::IntOffset OnNestedScroll(int, int, int, int, bool) override { return {}; }
            void OnNestedPreFling(float, float) override {}
            void OnNestedFling(float, float, bool) override {}
            void OnRequestRectangleOnScreen(ui::Rect) override {}
            void OnSurfaceHoles(std::vector<ui::IntRect>) override {}   // the element clears itself
            const ui::LayoutNode* Node() const override { return m_Node; }

        private:
            struct Session final : ChildSurfaceHostScope {
                ChildSurfaceController* controller;   // null once it ended
                ui::ChildSurfaceInfo info;
                ui::IntSize size;
                kiln::Function<void(ui::IntSize)> onSizeChanged;
                kiln::Function<void(void*)> release;
                void* Env() const override { return info.env; }
                void* Context() const override { return info.context.get(); }
                void* HostToken() const override { return info.hostToken.get(); }
                void* InputTransferToken() const override { return info.inputTransferToken.get(); }
                void* Display() const override { return info.display.get(); }
                ui::IntSize Size() const override { return size; }
                void OnSizeChanged(kiln::Function<void(ui::IntSize)> f) override { if (controller) onSizeChanged = std::move(f); }
                bool IsActive() const override { return controller != nullptr; }
                void SetChildSurfacePackage(void* package) override {
                    if (controller) controller->Show(package);
                    else if (package && release) release(package);
                }
            };
            void Show(void* package) {
                m_Showing = package != nullptr;
                m_Owner->InteropViews().childSurface.show(m_Id, package);
            }
            void Sync() {
                const ui::IntSize size = m_Fixed.width > 0 && m_Fixed.height > 0 ? m_Fixed : m_Layout;
                if (!m_Owner || m_Layout.width <= 0 || m_Layout.height <= 0) return;
                if (m_Session) {
                    if (std::exchange(m_Session->size, size) != size && m_Session->onSizeChanged) {
                        const auto keep = m_Session;
                        const auto changed = keep->onSizeChanged;   // it may set another
                        rt::Observation::Untracked([&] { changed(size); });
                    }
                    return;
                }
                if (!m_InWindow) return;
                auto info = m_Owner->InteropViews().childSurface.info(m_Id);
                if (!info) return;
                m_Session = std::make_shared<Session>();
                m_Session->controller = this;
                m_Session->info = std::move(*info);
                m_Session->size = size;
                m_Session->release = m_Owner->InteropViews().childSurface.releasePackage;
                m_Job = rt::Launch(rt::Dispatcher::Main(), Run(m_OnHost, m_Session));
            }
            static rt::Task<> Run(kiln::Function<rt::Task<>(ChildSurfaceHostScope&)> onHost, std::shared_ptr<Session> session) {
                try {
                    co_await onHost(*session);
                } catch (...) {
                    // It failed: what it showed goes, and it doesn't start again by itself.
                    if (session->controller) session->controller->End(*session);
                    throw;
                }
            }
            void End(Session& session) {
                session.controller = nullptr;
                session.onSizeChanged = nullptr;
                if (std::exchange(m_Showing, false)) m_Owner->InteropViews().childSurface.show(m_Id, nullptr);
            }
            void Stop() {
                if (!m_Session) return;
                const auto session = std::move(m_Session);
                m_Session = nullptr;
                if (session->controller) End(*session);
                m_Job.Cancel();
            }

            kiln::Function<rt::Task<>(ChildSurfaceHostScope&)> m_OnHost;
            ui::Owner* m_Owner = nullptr;
            ui::LayoutNode* m_Node = nullptr;
            int m_Id = 0, m_ZOrder = 0;
            ui::IntSize m_Fixed, m_Layout;
            bool m_InWindow = false, m_Showing = false;
            std::shared_ptr<Session> m_Session;
            rt::Job m_Job;
        };

        class SurfaceState final : public AndroidExternalSurfaceHostScope, public ui::ExternalSurfaceClient,
                                   public std::enable_shared_from_this<SurfaceState> {
        public:
            explicit SurfaceState(bool embedded) : m_Embedded(embedded) {}
            bool initialized = false;

            void OnSurface(kiln::Function<rt::Task<>(SurfaceCoroutineScope&, Surface, int, int)> onSurface) override { m_OnSurface = std::move(onSurface); }
            void OnChildSurfaceHost(kiln::Function<rt::Task<>(ChildSurfaceHostScope&)> onHost) override {
                child = onHost ? std::make_unique<ChildSurfaceController>(std::move(onHost)) : nullptr;
            }
            std::unique_ptr<ChildSurfaceController> child;

            void OnSurfaceCreated(Surface surface, int width, int height) override {
                m_Current = surface;
                m_LastWidth = width;
                m_LastHeight = height;
                ++m_Generation;
                if (!m_OnSurface) return;
                // A new task replaces (cancels) the previous one.
                m_Job = rt::Launch(rt::Dispatcher::Main(), Run(shared_from_this(), surface, width, height));
            }
            void OnSurfaceChanged(Surface surface, int width, int height) override {
                // A separate surface reports only a size change (surfaceChanged also fires for
                // format changes); an embedded one reports each one.
                if (!m_Embedded && width == m_LastWidth && height == m_LastHeight) return;
                m_LastWidth = width;
                m_LastHeight = height;
                if (m_OnChanged) m_OnChanged(surface, width, height);
            }
            void OnSurfaceDestroyed(Surface surface) override {
                m_Current.reset();
                ++m_Generation;
                if (m_OnDestroyed) m_OnDestroyed(surface);
                m_Job.Cancel();
            }
            // Embedded: a new frame redraws the element.
            kiln::Function<void()> onFrame;
            void OnFrameAvailable() override { if (onFrame) onFrame(); }
            // The node went away with a surface still alive: it ends as destroyed.
            void EndIfAlive() {
                if (m_Current) OnSurfaceDestroyed(*m_Current);
            }

        private:
            class Receiver final : public SurfaceCoroutineScope {
            public:
                explicit Receiver(std::shared_ptr<SurfaceState> s) : m_State(std::move(s)), m_Generation(m_State->m_Generation) {}
                void OnChanged(kiln::Function<void(Surface, int, int)> f) override { m_State->m_OnChanged = std::move(f); }
                void OnDestroyed(kiln::Function<void(Surface)> f) override { m_State->m_OnDestroyed = std::move(f); }
                // Until the surface goes or a new one replaces it.
                bool IsActive() const override { return m_State->m_Current.has_value() && m_State->m_Generation == m_Generation; }
            private:
                std::shared_ptr<SurfaceState> m_State;
                std::uint64_t m_Generation;
            };
            static rt::Task<> Run(std::shared_ptr<SurfaceState> self, Surface surface, int width, int height) {
                Receiver receiver(self);
                auto onSurface = self->m_OnSurface;
                co_await onSurface(receiver, surface, width, height);
            }

            bool m_Embedded;
            kiln::Function<rt::Task<>(SurfaceCoroutineScope&, Surface, int, int)> m_OnSurface;
            kiln::Function<void(Surface, int, int)> m_OnChanged;
            kiln::Function<void(Surface)> m_OnDestroyed;
            std::optional<Surface> m_Current;
            int m_LastWidth = -1, m_LastHeight = -1;
            std::uint64_t m_Generation = 0;
            rt::Job m_Job;
        };

        struct SurfaceParams {
            std::shared_ptr<SurfaceState> state;
            ui::ExternalSurfaceConfig config;   // all but the bounds and visibility
            bool operator==(const SurfaceParams&) const = default;
        };

        class SurfaceNode final : public ui::ModifierNode, public ui::DrawModifier, public ui::GlobalPositionAwareModifier,
                                  public ui::LayoutAwareModifier {
        public:
            SurfaceParams params;
            explicit SurfaceNode(SurfaceParams p) : params(std::move(p)) {}
            ui::DrawModifier* AsDraw() override { return this; }
            ui::GlobalPositionAwareModifier* AsGlobalPositionAware() override { return this; }
            ui::LayoutAwareModifier* AsLayoutAware() override { return this; }

            void OnAttach() override {
                m_Owner = Owner() ? Owner()->GetOwner() : nullptr;
                params.state->onFrame = [this] { InvalidateDraw(); };
                if (m_Owner) m_Id = m_Owner->AddExternalSurface(params.state.get(), Config());
                if (auto& child = params.state->child) child->Bind(*Owner(), params.config.zOrder, params.config.fixedSize);
            }
            void OnDetach() override {
                params.state->onFrame = nullptr;
                if (auto& child = params.state->child) child->Unbind();
                params.state->EndIfAlive();
                if (m_Owner && m_Id) m_Owner->RemoveExternalSurface(m_Id);
                m_Owner = nullptr;
                m_Id = 0;
            }
            void OnParamsChanged() {
                Push();
                if (auto& child = params.state->child) child->Configure(params.config.zOrder, params.config.fixedSize);
                InvalidateDraw();
            }
            void OnGloballyPositioned() override {
                const ui::LayoutCoordinates coordinates = ui::RequireLayoutCoordinates(*this);
                if (auto& child = params.state->child) {
                    const ui::Offset at = coordinates.PositionInRoot();
                    const ui::IntSize size = coordinates.Size();
                    const int x = int(std::lround(at.x)), y = int(std::lround(at.y));
                    child->Place({ x, y, x + size.width, y + size.height }, true);
                }
                const ui::Rect r = coordinates.BoundsInRoot();
                m_Bounds = { int(std::lround(r.left)), int(std::lround(r.top)), int(std::lround(r.right)), int(std::lround(r.bottom)) };
                m_Visible = true;
                Push();
            }
            void OnUnplaced() override {
                m_Visible = false;
                if (auto& child = params.state->child) child->Place({}, false);
                Push();
            }

            void Draw(ui::ContentDrawScope& s) override {
                // A surface below the content shows through a hole cleared over the element.
                if (!params.config.embedded && params.config.zOrder != int(AndroidExternalSurfaceZOrder::OnTop)) {
                    s.Save();
                    s.SetBlendMode(gfx::BlendMode::Clear);
                    s.DrawRect(ui::Color(0xFF000000u), { 0, 0 }, s.GetSize());
                    s.Restore();
                }
                // An embedded surface draws its latest frame over the element, through
                // `transform` (TextureView.setTransform: the affine part, in element pixels).
                if (params.config.embedded && m_Owner && m_Id) {
                    if (auto frame = m_Owner->ExternalSurfaceFrame(m_Id); frame && frame->page) {
                        s.Save();
                        if (const auto& t = params.config.transform) s.Concat(gfx::Matrix{ (*t)[0], (*t)[3], (*t)[1], (*t)[4], (*t)[2], (*t)[5] });
                        s.DrawExternalFrame(*frame->page, { 0, 0 }, s.GetSize(), 1, params.config.opaque);
                        s.Restore();
                    }
                }
                s.DrawContent();
            }

        private:
            ui::ExternalSurfaceConfig Config() const {
                ui::ExternalSurfaceConfig c = params.config;
                c.bounds = m_Bounds;
                c.visible = m_Visible;
                return c;
            }
            void Push() {
                if (m_Owner && m_Id) m_Owner->UpdateExternalSurface(m_Id, Config());
            }
            ui::Owner* m_Owner = nullptr;
            int m_Id = 0;
            ui::IntRect m_Bounds;
            bool m_Visible = false;
        };

        // AndroidView's default measure for a SurfaceView / TextureView: the incoming maximum
        // where bounded (a View fills an AT_MOST spec), else the minimum.
        class SurfaceMeasurePolicy final : public ui::MeasurePolicy {
        public:
            ui::MeasureResult Measure(ui::MeasureScope& s, std::span<ui::Measurable* const>, const ui::Constraints& c) override {
                const int w = c.HasBoundedWidth() ? c.maxWidth : c.minWidth;
                const int h = c.HasBoundedHeight() ? c.maxHeight : c.minHeight;
                return s.Layout(w, h);
            }
        };

        Modifier SurfaceModifier(const Modifier& modifier, ui::ExternalSurfaceConfig config, const kiln::Function<void(AndroidExternalSurfaceHostScope&)>& onInit,
                                 rt::Key key) {
            rt::Composition* c = rt::Composition::Current();
            const bool embedded = config.embedded;
            auto& state = c->Remember<std::shared_ptr<SurfaceState>>([&] { return std::make_shared<SurfaceState>(embedded); }, {}, key);
            if (!state->initialized) {
                state->initialized = true;
                if (onInit) onInit(*state);
            }
            Modifier m = modifier.With<SurfaceNode>(SurfaceParams{ state, config });
            // Where the embedded window's accessibility tree goes.
            return state->child ? Semantics(std::move(m), [](ui::SemanticsConfiguration&) {}, true) : m;
        }

        void ExternalSurface(const Modifier& modifier, ui::ExternalSurfaceConfig config, const kiln::Function<void(AndroidExternalSurfaceHostScope&)>& onInit,
                             rt::Key key) {
            static const auto policy = std::make_shared<SurfaceMeasurePolicy>();
            Layout(SurfaceModifier(modifier, config, onInit, key), policy, {}, key);
        }

    }

    Modifier detail::EmbeddedSurface(const Modifier& modifier, bool isOpaque, kiln::Function<void(AndroidExternalSurfaceScope&)> onInit, rt::Key key) {
        ui::ExternalSurfaceConfig config;
        config.opaque = isOpaque;
        config.embedded = true;
        return SurfaceModifier(modifier, config, onInit, key);
    }

    void AndroidExternalSurface(const Modifier& modifier, bool isOpaque, ui::IntSize surfaceSize, AndroidExternalSurfaceZOrder zOrder, bool isSecure,
                                kiln::Function<void(AndroidExternalSurfaceHostScope&)> onInit, rt::Key key) {
        ui::ExternalSurfaceConfig config;
        config.fixedSize = surfaceSize;
        config.opaque = isOpaque;
        config.zOrder = int(zOrder);
        config.secure = isSecure;
        ExternalSurface(modifier, config, onInit, key);
    }

    void AndroidEmbeddedExternalSurface(const Modifier& modifier, bool isOpaque, ui::IntSize surfaceSize, std::optional<std::array<float, 9>> transform,
                                        kiln::Function<void(AndroidExternalSurfaceScope&)> onInit, rt::Key key) {
        ui::ExternalSurfaceConfig config;
        config.fixedSize = surfaceSize;
        config.opaque = isOpaque;
        config.embedded = true;
        config.transform = transform;
        ExternalSurface(modifier, config, onInit, key);
    }

}
