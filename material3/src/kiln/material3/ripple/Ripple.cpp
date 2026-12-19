#include "kiln/material3/ripple/Ripple.h"
#include "kiln/foundation/Border.h"

#include "kiln/animation/Animatable.h"
#include "kiln/graphics/Path.h"
#include "kiln/graphics/Shape.h"
#include "kiln/material3/ripple/RippleHost.h"
#include "kiln/runtime/Task.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <variant>

namespace kiln::material3::ripple {

    using foundation::Interaction;
    using ui::Color;
    using ui::Dp;
    using ui::Offset;
    using ui::Rect;
    using ui::Size;

    float RippleEndRadius(const ui::Density& density, bool bounded, Size size) {
        const float radiusCoveringBounds = std::hypot(size.width, size.height) / 2.0f;
        return bounded ? radiusCoveringBounds + density.ToPx(Dp(10)) : radiusCoveringBounds;
    }

    namespace {
        // BorderRenderer.drawInsetBorder: a border moved in from the outline by `inset`, both whole
        // pixels. Widths and insets are read every draw, so the ring animates them.
        void DrawInsetBorder(foundation::BorderRenderer& border, ui::DrawScope& s, Dp width, Dp inset, Color color, const gfx::Outline& outline) {
            const gfx::Brush brush = gfx::Brush::SolidColor(color);
            const float insetPx = inset.Specified() ? std::ceil(s.ToPx(inset)) : 0.0f;
            if (insetPx <= 0) {
                border.DrawBorder(s, width, brush, outline);
                return;
            }
            if (!width.Specified()) return;
            const float widthPx = width.value == 0 ? 1.0f : std::ceil(s.ToPx(width));
            if (widthPx <= 0) return;
            // In a layer: one as wide as both, then its outer part cleared. DrawBorder rounds up to
            // whole pixels, so half of one less is safe from what dp and back loses.
            const Size size = s.GetSize();
            const gfx::Stroke outer{ insetPx * 2 };
            s.BeginLayer({ 0, 0, std::ceil(size.width), std::ceil(size.height) }, 1);
            border.DrawBorder(s, s.ToDp(widthPx + insetPx - 0.5f), brush, outline);
            s.SetBlendMode(gfx::BlendMode::Clear);
            s.DrawPath(outline.ToPath(), color, &outer);
            s.EndLayer();
        }

        anim::SpecPtr DefaultTweenSpec() { return anim::Tween(15, 0, anim::Linear()); }
        anim::SpecPtr IncomingSpec(Interaction::Kind k) {
            if (k == Interaction::Kind::Focus || k == Interaction::Kind::Drag) return anim::Tween(45, 0, anim::Linear());
            return DefaultTweenSpec();
        }
        anim::SpecPtr OutgoingSpec(std::optional<Interaction::Kind> k) {
            if (k == Interaction::Kind::Drag) return anim::Tween(150, 0, anim::Linear());
            return DefaultTweenSpec();
        }

        struct RippleParams {
            std::shared_ptr<foundation::MutableInteractionSource> source;
            RippleNodeConfiguration config;
            // The configuration holds colour producers that read the theme: always update.
            bool operator==(const RippleParams&) const { return false; }
        };

        // RippleNode with AndroidRippleNode's press handling.
        struct RippleNode final : ui::ModifierNode, ui::DrawModifier, RippleHostKey {
            RippleParams params;
            explicit RippleNode(RippleParams p) : params(std::move(p)) {}
            ui::DrawModifier* AsDraw() override { return this; }

            std::shared_ptr<foundation::MutableInteractionSource> subscribed;
            std::uint64_t token = 0;
            bool hasValidSize = false;
            Size rippleSize;
            float targetRadius = 0;
            std::vector<Interaction> pendingInteractions;
            anim::Animatable animatedAlpha{ 0.0f }, animatedFocusRing{ 0.0f };
            rt::Job alphaJob, ringJob;
            struct Entry { Interaction::Kind kind; std::uint64_t id; };
            std::vector<Entry> interactions;
            std::optional<Entry> currentInteraction;
            bool isFocused = false;
            foundation::BorderRenderer border;
            std::shared_ptr<RippleContainer> rippleContainer;
            RippleHostView* rippleHostView = nullptr;

            void OnParamsChanged() {
                if (Owner() && params.source != subscribed) {
                    Unsubscribe();
                    Subscribe();
                }
                if (hasValidSize) UpdateTargetRadius();
                InvalidateDraw();
            }
            void OnAttach() override { Subscribe(); }
            void OnDetach() override {
                if (rippleContainer) rippleContainer->DisposeRippleIfNeeded(*this);
                Unsubscribe();
                alphaJob.Cancel();
                ringJob.Cancel();
                hasValidSize = false;
                rippleSize = {};
                targetRadius = 0;
                pendingInteractions.clear();
            }
            ~RippleNode() override {
                dying = true;
                if (rippleContainer) rippleContainer->DisposeRippleIfNeeded(*this);
                Unsubscribe();
            }
            void OnResetRippleHostView() override {
                rippleHostView = nullptr;
                if (!dying) InvalidateDraw();
            }

            void Subscribe() {
                if (!params.source) return;
                subscribed = params.source;
                token = subscribed->Subscribe([this](const Interaction& i) { OnInteraction(i); });
            }
            void Unsubscribe() {
                if (subscribed) subscribed->Unsubscribe(token);
                subscribed.reset();
            }

            ui::Density density;   // the last draw's
            bool dying = false;
            void UpdateTargetRadius() {
                const auto& c = params.config;
                targetRadius = c.radius.Specified() ? density.ToPx(c.radius) : RippleEndRadius(density, c.isBounded, rippleSize);
            }

            float PressAlpha() const { return params.config.press.enabled ? params.config.press.alpha : 0.0f; }
            Color RippleColor() const { return params.config.color ? params.config.color() : Color(0xff000000); }

            void OnInteraction(const Interaction& interaction) {
                const bool wasFocused = isFocused;
                const bool removal = interaction.phase != Interaction::Phase::Start;
                if (interaction.kind == Interaction::Kind::Press) {
                    if (hasValidSize) HandlePressInteraction(interaction);
                    else pendingInteractions.push_back(interaction);   // until there is a size
                }
                auto remove = [&](std::uint64_t id) { std::erase_if(interactions, [id](const Entry& e) { return e.id == id; }); };
                switch (interaction.kind) {
                    case Interaction::Kind::Hover:
                    case Interaction::Kind::Drag:
                        if (removal) remove(interaction.id);
                        else interactions.push_back({ interaction.kind, interaction.id });
                        break;
                    case Interaction::Kind::Focus:
                        if (removal) {
                            remove(interaction.id);
                            if (std::none_of(interactions.begin(), interactions.end(), [](const Entry& e) { return e.kind == Interaction::Kind::Focus; }))
                                isFocused = false;
                        } else {
                            interactions.push_back({ interaction.kind, interaction.id });
                            isFocused = true;
                        }
                        break;
                    default: return;
                }
                // The most recent interaction that has a state layer is the one shown: a focus ring,
                // say, leaves the hover under it.
                const auto& config = params.config;
                std::optional<Entry> newInteraction;
                float target = 0;
                for (auto it = interactions.rbegin(); it != interactions.rend() && !newInteraction; ++it)
                    if (const auto alpha = StateLayerAlpha(it->kind)) { newInteraction = *it; target = *alpha; }
                const bool changed = newInteraction.has_value() != currentInteraction.has_value() ||
                                     (newInteraction && newInteraction->id != currentInteraction->id);
                if (changed) {
                    if (newInteraction) AnimateAlpha(target, IncomingSpec(newInteraction->kind));
                    else AnimateAlpha(0, OutgoingSpec(std::optional(currentInteraction->kind)));
                    currentInteraction = newInteraction;
                }
                if (interaction.kind != Interaction::Kind::Focus) return;
                if (config.focus.kind == RippleNodeConfiguration::Focus::Kind::InsetRing) {
                    // Only when the focused state changed.
                    if (wasFocused != isFocused) {
                        anim::SpecPtr spec = isFocused ? config.focus.ring.focusingAnimationSpec : config.focus.ring.unfocusingAnimationSpec;
                        ringJob = rt::Launch(rt::Dispatcher::Main(), [](anim::Animatable* a, float t, anim::SpecPtr spec) -> rt::Task<> {
                            co_await a->AnimateTo(t, spec ? spec : anim::Spring());
                        }(&animatedFocusRing, isFocused ? 1.0f : 0.0f, std::move(spec)));
                    }
                } else {
                    ringJob.Cancel();
                    animatedFocusRing.SnapTo(0.0f);
                }
            }

            // Nothing for an interaction this configuration shows no state layer for.
            std::optional<float> StateLayerAlpha(Interaction::Kind kind) const {
                const auto& c = params.config;
                switch (kind) {
                    case Interaction::Kind::Hover: return c.hover.enabled ? std::optional(c.hover.alpha) : std::nullopt;
                    case Interaction::Kind::Drag: return c.drag.enabled ? std::optional(c.drag.alpha) : std::nullopt;
                    case Interaction::Kind::Focus:
                        return c.focus.kind == RippleNodeConfiguration::Focus::Kind::Opacity ? std::optional(c.focus.alpha) : std::nullopt;
                    default: return std::nullopt;
                }
            }

            void AnimateAlpha(float target, anim::SpecPtr spec) {
                alphaJob = rt::Launch(rt::Dispatcher::Main(), [](anim::Animatable* a, float t, anim::SpecPtr spec) -> rt::Task<> {
                    co_await a->AnimateTo(t, std::move(spec));
                }(&animatedAlpha, target, std::move(spec)));
            }

            void HandlePressInteraction(const Interaction& press) {
                if (press.phase == Interaction::Phase::Start) AddRipple(press);
                else if (rippleHostView) rippleHostView->RemoveRipple();
            }

            void AddRipple(const Interaction& press) {
                if (!rippleContainer) rippleContainer = RippleContainer::For(Owner() ? static_cast<const void*>(Owner()->GetOwner()) : nullptr);
                RippleHostView& host = rippleContainer->GetRippleHostView(*this);
                std::weak_ptr<const char> alive = AliveToken();
                host.AddRipple(press.position, params.config.isBounded, rippleSize, int(std::lround(targetRadius)), RippleColor(), PressAlpha(),
                               [this, alive] { if (!alive.expired()) InvalidateDraw(); });
                rippleHostView = &host;
                InvalidateDraw();
            }

            void Draw(ui::ContentDrawScope& s) override {
                const Size size = s.GetSize();
                // onRemeasured: the size the ripple fills, then any presses waiting for it.
                if (!hasValidSize || !(size == rippleSize) || density != static_cast<const ui::Density&>(s)) {
                    density = s;
                    hasValidSize = true;
                    rippleSize = size;
                    UpdateTargetRadius();
                    auto pending = std::move(pendingInteractions);
                    pendingInteractions.clear();
                    for (const auto& p : pending) HandlePressInteraction(p);
                }
                s.DrawContent();
                // drawRipples. Colour and alpha changes reach only ripples started after them.
                if (rippleHostView) {
                    rippleHostView->SetRippleProperties(rippleSize, int(std::lround(targetRadius)), RippleColor(), PressAlpha());
                    rippleHostView->Draw(s);
                }
                DrawStateLayers(s);
            }

            void DrawStateLayers(ui::ContentDrawScope& s) {
                const auto& config = params.config;
                const float alpha = animatedAlpha.Float();   // reading it redraws as it animates
                if (alpha > 0) {
                    const Size size = s.GetSize();
                    const Offset center{ size.width / 2, size.height / 2 };
                    s.Save();
                    if (config.isBounded) s.ClipRect({ 0, 0, size.width, size.height });
                    // color.copy(alpha = alpha): the alpha unquantised.
                    s.MultiplyAlpha(alpha);
                    s.DrawRoundRect(RippleColor().WithAlpha(1), { center.x - targetRadius, center.y - targetRadius },
                                    { 2 * targetRadius, 2 * targetRadius }, targetRadius);
                    s.Restore();
                }
                const float ring = animatedFocusRing.Float();
                if (ring > 0 && config.focus.kind == RippleNodeConfiguration::Focus::Kind::InsetRing && config.focus.ring.shape) {
                    const auto& r = config.focus.ring;
                    const gfx::Outline outline = r.shape->CreateOutline(s.GetSize(), s.Direction(), s);
                    DrawInsetBorder(border, s, Dp(r.innerStrokeWidth.value * ring), Dp(r.innerStrokeInset.value * ring),
                               r.innerStrokeColor ? r.innerStrokeColor() : Color(0xff000000), outline);
                    DrawInsetBorder(border, s, Dp(r.outerStrokeWidth.value * ring), Dp(r.outerStrokeInset.value * ring),
                               r.outerStrokeColor ? r.outerStrokeColor() : Color(0xff000000), outline);
                }
            }
        };
    }

    ui::Modifier RippleModifier(ui::Modifier m, std::shared_ptr<foundation::MutableInteractionSource> source,
                                RippleNodeConfiguration configuration) {
        return m.With<RippleNode>(RippleParams{ std::move(source), std::move(configuration) });
    }

}
