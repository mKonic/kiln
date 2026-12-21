#include "kiln/foundation/CallbackLifecycle.h"

#include "kiln/lifecycle/LifecycleCompose.h"
#include "kiln/lifecycle/ViewModelCompose.h"

#include <stdexcept>

namespace kiln::foundation {

    namespace {
        class Held final : public lifecycle::ViewModel {
        public:
            Held(std::shared_ptr<lifecycle::SavedStateHandle> h, const kiln::Function<std::int64_t(SavedTexts&)>& make, kiln::Function<void(std::int64_t)> clear)
                : m_Saved(std::move(h)), m_Clear(std::move(clear)), value(make(m_Saved)) {}
        private:
            void OnCleared() override { if (m_Clear) m_Clear(value); }
            SavedTexts m_Saved;
            kiln::Function<void(std::int64_t)> m_Clear;
        public:
            const std::int64_t value;
        };
    }

    std::optional<std::string> SavedTexts::Get(const std::string& name) const {
        const auto& v = m_Handle->GetStateFlow(name, {}).Get();
        const auto* s = std::get_if<std::string>(&v.v);
        return s ? std::optional(*s) : std::nullopt;
    }
    void SavedTexts::Set(const std::string& name, const std::string& value) { m_Handle->Set(name, value); }
    void SavedTexts::Remove(const std::string& name) { m_Handle->Set(name, {}); }

    std::int64_t RememberViewModel(const std::string& name, kiln::Function<std::int64_t(SavedTexts&)> make, kiln::Function<void(std::int64_t)> clear) {
        return lifecycle::ViewModelOf<Held>([&](const lifecycle::CreationExtras& extras) {
            return std::make_shared<Held>(lifecycle::CreateSavedStateHandle(extras), make, std::move(clear));
        }, nullptr, name)->value;
    }

    LifecycleState CurrentLifecycleState() {
        return LifecycleState(lifecycle::CurrentStateAsState(lifecycle::CurrentLifecycleOwner()->GetLifecycle()).Get());
    }
    void OnLifecycleEvent(LifecycleEvent event, kiln::Function<void()> onEvent, rt::Key key) {
        lifecycle::LifecycleEventEffect(event == LifecycleEvent::OnAny ? lifecycle::Event::OnAny : lifecycle::Event(event), std::move(onEvent), nullptr, key);
    }
    void WhileStarted(rt::Key input, kiln::Function<void()> start, kiln::Function<void()> stop, rt::Key key) {
        lifecycle::LifecycleStartEffect(rt::Keys(input.value), [start = std::move(start), stop = std::move(stop)](lifecycle::LifecycleStartStopEffectScope& s) {
            if (start) start();
            return s.OnStopOrDispose([stop](lifecycle::LifecycleOwner&) { if (stop) stop(); });
        }, nullptr, key);
    }
    void WhileResumed(rt::Key input, kiln::Function<void()> start, kiln::Function<void()> stop, rt::Key key) {
        lifecycle::LifecycleResumeEffect(rt::Keys(input.value), [start = std::move(start), stop = std::move(stop)](lifecycle::LifecycleResumePauseEffectScope& s) {
            if (start) start();
            return s.OnPauseOrDispose([stop](lifecycle::LifecycleOwner&) { if (stop) stop(); });
        }, nullptr, key);
    }

}
