#include "kiln/foundation/Focus.h"
#include <kiln/Function.h>
#include "kiln/runtime/Saveable.h"
#include "kiln/ui/BringIntoView.h"

#include "kiln/runtime/Composition.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/Semantics.h"

namespace kiln::foundation {

    namespace {
        // Callbacks are refreshed on recomposition through a remembered box (rememberUpdatedState),
        // so the node never compares or captures stale lambdas.
        template<typename F> std::shared_ptr<F> Latest(F f) {
            auto box = std::make_shared<F>();
            if (auto* c = rt::Composition::Current()) box = c->Remember<std::shared_ptr<F>>([&] { return box; });
            *box = std::move(f);
            return box;
        }

        struct FocusParams {
            Focusability f; std::shared_ptr<kiln::Function<void(FocusState)>> cb;
            std::shared_ptr<MutableInteractionSource> source;
            std::shared_ptr<ui::PinnableContainer> pin;   // LocalPinnableContainer where it was composed
            bool operator==(const FocusParams& o) const { return f == o.f && cb == o.cb && source == o.source && pin == o.pin; }
        };
        struct FocusNode final : FocusTargetNode, ui::SemanticsModifier {
            FocusParams params;
            explicit FocusNode(FocusParams p) : params(std::move(p)) { Apply(); }
            // FocusableNode.applySemantics: focused state and the requestFocus action.
            ui::SemanticsModifier* AsSemantics() override { return this; }
            // None when disabled: Modifier.focusable(enabled = false) is no modifier at all.
            void ApplySemantics(ui::SemanticsConfiguration& c) override {
                if (params.f == Focusability::Never) return;
                c.focused = IsFocused(State());
                c.requestFocus = [this] { return RequestFocus(); };
            }
            void EndFocusInteraction() {
                if (focusInteraction && focusSource) focusSource->End(Interaction::Kind::Focus, focusInteraction);
                focusInteraction = 0;
                focusSource = nullptr;
            }
            void StartFocusInteraction() {
                if (focusInteraction || !params.source) return;
                focusSource = params.source;
                focusInteraction = focusSource->Start(Interaction::Kind::Focus);
            }
            void OnParamsChanged() {
                // Another source while focused: it shows there.
                if (focusSource != params.source && IsFocused(State())) { EndFocusInteraction(); StartFocusInteraction(); }
                // A new container while focused: move the pin over.
                if (pinned && pinned != params.pin) { pinned->Release(); pinned = nullptr; if (IsFocused(State()) && params.pin) { pinned = params.pin; pinned->Pin(); } }
                Apply();
            }
            std::uint64_t focusInteraction = 0;
            std::shared_ptr<MutableInteractionSource> focusSource;   // where it was started
            std::shared_ptr<ui::PinnableContainer> pinned;
            void Apply() {
                focusability = params.f;
                auto cb = params.cb;
                onFocusChange = [this, cb](FocusState, FocusState now) {
                    // FocusableNode: FocusInteraction.Focus / Unfocus on the source.
                    if (IsFocused(now)) StartFocusInteraction();
                    else EndFocusInteraction();
                    // FocusableNode: focused content pins its lazy item (it stays composed when
                    // scrolled away) and asks its scroll containers to show it.
                    if (IsFocused(now) && !pinned && params.pin) { pinned = params.pin; pinned->Pin(); }
                    else if (!IsFocused(now) && pinned) { pinned->Release(); pinned = nullptr; }
                    if (IsFocused(now) && Owner()) ui::BringIntoView(*Owner(), std::nullopt, this);
                    if (cb && *cb) (*cb)(now);
                };
            }
            void OnDetach() override {
                EndFocusInteraction();
                if (pinned) { pinned->Release(); pinned = nullptr; }
                FocusTargetNode::OnDetach();
            }
        };

        struct EventParams {
            std::shared_ptr<kiln::Function<void(FocusState)>> cb;
            bool operator==(const EventParams& o) const { return cb == o.cb; }
        };
        struct EventNode final : ModifierNode, FocusEventModifier {
            EventParams params;
            std::optional<FocusState> last;
            explicit EventNode(EventParams p) : params(std::move(p)) {}
            void OnParamsChanged() {}
            FocusEventModifier* AsFocusEvent() override { return this; }
            void OnFocusEvent(FocusState s) override {
                if (last == s) return;                      // FocusChangedModifier dedupes
                last = s;
                if (params.cb && *params.cb) (*params.cb)(s);
            }
        };

        struct RequesterParams { FocusRequester* r; bool operator==(const RequesterParams&) const = default; };
        // FocusRequesterModifierNode: not a target itself; the requester reaches the targets
        // right below it.
        struct RequesterNode final : ModifierNode {
            RequesterParams params;
            explicit RequesterNode(RequesterParams p) : params(p) {}
            void OnParamsChanged() {}
            bool MovesTo(const RequesterParams& next) const { return next.r != params.r; }
            std::weak_ptr<const char> alive;
            void OnAttach() override { alive = params.r->AliveToken(); params.r->Add(this); }
            void OnDetach() override { if (!alive.expired()) params.r->Remove(this); }
        };

        struct RestorerParams {
            FocusRequester* fallback;
            rt::SaveableStateRegistry* registry;   // LocalSaveableStateRegistry where it was composed
            bool operator==(const RestorerParams&) const = default;
        };
        // FocusRestorerNode: not a target itself. The group after it saves its focused child on exit
        // and restores it on enter. The child is remembered by its composite key hash, also in the
        // saveable registry ("pfc" + the group's hash), so it survives recreation.
        struct RestorerNode final : ModifierNode, ui::FocusPropertiesModifier {
            RestorerParams params;
            std::uint64_t providerId = 0;
            std::string providerKey;
            std::weak_ptr<const char> registryAlive;
            explicit RestorerNode(RestorerParams p) : params(p) {}
            void OnParamsChanged() {}
            void OnDetach() override { Unregister(); }
            FocusPropertiesModifier* AsFocusProperties() override { return this; }
            static std::string KeyOf(const FocusTargetNode& t) { return "pfc" + std::to_string(t.Owner() ? t.Owner()->CompositeKeyHash() : 0); }
            void Unregister() {
                if (providerId && params.registry && !registryAlive.expired()) params.registry->Unregister(providerKey, providerId);
                providerId = 0;
            }
            void Save() {
                for (FocusTargetNode* t : ui::FocusTargetsBelow(*this)) {
                    if (!t->SaveFocusedChild()) continue;
                    Unregister();
                    if (params.registry) {
                        providerKey = KeyOf(*t);
                        registryAlive = params.registry->AliveToken();
                        providerId = params.registry->RegisterProvider(providerKey, [hash = *t->savedFocusedChild] { return rt::SavedValue(std::int64_t(hash)); });
                    }
                    return;
                }
            }
            bool Restore() {
                for (FocusTargetNode* t : ui::FocusTargetsBelow(*this)) {
                    // After recreation the hash comes back from the registry.
                    if (!t->savedFocusedChild && params.registry)
                        if (auto v = params.registry->ConsumeRestored(KeyOf(*t)))
                            if (auto* i = std::get_if<std::int64_t>(&v->v)) t->savedFocusedChild = std::uint64_t(*i);
                    if (t->RestoreFocusedChild()) return true;
                }
                return false;
            }
            void ApplyFocusProperties(ui::FocusProperties& p) override {
                p.onExit = [this](FocusEnterExitScope&) { Save(); };
                p.onEnter = [this](FocusEnterExitScope& scope) {
                    // Restoring requests focus, which redirects the change; otherwise the fallback.
                    if (!Restore() && params.fallback) {
                        if (params.fallback == ui::FocusProperties::Cancel()) scope.CancelFocusChange();
                        else params.fallback->RequestFocus();
                    }
                };
            }
        };

        struct GroupParams { bool operator==(const GroupParams&) const = default; };
        struct GroupNode final : FocusTargetNode {
            GroupParams params;
            explicit GroupNode(GroupParams p) : params(p) { focusability = Focusability::Never; }
            void OnParamsChanged() {}
        };

        struct KeyParams {
            std::shared_ptr<kiln::Function<bool(const KeyEvent&)>> onKey, onPreview;
            bool operator==(const KeyParams& o) const { return onKey == o.onKey && onPreview == o.onPreview; }
        };
        struct KeyNode final : ModifierNode, KeyInputModifier {
            KeyParams params;
            explicit KeyNode(KeyParams p) : params(std::move(p)) {}
            void OnParamsChanged() {}
            KeyInputModifier* AsKeyInput() override { return this; }
            bool OnPreKeyEvent(const KeyEvent& e) override { return params.onPreview && *params.onPreview && (*params.onPreview)(e); }
            bool OnKeyEvent(const KeyEvent& e) override { return params.onKey && *params.onKey && (*params.onKey)(e); }
        };

        struct SoftKeyNode final : ModifierNode, SoftKeyboardInterceptionModifier {
            KeyParams params;
            explicit SoftKeyNode(KeyParams p) : params(std::move(p)) {}
            void OnParamsChanged() {}
            SoftKeyboardInterceptionModifier* AsSoftKeyboardInterception() override { return this; }
            bool OnPreInterceptKeyBeforeSoftKeyboard(const KeyEvent& e) override { return params.onPreview && *params.onPreview && (*params.onPreview)(e); }
            bool OnInterceptKeyBeforeSoftKeyboard(const KeyEvent& e) override { return params.onKey && *params.onKey && (*params.onKey)(e); }
        };

        struct RotaryParams {
            std::shared_ptr<kiln::Function<bool(const RotaryScrollEvent&)>> on, onPre;
            bool operator==(const RotaryParams& o) const { return on == o.on && onPre == o.onPre; }
        };
        struct RotaryNode final : ModifierNode, RotaryInputModifier {
            RotaryParams params;
            explicit RotaryNode(RotaryParams p) : params(std::move(p)) {}
            void OnParamsChanged() {}
            RotaryInputModifier* AsRotaryInput() override { return this; }
            bool OnPreRotaryScrollEvent(const RotaryScrollEvent& e) override { return params.onPre && *params.onPre && (*params.onPre)(e); }
            bool OnRotaryScrollEvent(const RotaryScrollEvent& e) override { return params.on && *params.on && (*params.on)(e); }
        };
    }

    namespace {
        struct BarrierParams { bool operator==(const BarrierParams&) const { return true; } };
        // InteractionBarrierNode: registers with the owner while attached; an empty pointer
        // handler, like Compose's.
        struct BarrierNode final : ModifierNode, PointerInputModifier, SemanticsModifier {
            SemanticsModifier* AsSemantics() override { return this; }
            void ApplySemantics(SemanticsConfiguration&) override {}
            BarrierParams params;
            ui::Owner* owner = nullptr;
            explicit BarrierNode(BarrierParams p) : params(p) {}
            void OnParamsChanged() {}
            PointerInputModifier* AsPointerInput() override { return this; }
            void OnPointerEvent(PointerEvent&, PointerEventPass, IntSize) override {}
            void OnCancelPointerInput() override {}
            void OnAttach() override {
                owner = Owner() ? Owner()->GetOwner() : nullptr;
                if (owner) owner->RegisterInteractionBarrier(this);
            }
            void OnDetach() override {
                if (owner) owner->UnregisterInteractionBarrier(this);
                owner = nullptr;
            }
        };
    }

    Modifier InteractionBarrier(Modifier m, bool enabled) { return enabled ? m.With<BarrierNode>(BarrierParams{}) : m; }

    namespace {
        struct UserInteractionNode final : ModifierNode, SemanticsModifier {
            bool params;
            bool disabled = false;
            explicit UserInteractionNode(bool enabled) : params(enabled) {}
            SemanticsModifier* AsSemantics() override { return this; }
            bool IsImportantForBounds() const override { return false; }
            void ApplySemantics(SemanticsConfiguration&) override {}
            void SetDisabled(bool value) {
                if (value == disabled) return;
                disabled = value;
                Owner()->ChangeDisabledInteractionCount(value ? 1 : -1);
            }
            void OnParamsChanged() { if (IsAttached()) SetDisabled(!params); }
            void OnAttach() override { SetDisabled(!params); }
            void OnDetach() override { SetDisabled(false); }
        };
    }

    Modifier EnableUserInteraction(Modifier m, bool enabled) { return m.With<UserInteractionNode>(enabled); }

    Modifier OnInterceptKeyBeforeSoftKeyboard(Modifier m, kiln::Function<bool(const KeyEvent&)> onKey, kiln::Function<bool(const KeyEvent&)> onPre) {
        return m.With<SoftKeyNode>(KeyParams{ Latest(std::move(onKey)), Latest(std::move(onPre)) });
    }
    Modifier OnRotaryScrollEvent(Modifier m, kiln::Function<bool(const RotaryScrollEvent&)> on, kiln::Function<bool(const RotaryScrollEvent&)> onPre) {
        return m.With<RotaryNode>(RotaryParams{ Latest(std::move(on)), Latest(std::move(onPre)) });
    }

    Modifier Focusable(Modifier m, Focusability f, kiln::Function<void(FocusState)> cb, std::shared_ptr<MutableInteractionSource> source) {
        auto* c = rt::Composition::Current();
        auto pin = c ? c->Read(ui::LocalPinnableContainer) : nullptr;
        return m.With<FocusNode>(FocusParams{ f, Latest(std::move(cb)), std::move(source), std::move(pin) });
    }
    namespace {
        struct PropsParams {
            std::shared_ptr<kiln::Function<void(ui::FocusProperties&)>> fn;
            bool operator==(const PropsParams& o) const { return fn == o.fn; }
        };
        struct PropsNode final : ModifierNode, ui::FocusPropertiesModifier {
            PropsParams params;
            explicit PropsNode(PropsParams p) : params(std::move(p)) {}
            void OnParamsChanged() {}
            ui::FocusPropertiesModifier* AsFocusProperties() override { return this; }
            void ApplyFocusProperties(ui::FocusProperties& p) override { if (params.fn && *params.fn) (*params.fn)(p); }
        };
    }

    Modifier FocusPropertiesMod(Modifier m, kiln::Function<void(ui::FocusProperties&)> fn) {
        return m.With<PropsNode>(PropsParams{ Latest(std::move(fn)) });
    }

    Modifier OnFocusChanged(Modifier m, kiln::Function<void(FocusState)> cb) {
        return m.With<EventNode>(EventParams{ Latest(std::move(cb)) });
    }
    Modifier FocusRequesterModifier(Modifier m, FocusRequester& r) {
        return m.With<RequesterNode>(RequesterParams{ &r });
    }
    Modifier FocusGroup(Modifier m) { return m.With<GroupNode>(GroupParams{}); }
    Modifier FocusRestorer(Modifier m, FocusRequester* fallback) {
        rt::SaveableStateRegistry* registry = nullptr;
        if (auto* c = rt::Composition::Current()) registry = c->Read(rt::LocalSaveableStateRegistry);
        return m.With<RestorerNode>(RestorerParams{ fallback, registry });
    }
    Modifier OnKeyEvent(Modifier m, kiln::Function<bool(const KeyEvent&)> onKey, kiln::Function<bool(const KeyEvent&)> onPreview) {
        return m.With<KeyNode>(KeyParams{ Latest(std::move(onKey)), Latest(std::move(onPreview)) });
    }

}
