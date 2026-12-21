// Composition::Reload: everything composes again after an edit, and what is remembered follows its
// call to the call's new line.
#include "Check.h"

#include "kiln/foundation/Subcompose.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/Saveable.h"

using namespace kiln::rt;

namespace {
    struct Root : TreeNode { void SetChildren(std::vector<TreeNode*>) override {} };
    Key At(std::uint32_t line, std::uint32_t column = 5) {
        Key k;
        k.value = Key::CallSite(0x123456789abcdef0, line, column);
        return k;
    }
    // An edit put a line above line 20, and removed line 30.
    std::uint64_t Moved(std::uint64_t key) {
        if (key == At(20).value) return At(21).value;
        if (key == At(30).value) return 2;
        return key;
    }
}

TEST(HotReloadKeepsWhatMovedLinesRemember) {
    Root root;
    Composition c(root);
    int edition = 0, outer = 0, kept = 0, gone = 0;
    State<int>* first = nullptr;
    const Keys same{ 1 };
    c.SetContent([&] {
        c.Child([&] {
            ++outer;
            auto& state = c.RememberState(edition * 100, At(edition ? 21 : 20));
            if (!first) first = &state;
            kept = state.Get();
            gone = c.RememberState(edition * 100, At(30)).Get();
        }, At(10), &same);
    });
    c.Recompose();
    first->Set(7);
    c.Recompose();
    CHECK_EQ(outer, 2);
    c.Recompose();
    CHECK_EQ(outer, 2);

    edition = 1;
    Composition::Reload(Moved);
    c.Recompose();
    CHECK_EQ(outer, 3);     // its memo keys are the same, but its code may not be
    CHECK_EQ(kept, 7);
    CHECK_EQ(gone, 100);    // another call is on line 30 now
}

TEST(HotReloadTellsWhereSavedKeysWent) {
    Root root;
    Composition c(root);
    std::uint64_t before = 0, after = 0;
    std::uint32_t line = 20;
    c.SetContent([&] {
        c.Child([&] {
            c.RememberState(1, At(40));
            (line == 20 ? before : after) = c.CompositeKey(At(40));
        }, At(line));
    });
    c.Recompose();
    const auto keys = Composition::MovedKeys(Moved);
    line = 21;
    Composition::Reload(Moved);
    c.Recompose();
    CHECK(before != after);
    CHECK_EQ(keys.at(before), after);
}

// Content composed during measure waits for the code around it: run by itself first, its old code
// would drop what the moved calls remember.
TEST(HotReloadKeepsWhatContentInMeasureRemembers) {
    kiln::ui::Owner owner;
    Composition c(owner.Root());
    int made = 0;
    std::vector<int> ran;
    int edition = 0;
    const auto frame = [&] {
        Composition::RecomposeAll();
        owner.MeasureAndLayout({ 100, 100 });
    };
    c.SetContent([&] {
        kiln::foundation::BoxWithConstraints({}, [&, now = edition](const auto&) {
            Composition::Current()->Remember<int>([&] { return ++made; }, {}, At(now ? 21 : 20));
            ran.push_back(now);
        });
    });
    frame();
    edition = 1;
    Composition::Reload(Moved);
    frame();
    CHECK(ran == std::vector({ 0, 1 }));
    CHECK_EQ(made, 1);
}

TEST(InspectionPutsContentInMeasureInItsNode) {
    kiln::ui::Owner owner;
    Composition c(owner.Root());
    c.SetContent([&] {
        kiln::foundation::BoxWithConstraints({}, [&](const auto&) { Composition::Current()->Child([] {}, At(50)); });
    });
    Composition::RecomposeAll();
    owner.MeasureAndLayout({ 100, 100 });
    int node = -1, inside = -1;
    Composition::Inspect([&](const Composition::Inspected& i) {
        if (i.node && node < 0) node = i.depth;
        if (i.key == At(50)) inside = i.depth;
    });
    CHECK(node >= 0 && inside > node);
}
