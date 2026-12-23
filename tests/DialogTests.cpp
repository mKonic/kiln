#include "Check.h"
#include <kiln/Function.h>

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Dialog.h"
#include "kiln/foundation/Popup.h"
#include "kiln/material3/Scaffold.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/material3/ModalBottomSheet.h"
#include "kiln/test/ComposeUiTest.h"
#include "kiln/ui/Back.h"
#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/Semantics.h"

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::ui;

namespace {
    struct FakeDialog final : PlatformDialog {
        std::vector<DialogWindowProperties>* updates;
        int* alive;
        explicit FakeDialog(std::vector<DialogWindowProperties>* u, int* a) : updates(u), alive(a) { ++*alive; }
        ~FakeDialog() override { --*alive; }
        void Update(const DialogWindowProperties& p) override { updates->push_back(p); }
    };
}

TEST(DialogOpensAPlatformWindowWithItsOwnOwner) {
    Owner owner;
    owner.SetDensity({ 2, 1 });
    rt::Composition comp{ owner.Root(), rt::Dispatcher::Main() };
    Owner* content = nullptr;
    kiln::Function<void()> dismiss;
    std::vector<DialogWindowProperties> created, updates;
    int alive = 0;
    DialogHost host;
    host.create = [&](Owner& o, const DialogWindowProperties& p, kiln::Function<void()> onDismiss) {
        content = &o;
        created.push_back(p);
        dismiss = std::move(onDismiss);
        return std::make_unique<FakeDialog>(&updates, &alive);
    };
    owner.SetDialogHost(host);
    owner.SetFlagSecure(true);
    auto shown = std::make_shared<rt::State<bool>>(true);
    int dismissals = 0;
    LayoutDirection seenDirection = LayoutDirection::Ltr;
    Owner* seenOwner = nullptr;
    comp.SetContent([&] {
        rt::Composition::Current()->Provide(LocalOwner, &owner, [&] {
            rt::Composition::Current()->Provide(LocalLayoutDirection, LayoutDirection::Rtl, [&] {
                if (shown->Get())
                    Dialog([&] { ++dismissals; shown->Set(false); }, {}, [&] {
                        seenDirection = rt::Composition::Current()->Read(LocalLayoutDirection);
                        seenOwner = rt::Composition::Current()->Read(LocalOwner);
                        Box(SizeMod(Modifier{}, 100_dp, 50_dp));
                    });
            });
        });
    });
    auto pump = [&] { rt::Composition::RecomposeAll(); rt::Dispatcher::Main().RunPending(); owner.MeasureAndLayout({ 1000, 2000 }); };
    pump();
    CHECK_EQ(alive, 1);
    CHECK(content != nullptr && content != &owner);
    CHECK(created.size() == 1 && created[0].secure);           // Inherit from the secure parent
    CHECK(created[0].direction == LayoutDirection::Rtl);
    CHECK(seenOwner == content);                               // the content's own window owner
    CHECK(seenDirection == LayoutDirection::Rtl);              // the caller's locals
    // The host sizes its window from the content (DialogLayout.internalOnMeasure).
    if (content) {
        CHECK((content->MeasureContent(Constraints{ 0, 800, 0, 1600 }) == IntSize{ 200, 100 }));
        content->SetContentConstraints(Constraints{ 0, 800, 0, 1600 });
        content->MeasureAndLayout({ 400, 300 });
        CHECK((content->ContentBounds() == IntRect{ 100, 100, 300, 200 }));   // centred
        SemanticsConfiguration cfg;
        bool dialog = false;
        for (LayoutNode* n : content->Root().Children()) dialog = dialog || (CalculateSemanticsConfiguration(*n, cfg) && cfg.isDialog);
        CHECK(dialog);
    }
    // Back: the dialog's callback holds it and asks to dismiss; the window goes.
    CHECK(BackDispatcher::Main().Completed());
    pump();
    CHECK_EQ(dismissals, 1);
    CHECK_EQ(alive, 0);
}

TEST(DialogBackRespectsDismissOnBackPress) {
    Owner owner;
    rt::Composition comp{ owner.Root(), rt::Dispatcher::Main() };
    kiln::Function<void()> dismiss;
    int alive = 0;
    std::vector<DialogWindowProperties> updates;
    DialogHost host;
    host.create = [&](Owner&, const DialogWindowProperties&, kiln::Function<void()> d) { dismiss = std::move(d); return std::make_unique<FakeDialog>(&updates, &alive); };
    owner.SetDialogHost(host);
    int dismissals = 0;
    comp.SetContent([&] {
        rt::Composition::Current()->Provide(LocalOwner, &owner, [&] {
            DialogProperties p;
            p.dismissOnBackPress = false;
            Dialog([&] { ++dismissals; }, p, [] {});
        });
    });
    rt::Composition::RecomposeAll();
    rt::Dispatcher::Main().RunPending();
    CHECK(BackDispatcher::Main().Completed());   // held, not passed on
    CHECK_EQ(dismissals, 0);
    if (dismiss) dismiss();                      // the window's own request (an outside press)
    CHECK_EQ(dismissals, 1);
    comp.SetContent([] {});
    rt::Composition::RecomposeAll();
    rt::Dispatcher::Main().RunPending();
    CHECK_EQ(alive, 0);
}

TEST(DialogContentIsDisposedBeforeItsWindowCloses) {
    // The content's cleanup (a magnifier, the keyboard session) still reaches the window's hosts.
    Owner owner;
    rt::Composition comp{ owner.Root(), rt::Dispatcher::Main() };
    std::vector<std::string> order;
    struct OrderedDialog final : PlatformDialog {
        std::vector<std::string>* order;
        explicit OrderedDialog(std::vector<std::string>* o) : order(o) {}
        ~OrderedDialog() override { order->push_back("window"); }
        void Update(const DialogWindowProperties&) override {}
    };
    DialogHost host;
    host.create = [&](Owner&, const DialogWindowProperties&, kiln::Function<void()>) { return std::make_unique<OrderedDialog>(&order); };
    owner.SetDialogHost(host);
    auto shown = std::make_shared<rt::State<bool>>(true);
    comp.SetContent([&] {
        rt::Composition::Current()->Provide(LocalOwner, &owner, [&] {
            if (shown->Get())
                Dialog([] {}, {}, [&] {
                    rt::Composition::Current()->DisposableEffect(rt::Keys(0), [&] {
                        return kiln::Function<void()>([&] { order.push_back("content"); });
                    });
                });
        });
    });
    auto pump = [&] { rt::Composition::RecomposeAll(); rt::Dispatcher::Main().RunPending(); owner.MeasureAndLayout({ 1000, 2000 }); };
    pump();
    shown->Set(false);
    pump();
    CHECK((order == std::vector<std::string>{ "content", "window" }));
}

namespace {
    // A window whose surface comes later (Android's): show() runs what waited.
    struct LateShownDialog final : PlatformDialog {
        kiln::Function<void()>* pending;
        explicit LateShownDialog(kiln::Function<void()>* p) : pending(p) {}
        void Update(const DialogWindowProperties&) override {}
        void WhenShown(kiln::Function<void()> f) override { *pending = std::move(f); }
    };
    rt::Task<> FirstFrame(std::int64_t* seen) { *seen = co_await rt::NextFrame{}; }
}

TEST(DialogContentAnimatesFromItsWindowsFirstFrame) {
    // The content composes (it can be measured) but its animations get no frames until the
    // window can show it: a sheet's slide starts on its first visible frame.
    Owner owner;
    rt::Composition comp{ owner.Root(), rt::Dispatcher::Main() };
    kiln::Function<void()> show;
    DialogHost host;
    host.create = [&](Owner&, const DialogWindowProperties&, kiln::Function<void()>) { return std::make_unique<LateShownDialog>(&show); };
    owner.SetDialogHost(host);
    std::int64_t seen = 0;
    bool composed = false;
    comp.SetContent([&] {
        rt::Composition::Current()->Provide(LocalOwner, &owner, [&] {
            Dialog([] {}, {}, [&] {
                composed = true;
                rt::Composition::Current()->LaunchedEffect({}, [&] { return FirstFrame(&seen); });
            });
        });
    });
    auto pump = [&] { rt::Composition::RecomposeAll(); rt::Dispatcher::Main().RunPending(); owner.MeasureAndLayout({ 1000, 2000 }); };
    pump();
    rt::Dispatcher::Main().RunFrame(100);
    pump();
    rt::Dispatcher::Main().RunFrame(200);
    CHECK(composed);
    CHECK_EQ(seen, std::int64_t(0));
    CHECK(bool(show));
    auto f = std::move(show);
    f();
    rt::Dispatcher::Main().RunFrame(300);
    CHECK_EQ(seen, std::int64_t(300));
    comp.SetContent([] {});
    pump();
}

// Where there are no windows for dialogs (the desktop, tests), they are in the content's own.
TEST(DialogsShowInTheWindowWithoutOneOfTheirOwn) {
    test::ComposeUiTest t({ .windowSize = { 800, 1200 }, .density = 2 });
    rt::State<bool> open(false), pressed(false), outside(true), wide(false);
    int dismissed = 0;
    t.SetContent([&] {
        Box(Clickable(TestTag(SizeMod({}, Dp(400), Dp(600)), "under"), [&] { pressed.Set(true); }));
        if (!open.Get()) return;
        DialogProperties p;
        p.dismissOnClickOutside = outside.Get();
        p.usePlatformDefaultWidth = !wide.Get();
        Dialog([&] { ++dismissed; open.Set(false); }, p, [] { Box(TestTag(Height(FillMax({}, Axis::Horizontal), Dp(100)), "content")); });
    });
    auto at = [&](const char* tag) { return t.OnNodeWithTag(tag).GetUnclippedBoundsInRoot(); };
    auto press = [&](float x, float y) {
        t.OnRoot().PerformTouchInput([&](test::TouchInjectionScope& s) { s.Click(ui::Offset{ x, y }); });
    };
    open.Set(true);
    t.OnNode(test::IsDialog()).AssertExists();
    CHECK(at("content") == (ui::Rect{ 40, 250, 360, 350 }));   // 320 dp wide, in the middle

    // Its own presses are its own; one outside is the dialog's to answer, never the content's below.
    press(400, 600);
    CHECK_EQ(dismissed, 0);
    outside.Set(false);
    press(20, 20);
    CHECK_EQ(dismissed, 0);
    outside.Set(true);
    t.WaitForIdle();
    press(20, 20);
    CHECK_EQ(dismissed, 1);
    CHECK(!pressed.Peek());
    t.OnNode(test::IsDialog()).AssertDoesNotExist();

    wide.Set(true);
    open.Set(true);
    CHECK(at("content") == (ui::Rect{ 0, 250, 400, 350 }));
    CHECK(BackDispatcher::Main().Completed());
    t.WaitForIdle();
    CHECK_EQ(dismissed, 2);
    press(20, 20);
    CHECK(pressed.Peek());
}

TEST(SheetsShowInTheWindowWithoutOneOfTheirOwn) {
    test::ComposeUiTest t({ .windowSize = { 400, 800 } });
    rt::State<bool> open(true);
    t.SetContent([&] {
        if (open.Get()) material3::ModalBottomSheet([&] { open.Set(false); }, {}, {}, [] { Box(TestTag(SizeMod({}, Dp(400), Dp(200)), "sheet")); });
    });
    const auto b = t.OnNodeWithTag("sheet").AssertIsDisplayed().GetUnclippedBoundsInRoot();
    // Partly open first: half of the sheet, from the window's bottom.
    CHECK(b.top < 800 && b.bottom > 800);
    CHECK(BackDispatcher::Main().Completed());
    t.WaitForIdle();
    t.OnNodeWithTag("sheet").AssertDoesNotExist();
    CHECK(!open.Peek());
}

// A dialog already open when its screen is first composed, and when a screen is navigated to.
TEST(DialogsOpenFromTheStartShow) {
    test::ComposeUiTest t({ .windowSize = { 400, 800 } });
    rt::State<int> screen(0);
    t.SetContent([&] {
        auto& states = rt::RememberSaveableStateHolder();
        const std::string route = std::to_string(screen.Get());
        rt::Composition::Current()->Child([&states, route] {
            rt::SaveableStateProvider(states, route, [route] {
                auto& open = RememberState(true);
                if (open.Get()) Dialog([&open] { open.Set(false); }, {}, [route] { Box(TestTag(SizeMod({}, Dp(100), Dp(100)), "dialog" + route)); });
            });
        }, rt::Key(std::string_view(route)));
    });
    t.OnNodeWithTag("dialog0").AssertIsDisplayed();
    screen.Set(1);
    t.OnNodeWithTag("dialog0").AssertDoesNotExist();
    t.OnNodeWithTag("dialog1").AssertIsDisplayed();
}

// Content of a Scaffold composes as the window is measured: what it opens and closes there shows and goes.
TEST(DialogsAndPopupsOpenedWhileMeasuringShow) {
    for (const bool dialog : { true, false }) {
        test::ComposeUiTest t({ .windowSize = { 400, 800 } });
        rt::State<bool> open(true);
        t.SetContent([&] {
            material3::Scaffold({}, {}, [&](const PaddingValues&) {
                if (!open.Get()) return;
                const auto content = [] { Box(TestTag(SizeMod({}, Dp(100), Dp(100)), "over")); };
                if (dialog) Dialog([] {}, {}, content);
                else Popup(content);
            });
        });
        for (int i = 0; i < 2; ++i) {
            t.OnNodeWithTag("over").AssertIsDisplayed();
            open.Set(false);
            t.OnNodeWithTag("over").AssertDoesNotExist();
            open.Set(true);
        }
    }
}
