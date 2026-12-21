#pragma once

// View models and the lifecycle as callbacks and values, for languages without C++'s classes and
// coroutines (the C API, kiln++ and Rust). C++ apps use kiln/lifecycle.

#include "kiln/foundation/Compose.h"
#include "kiln/lifecycle/Lifecycle.h"
#include "kiln/lifecycle/SavedStateHandle.h"

#include <cstdint>
#include <optional>
#include <string>

namespace kiln::foundation {

    enum class LifecycleState : std::uint8_t { Destroyed, Initialized, Created, Started, Resumed };
    enum class LifecycleEvent : std::uint8_t { OnCreate, OnStart, OnResume, OnPause, OnStop, OnAny };

    // A view model's saved texts: they come back when the system ended the app in the background.
    // Content that reads one runs again when it changes.
    class SavedTexts {
    public:
        explicit SavedTexts(std::shared_ptr<lifecycle::SavedStateHandle> h) : m_Handle(std::move(h)) {}
        std::optional<std::string> Get(const std::string& name) const;
        void Set(const std::string& name, const std::string& value);
        void Remove(const std::string& name);
    private:
        std::shared_ptr<lifecycle::SavedStateHandle> m_Handle;
    };

    // viewModel(name): what `make` gave the first time, a number that may be a pointer. It is kept
    // when the content leaves and comes back, and through a change of configuration; `clear` runs
    // when the screen (a navigation entry, or else the window) is gone for good. The saved texts are
    // valid until then.
    std::int64_t RememberViewModel(const std::string& name, kiln::Function<std::int64_t(SavedTexts&)> make, kiln::Function<void(std::int64_t)> clear = {});

    // Whether the app is in front, visible or in the background; content that reads it runs again
    // when it changes.
    LifecycleState CurrentLifecycleState();
    // Runs onEvent, the latest one given, at each `event`.
    void OnLifecycleEvent(LifecycleEvent event, kiln::Function<void()> onEvent, rt::Key key = {});
    // Runs `start` while the app is visible (or in front), and `stop` when it is not or the content
    // leaves. It starts again when `input` changes.
    void WhileStarted(rt::Key input, kiln::Function<void()> start, kiln::Function<void()> stop, rt::Key key = {});
    void WhileResumed(rt::Key input, kiln::Function<void()> start, kiln::Function<void()> stop, rt::Key key = {});

}
