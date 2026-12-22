#pragma once

// State read and kept through callbacks and values, for languages without C++'s templates and coroutines
// (the C API, kiln++ and Rust). C++ apps use rt::Derived, rt::SnapshotFlow, rt::MovableContentOf,
// rt::RememberSaveable and rt::SaveableStateHolder.

#include <kiln/Function.h>

#include "kiln/LongLived.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/Saveable.h"
#include "kiln/runtime/State.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace kiln::foundation {

    // derivedStateOf: a number made from states. Content that reads it runs again when the number changes,
    // not whenever they do.
    class DerivedNumber : public LongLived {
    public:
        explicit DerivedNumber(kiln::Function<std::int64_t()> compute) : m_Value(std::move(compute)) {}
        std::int64_t Get() { return m_Value.Get(); }
    private:
        rt::Derived<std::int64_t> m_Value;
    };
    // The first `compute` is kept until `input` changes.
    DerivedNumber& RememberDerivedNumber(rt::Key input, kiln::Function<std::int64_t()> compute, rt::Key key = {});

    // snapshotFlow: runs `changed` with what `read` gives, now and when a state it read makes it another
    // number, without the content running again. The first of each are kept until `input` changes.
    void OnNumberChange(rt::Key input, kiln::Function<std::int64_t()> read, kiln::Function<void(std::int64_t)> changed, rt::Key key = {});

    // What `block` reads does not make the content run again.
    void Untracked(kiln::Function<void()> block);

    // Content that keeps what it remembers when it is shown somewhere else: show it in one place at a time.
    class MovableContent : public LongLived {
    public:
        explicit MovableContent(kiln::Function<void()> content);
        void Show() const;
    private:
        rt::MovableContent<> m_Content;
    };
    MovableContent& RememberMovableContent(kiln::Function<void()> content, rt::Key key = {});

    // Parts of a screen of which only some show, such as tabs: what one keeps with remember_saveable
    // comes back when it shows again.
    class SavedSections : public LongLived {
    public:
        explicit SavedSections(rt::SaveableStateHolder& holder) : m_Holder(holder) {}
        void Section(const std::string& name, kiln::Function<void()> content);
        // The next time, the section starts anew.
        void Forget(const std::string& name);
    private:
        rt::SaveableStateHolder& m_Holder;
    };
    SavedSections& RememberSavedSections(rt::Key key = {});

    // rememberSaveable for a value of any kind: what `save` gave when the system ended the app or the
    // section left, or nothing. The latest `save` is used.
    std::optional<std::string> RememberSavedText(kiln::Function<std::string()> save, rt::Key key = {});

}
