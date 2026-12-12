// TestModeTest: composition and node access, independent keys, and effect inheritance.
#include "Check.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Dialog.h"
#include "kiln/foundation/Popup.h"
#include "kiln/runtime/CoroutineScope.h"
#include "kiln/test/ComposeUiTest.h"
#include "kiln/ui/Locals.h"

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::test;
using ui::TestMode;

namespace {
    struct Foo : TestMode::Element {};
    struct Bar : TestMode::Element {};
    struct ModeReader final : ui::ModifierNode {
        using Read = kiln::Function<void(const ui::ModifierNode&)>;
        struct Params {
            Read read;
            bool operator==(const Params&) const { return false; }
        } params;
        explicit ModeReader(Params p) : params(std::move(p)) {}
        void OnParamsChanged() {}
        void OnAttach() override { params.read(*this); }
    };
    void ReadInNode(ModeReader::Read read) {
        Box(SizeMod({}, ui::Dp(10), ui::Dp(10)).With<ModeReader>(ModeReader::Params{ std::move(read) }));
    }
    rt::Task<> ObserveEffect(int* count) {
        if (TestMode::Current() == TestMode::Default) ++*count;
        co_await rt::NextFrame();
        if (TestMode::Current() == TestMode::Default) ++*count;
    }
}

TEST(UiTestModeIncludesEffectsAndChildWindows) {
    int compositions = 0, attached = 0, effects = 0;
    std::shared_ptr<rt::CoroutineScope> scope;
    ComposeUiTest test;
    auto content = [&] {
        if (TestMode::IsInTestMode()) ++compositions;
        ReadInNode([&](const auto& node) { if (TestMode::IsInTestMode(node)) ++attached; });
    };
    test.SetContent([&] {
        scope = rt::RememberCoroutineScope();
        rt::Composition::Current()->LaunchedEffect({}, [&] { return ObserveEffect(&effects); });
        rt::Composition::Current()->Provide(ui::LocalOwner, &test.Owner(), [&] {
            content();
            Popup(content);
            Dialog([] {}, {}, content);
        });
    });
    CHECK(compositions >= 3);
    CHECK_EQ(attached, 3);
    CHECK_EQ(effects, 2);
    CHECK(!TestMode::IsInTestMode());
    scope->Launch(ObserveEffect(&effects));
    test.WaitForIdle();
    CHECK_EQ(effects, 4);
    CHECK(!TestMode::IsInTestMode());
}

TEST(UiTestModeCustomElementsAndDisabledOverride) {
    auto foo = std::make_shared<Foo>();
    auto bar = std::make_shared<Bar>();
    for (auto mode : { TestMode::Default, std::make_shared<TestMode>(), TestMode::Disabled }) {
        const bool enabled = mode != TestMode::Disabled;
        ComposeUiTestOptions options;
        if (mode != TestMode::Default) options.effectContext.Set(mode);
        options.effectContext.Set(foo);
        options.effectContext.Set(bar);
        bool attached = false;
        ComposeUiTest test(options);
        test.SetContent([&] {
            CHECK(TestMode::IsInTestMode() == enabled);
            CHECK(TestMode::Current() == (enabled ? mode : nullptr));
            CHECK(TestMode::Current<Foo>() == (enabled ? foo : nullptr));
            CHECK(TestMode::Current<Bar>() == (enabled ? bar : nullptr));
            ReadInNode([&](const auto& node) {
                attached = true;
                CHECK(TestMode::IsInTestMode(node) == enabled);
                CHECK(TestMode::Current(node) == (enabled ? mode : nullptr));
                CHECK(TestMode::Current<Foo>(node) == (enabled ? foo : nullptr));
                CHECK(TestMode::Current<Bar>(node) == (enabled ? bar : nullptr));
            });
        });
        CHECK(attached);
    }
}

TEST(UiTestModeAbsentWithoutATestAndRejectsUnattachedNodes) {
    ModeReader node({});
    CHECK_THROWS(TestMode::IsInTestMode(node));
    CHECK_THROWS(TestMode::Current(node));
    CHECK_THROWS(TestMode::Current<Foo>(node));
    auto context = std::make_shared<rt::EffectContext>();
    context->Set(std::make_shared<Foo>());
    rt::EffectContext::Scope scope(context);
    ui::Owner owner;
    rt::Composition composition(owner.Root());
    bool attached = false;
    composition.SetContent([&] {
        CHECK(!TestMode::Current());
        CHECK(!TestMode::Current<Foo>());
        ReadInNode([&](const auto& n) {
            attached = true;
            CHECK(!TestMode::Current(n));
            CHECK(!TestMode::Current<Foo>(n));
        });
    });
    composition.Recompose();
    CHECK(attached);
}
