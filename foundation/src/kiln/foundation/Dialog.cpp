#include "kiln/foundation/Dialog.h"
#include <kiln/Function.h>

#include "kiln/foundation/Back.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/Locals.h"

#include <algorithm>
#include <cmath>

namespace kiln::foundation {

    namespace {
        // DialogLayout: the children at the origin, as big as the biggest (the constraints'
        // minimum without any).
        struct DialogLayoutPolicy final : MeasurePolicy {
            MeasureResult Measure(MeasureScope& s, std::span<Measurable* const> ch, const Constraints& c) override {
                std::vector<Placeable*> ps;
                int w = 0, h = 0;
                for (Measurable* m : ch) {
                    Placeable& p = m->Measure(c);
                    w = std::max(w, p.Width());
                    h = std::max(h, p.Height());
                    ps.push_back(&p);
                }
                if (ch.empty()) { w = c.minWidth; h = c.minHeight; }
                return s.Layout(w, h, [ps](PlacementScope& place) { for (Placeable* p : ps) place.PlaceRelative(*p, 0, 0); });
            }
        };

        // In the owner's own window (DialogHost::inWindow): as wide as Android makes one at most, unless the
        // dialog says otherwise.
        struct InWindowPolicy final : MeasurePolicy {
            bool defaultWidth = true;
            MeasureResult Measure(MeasureScope& s, std::span<Measurable* const> ch, const Constraints& c) override {
                constexpr Dp kPreferredWidth(320);   // config_prefDialogWidth
                Constraints inner = c;
                if (defaultWidth) inner.maxWidth = std::max(c.minWidth, std::min(c.maxWidth, s.RoundToPx(kPreferredWidth)));
                return DialogLayoutPolicy().Measure(s, ch, inner);
            }
        };
        struct CentredInWindow final : ui::PopupPositionProvider {
            ui::IntOffset CalculatePosition(ui::IntRect, ui::IntSize window, LayoutDirection, ui::IntSize content) const override {
                return { (window.width - content.width) / 2, (window.height - content.height) / 2 };
            }
        };
        constexpr float kDimAmount = 0.6f;   // the theme's backgroundDimAmount

        // DialogWrapper: the content's owner and composition, and the platform window; or, in the window of the
        // owner it was opened from, its layer there.
        struct DialogState {
            ui::Owner* const host;   // that owner; null for a window of its own
            std::unique_ptr<ui::LayoutNode> holder;
            std::shared_ptr<InWindowPolicy> holderPolicy;
            ui::PopupLayer layer;

            std::unique_ptr<ui::Owner> owner = std::make_unique<ui::Owner>();
            std::unique_ptr<rt::Composition> composition;
            std::unique_ptr<ui::PlatformDialog> window;
            kiln::Function<void()> onDismissRequest;
            DialogProperties properties;
            bool edgeToEdge = false;
            // Holds the content's frames until the window shows (PlatformDialog::WhenShown).
            std::shared_ptr<rt::FrameGate> gate = std::make_shared<rt::FrameGate>();

            struct WindowInfoImpl final : ui::WindowInfo {
                const DialogState* s = nullptr;
                bool IsWindowFocused() const override {
                    if (s->host) return s->host->IsWindowFocused() && s->host->TopFocusablePopup() == &s->layer;
                    return s->owner->IsContentWindowFocused();
                }
                ui::IntSize ContainerSize() const override { return s->Shown().ObservedWindowSize(); }
                ui::DpSize ContainerDpSize() const override { return s->Shown().ObservedDensity().ToDpSize(ui::ToSize(ContainerSize())); }
            } windowInfo;
            struct WindowImpl final : ui::Window {
                DialogState* s = nullptr;
                bool IsFlagSecure() const override { return s->owner->FlagSecure(); }
                void SetFlagSecure(bool secure) override { s->owner->SetFlagSecure(secure); }
            } windowImpl;

            ui::Owner& Shown() const { return host ? *host : *owner; }

            explicit DialogState(ui::Owner* inWindowOf) : host(inWindowOf) {
                windowInfo.s = this;
                windowImpl.s = this;
                if (host) {
                    holder = std::make_unique<ui::LayoutNode>();
                    holderPolicy = std::make_shared<InWindowPolicy>();
                    holder->SetMeasurePolicy(holderPolicy);
                    layer.node = holder.get();
                    layer.anchorBounds = [] { return std::optional(ui::IntRect{}); };
                    layer.positionProvider = std::make_shared<CentredInWindow>();
                }
                composition = std::make_unique<rt::Composition>(host ? *holder : owner->Root(), rt::Dispatcher::Main());
            }
            void ShowInWindow() {
                holder->SetModifier(DrawBehind(Modifier{}, [this](ui::DrawScope& d) {
                    const float dim = std::isnan(properties.scrimAlpha) ? kDimAmount : std::clamp(properties.scrimAlpha, 0.f, 1.f);
                    if (!layer.bounds || dim == 0) return;
                    const ui::IntSize w = host->WindowSize();
                    d.DrawRect(Color(std::uint32_t(dim * 255 + 0.5f) << 24), { -float(layer.bounds->left), -float(layer.bounds->top) },
                               { float(w.width), float(w.height) });
                }));
                host->AddPopup(&layer);
            }
            void HideInWindow() { host->RemovePopup(&layer); }
            // A dialog with its own answer to Back gets it from the back callback.
            void UpdateInWindow(bool ownBack, LayoutDirection direction) {
                ui::PopupProperties p;
                p.focusable = true;
                p.dismissOnBackPress = properties.dismissOnBackPress && !ownBack;
                p.dismissOnClickOutside = properties.dismissOnClickOutside;
                p.securePolicy = properties.securePolicy;
                p.scrimAlpha = properties.scrimAlpha;
                const bool changed = !(layer.properties == p) || layer.direction != direction || holderPolicy->defaultWidth != properties.usePlatformDefaultWidth;
                layer.properties = p;
                layer.direction = direction;
                layer.onDismissRequest = [this] { Dismiss(); };
                holderPolicy->defaultWidth = properties.usePlatformDefaultWidth;
                if (changed) holder->RequestRemeasure();
                if (changed) host->UpdatePopup(&layer);
            }
            ~DialogState() {
                if (host) HideInWindow();
                // DialogWrapper.dispose: the content goes first, while its window's hosts still
                // exist; then the window is dismissed.
                composition.reset();
                window.reset();
                owner.reset();
                holder.reset();
            }
            void Dismiss() const { if (onDismissRequest) { auto f = onDismissRequest; f(); } }
        };

        ui::DialogWindowProperties WindowProperties(const DialogProperties& p, ui::Owner* parent, const Density& d, LayoutDirection dir, bool edgeToEdge) {
            ui::DialogWindowProperties w;
            w.dismissOnBackPress = p.dismissOnBackPress;
            w.dismissOnClickOutside = p.dismissOnClickOutside;
            // setSecurePolicy: against the window the dialog was opened from.
            w.secure = ui::ShouldApplySecureFlag(p.securePolicy, parent && parent->FlagSecure());
            w.usePlatformDefaultWidth = p.usePlatformDefaultWidth;
            w.decorFitsSystemWindows = p.decorFitsSystemWindows;
            w.windowTitle = p.windowTitle;
            w.scrimAlpha = p.scrimAlpha;
            w.blurBehindRadiusPx = p.blurBehindRadius.Specified() ? d.RoundToPx(p.blurBehindRadius) : -1;
            w.backgroundBlurRadiusPx = p.backgroundBlurRadius.Specified() ? d.RoundToPx(p.backgroundBlurRadius) : -1;
            w.direction = dir;
            w.windowAnimations = p.windowAnimations && !edgeToEdge;
            w.edgeToEdge = edgeToEdge;
            return w;
        }
    }

    namespace {
        void DialogImpl(kiln::Function<void()> onDismissRequest, DialogProperties properties, kiln::Function<rt::Task<>(BackProgress&)> onBack,
                        kiln::Function<void()> content, Key key, std::shared_ptr<rt::FrameGate> gate = {}, bool edgeToEdge = false) {
        rt::Composition::Here().Child([onDismissRequest, properties, onBack, content, gate, edgeToEdge] {
            auto& c = rt::Composition::Here();
            ui::Owner* parent = c.Read(ui::LocalOwner);
            auto& state = c.Remember<std::shared_ptr<DialogState>>([parent] {
                return std::make_shared<DialogState>(parent && !parent->Dialogs().create && parent->Dialogs().inWindow ? parent : nullptr);
            });
            const LayoutDirection direction = c.Read(ui::LocalLayoutDirection);
            ui::Owner& o = *state->owner;
            if (parent && !state->host) {
                if (!(o.GetDensity() == parent->GetDensity())) o.SetDensity(parent->GetDensity());
                if (o.Text() != parent->Text()) o.SetText(parent->Text());
            }
            if (o.Direction() != direction) o.SetDirection(direction);
            const Density density = state->Shown().GetDensity();
            const bool ownBack = bool(onBack);
            rt::Scope* parentScope = c.CurrentScope();
            // Before the window is made: it opens with these, and the content's animations wait
            // for it to show.
            if (!state->window) {
                state->properties = properties;
                state->onDismissRequest = onDismissRequest;
                state->edgeToEdge = edgeToEdge;
                if (gate) state->gate = gate;
                if (parent && parent->Dialogs().create && state->composition) {
                    state->gate->held = true;
                    state->composition->SetFrameGate(state->gate);
                }
            }

            // The dialog window's own back callback (onBackPressedDispatcher.addCallback): before
            // the content's, so handlers inside the dialog go first; it holds Back while shown.
            if (onBack) PredictiveBackHandler(true, onBack);
            else BackHandler(true, [state] { if (state->properties.dismissOnBackPress) state->Dismiss(); });

            // show / dismiss.
            c.DisposableEffect(rt::Keys(state.get()), [state, parent, density, direction, ownBack] {
                if (state->host) {
                    state->UpdateInWindow(ownBack, direction);
                    state->ShowInWindow();
                }
                if (parent && parent->Dialogs().create)
                    state->window = parent->Dialogs().create(*state->owner, WindowProperties(state->properties, parent, density, direction, state->edgeToEdge),
                                                             [s = state.get()] { s->Dismiss(); });
                const auto release = [gate = std::weak_ptr<rt::FrameGate>(state->gate)] {
                    auto g = gate.lock();
                    if (!g || !g->held) return;
                    g->held = false;
                    if (auto& request = rt::Dispatcher::Main().requestFrame) request();
                };
                if (state->window) state->window->WhenShown(release);
                else release();
                // dispose: the content composition first, while the window's hosts still exist.
                return kiln::Function<void()>([state] {
                    if (state->host) state->HideInWindow();
                    state->composition.reset();
                    state->window.reset();
                });
            });

            // updateParameters, then the content.
            c.SideEffect([state, onDismissRequest, properties, parent, density, direction, parentScope, content, ownBack] {
                DialogState& s = *state;
                s.onDismissRequest = onDismissRequest;
                s.properties = properties;
                if (s.window) s.window->Update(WindowProperties(properties, parent, density, direction, s.edgeToEdge));
                if (!s.composition) return;   // disposed
                s.composition->SetParentContext(parentScope);
                // DialogLayout(Modifier.semantics { dialog() }).
                const auto layout = [content] {
                    Layout(Semantics(Modifier{}, [](ui::SemanticsConfiguration& cfg) { cfg.isDialog = true; }),
                           std::make_shared<DialogLayoutPolicy>(), content);
                };
                if (s.host) {
                    s.UpdateInWindow(ownBack, direction);
                    s.composition->SetContent([st = &s, layout] {
                        rt::Composition::Here().Provide(ui::LocalWindowInfo, static_cast<const ui::WindowInfo*>(&st->windowInfo), layout);
                    });
                    s.composition->Recompose();
                    return;
                }
                ui::Owner* owner = s.owner.get();
                s.composition->SetContent([owner, st = &s, layout] {
                    auto* cc = &rt::Composition::Here();
                    cc->Provide(ui::LocalOwner, owner, [cc, owner, st, layout] {
                    cc->Provide(ui::LocalWindowInfo, static_cast<const ui::WindowInfo*>(&st->windowInfo), [cc, owner, st, layout] {
                    cc->Provide(ui::LocalWindowInsets, &owner->Insets(), [cc, st, layout] {
                    cc->Provide(ui::LocalWindow, static_cast<ui::Window*>(&st->windowImpl), layout);
                    });
                    });
                    });
                });
                s.composition->Recompose();
            });
        }, key);
        }
    }

    void Dialog(kiln::Function<void()> onDismissRequest, DialogProperties properties, kiln::Function<void()> content, Key key) {
        DialogImpl(std::move(onDismissRequest), std::move(properties), {}, std::move(content), key);
    }
    void Dialog(kiln::Function<void()> onDismissRequest, DialogProperties properties, kiln::Function<rt::Task<>(BackProgress&)> onBack,
                kiln::Function<void()> content, Key key) {
        DialogImpl(std::move(onDismissRequest), std::move(properties), std::move(onBack), std::move(content), key);
    }
    void EdgeToEdgeDialog(kiln::Function<void()> onDismissRequest, DialogProperties properties, kiln::Function<rt::Task<>(BackProgress&)> onBack,
                          kiln::Function<void()> content, std::shared_ptr<rt::FrameGate> gate, Key key) {
        properties.usePlatformDefaultWidth = false;
        properties.decorFitsSystemWindows = false;
        properties.scrimAlpha = 0;
        DialogImpl(std::move(onDismissRequest), std::move(properties), std::move(onBack), std::move(content), key, std::move(gate), true);
    }

}
