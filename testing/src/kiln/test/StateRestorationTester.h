#pragma once

#include <kiln/Function.h>
#include <memory>

namespace kiln::rt { class SaveableStateRegistry; }

namespace kiln::test {
    class ComposeUiTest;

    // Round-trips a test's saveable state through its serialized representation, then
    // recreates the content. Plain remembered state is lost. This tests a composition's
    // restoration logic, not an Android activity or process lifecycle.
    class StateRestorationTester {
    public:
        explicit StateRestorationTester(ComposeUiTest& test) : m_Test(test) {}
        void SetContent(kiln::Function<void()> content);
        void EmulateSaveAndRestore();

        StateRestorationTester(const StateRestorationTester&) = delete;
        StateRestorationTester& operator=(const StateRestorationTester&) = delete;

    private:
        void InstallContent();
        ComposeUiTest& m_Test;
        kiln::Function<void()> m_Content;
        std::shared_ptr<rt::SaveableStateRegistry> m_Registry;
    };
}
