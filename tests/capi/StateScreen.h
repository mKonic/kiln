// One screen, written in kiln++ (KilnppState.cpp) and in Rust (rust/src/state.rs), that must do the same in
// both: state of any type, values made from states, locals, and content that is moved or saved.
#pragma once

#include <chrono>
#include <thread>

#include "PlatformScreen.h"
#include "kiln/foundation/Compose.h"
#include "kiln/runtime/Saveable.h"

inline void CheckStateScreen(void (*content)()) {
    using std::string;
    using namespace kiln;
    rt::SaveableStateRegistry::Values saved;
    const auto show = [&](const std::function<void(kiln::test::ComposeUiTest&, const std::function<void(const char*)>&, const std::function<string(const char*)>&)>& check) {
        rt::SaveableStateRegistry registry(saved);
        {
            kiln::test::ComposeUiTest rule;
            rule.SetContent([&] { rt::Composition::Current()->Provide(rt::LocalSaveableStateRegistry, &registry, [&] { foundation::Column({}, [&] { content(); }); }); });
            rule.WaitForIdle();
            check(rule, [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); rule.WaitForIdle(); },
                  [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().config.text.front(); });
            saved = registry.PerformSave();
        }
    };
    show([](auto& rule, const auto& click, const auto& text) {
        // A list; what is made from it; and what hears of it.
        CHECK_EQ(text("list"), string("0:"));
        CHECK_EQ(text("many"), string("few, run 1"));
        CHECK_EQ(text("heard"), string("0"));
        click("add");
        click("add");
        CHECK_EQ(text("list"), string("2: 1 2"));
        CHECK_EQ(text("many"), string("few, run 1"));      // the same value: its reader did not run
        CHECK_EQ(text("heard"), string("0 1 2"));
        click("add");
        CHECK_EQ(text("many"), string("many, run 2"));

        // A local: nothing, then given.
        CHECK_EQ(text("outside"), string("plain 1"));
        CHECK_EQ(text("inside"), string("fancy 2"));
        click("same theme");
        CHECK_EQ(text("inside"), string("fancy 2"));
        click("other theme");
        CHECK_EQ(text("inside"), string("fancy 3"));

        // Settings made in one content, used later by content inside it that runs alone.
        CHECK_EQ(text("settings"), string("made 1"));
        for (int i = 0; i < 4; ++i) {
            click("show");
            CHECK_EQ(rule.OnAllNodesWithTag("styled").FetchSemanticsNodes().size(), std::size_t(i % 2 ? 0 : 1));
            if (i % 2 == 0) CHECK_NEAR(rule.OnNodeWithTag("styled").GetUnclippedBoundsInRoot().Width(), 37, 0.5);
        }
        CHECK_EQ(text("settings"), string("made 1"));

        // Moved, with what it remembers.
        click("moved");
        click("moved");
        CHECK_EQ(text("moved"), string("2 in the first"));
        click("move");
        CHECK_EQ(text("moved"), string("2 in the second"));

        // What a tab keeps.
        click("count");
        CHECK_EQ(text("count"), string("a 1"));
        click("tab");
        CHECK_EQ(text("count"), string("b 0"));
        click("tab");
        CHECK_EQ(text("count"), string("a 1"));

        click("point");
        CHECK_EQ(text("point"), string("4, 2"));
        click("app");

        // Away from the main thread, and back; what was stopped says nothing.
        click("work");
        for (int i = 0; i < 1000 && text("worked") != "6 elsewhere, then here"; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); rule.WaitForIdle(); }
        CHECK_EQ(text("worked"), string("6 elsewhere, then here"));
        CHECK_EQ(text("at first"), string("at first nothing"));      // read without following it
    });
    show([](auto&, const auto&, const auto& text) {
        CHECK_EQ(text("list"), string("0:"));
        CHECK_EQ(text("count"), string("a 1"));
        CHECK_EQ(text("point"), string("4, 2"));       // it came back
        CHECK_EQ(text("app"), string("1"));            // outside content
    });
}
