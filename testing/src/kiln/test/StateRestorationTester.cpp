#include "kiln/test/StateRestorationTester.h"

#include "kiln/runtime/Saveable.h"
#include "kiln/test/ComposeUiTest.h"

namespace kiln::test {
    void StateRestorationTester::InstallContent() {
        m_Test.SetContent([registry = m_Registry, content = m_Content] {
            rt::Composition::Current()->Provide(rt::LocalSaveableStateRegistry, registry.get(), content);
        });
    }

    void StateRestorationTester::SetContent(kiln::Function<void()> content) {
        if (!content) throw std::invalid_argument("StateRestorationTester needs content");
        // Forget any existing slots before installing a fresh registry.
        m_Test.SetContent([] {});
        m_Content = std::move(content);
        m_Registry = std::make_shared<rt::SaveableStateRegistry>();
        InstallContent();
    }

    void StateRestorationTester::EmulateSaveAndRestore() {
        if (!m_Registry) throw std::logic_error("Call StateRestorationTester::SetContent before restoring");
        m_Test.WaitForIdle();
        using Registry = rt::SaveableStateRegistry;
        const auto serialized = Registry::Serialize(m_Registry->PerformSave());
        m_Test.SetContent([] {});
        m_Registry = std::make_shared<Registry>(Registry::Deserialize(serialized));
        InstallContent();
    }
}
