#include "kiln/foundation/CallbackState.h"

#include "kiln/runtime/SnapshotFlow.h"

namespace kiln::foundation {

    DerivedNumber& RememberDerivedNumber(rt::Key input, kiln::Function<std::int64_t()> compute, rt::Key key) {
        return rt::Composition::Current()->RememberNew<DerivedNumber>(rt::Keys(input.value), key, std::move(compute));
    }

    void OnNumberChange(rt::Key input, kiln::Function<std::int64_t()> read, kiln::Function<void(std::int64_t)> changed, rt::Key key) {
        rt::Composition::Current()->LaunchedEffect(rt::Keys(input.value), [read = std::move(read), changed = std::move(changed)] {
            return rt::SnapshotFlow<std::int64_t>(read).Collect([changed](const std::int64_t& v) { changed(v); });
        }, key);
    }

    void Untracked(kiln::Function<void()> block) { rt::Observation::Untracked(block); }

    MovableContent::MovableContent(kiln::Function<void()> content) : m_Content(rt::MovableContentOf<>(std::move(content))) {}
    void MovableContent::Show() const { m_Content(); }
    MovableContent& RememberMovableContent(kiln::Function<void()> content, rt::Key key) {
        return rt::Composition::Current()->RememberNew<MovableContent>({}, key, std::move(content));
    }

    void SavedSections::Section(const std::string& name, kiln::Function<void()> content) { rt::SaveableStateProvider(m_Holder, name, std::move(content)); }
    void SavedSections::Forget(const std::string& name) { m_Holder.RemoveState(name); }
    SavedSections& RememberSavedSections(rt::Key key) {
        return rt::Composition::Current()->RememberNew<SavedSections>({}, key, rt::RememberSaveableStateHolder(key));
    }

    std::optional<std::string> RememberSavedText(kiln::Function<std::string()> save, rt::Key key) {
        struct Kept {
            std::optional<std::string> restored;
            std::shared_ptr<kiln::Function<std::string()>> save;
        };
        // Holds nothing until it is saved: rememberSaveable's own value is what came back.
        auto latest = rt::Composition::Current()->Remember<std::shared_ptr<kiln::Function<std::string()>>>(
            [] { return std::make_shared<kiln::Function<std::string()>>(); }, {}, key);
        *latest = std::move(save);
        return rt::RememberSaveable<Kept>([latest] { return Kept{ std::nullopt, latest }; }, rt::Saver<Kept>{
            [](const Kept& k) { return rt::SavedValue((*k.save)()); },
            [latest](const rt::SavedValue& s) -> std::optional<Kept> {
                const auto* text = std::get_if<std::string>(&s.v);
                return text ? std::optional(Kept{ *text, latest }) : std::nullopt;
            } }, {}, key).restored;
    }

}
