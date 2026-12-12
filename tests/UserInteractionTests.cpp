// EnableUserInteractionHostTest and InteractionBarrierHostTest. Dispatch through the
// owner, not a semantics click, to exercise the hit path and cancellation.
#include "Check.h"
#include "kiln/foundation/Subcompose.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Focus.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/ui/Accessibility.h"
#include "kiln/ui/Autofill.h"

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::ui;

namespace {
    Modifier Square(Modifier m = {}) { return SizeMod(m, Dp(100), Dp(100)); }
    struct Harness {
        Owner owner;
        rt::Composition c{ owner.Root() };
        Harness() { owner.Accessibility().SetEnabled(true); }
        void Pump() { c.Recompose(); owner.MeasureAndLayout({ 200, 200 }); }
        void Run(kiln::Function<void()> body) { c.SetContent(std::move(body)); Pump(); }
        std::int64_t now = 0;
        void Touch(bool down) {
            RawPointerEvent event;
            event.type = down ? PointerEventType::Press : PointerEventType::Release;
            event.uptimeMillis = now += 20;
            event.pointers.push_back({ 1, { 30, 30 }, down, PointerType::Touch, {} });
            owner.ProcessPointer(event);
            rt::Dispatcher::Main().RunPending();
            Pump();
        }
        void Click() { Touch(true); Touch(false); }
    };
    struct Record final : ModifierNode, PointerInputModifier {
        int* params;
        explicit Record(int* count) : params(count) {}
        void OnParamsChanged() {}
        PointerInputModifier* AsPointerInput() override { return this; }
        void OnPointerEvent(PointerEvent&, PointerEventPass, IntSize) override {}
        void OnCancelPointerInput() override { ++*params; }
    };
}

TEST(UserInteractionDisabledPassesThroughAndCancelsMidGesture) {
    for (bool insert : { false, true }) {
        rt::State<bool> enabled(true);
        int front = 0, behind = 0, cancels = 0;
        Harness h;
        h.Run([&] {
            Box(Square(), Alignment::TopStart(), false, [&] {
                Box(Clickable(Square(), [&] { ++behind; }));
                auto m = Square();
                if (!insert || !enabled.Get()) m = EnableUserInteraction(m, enabled.Get());
                Box(m, Alignment::TopStart(), false, [&] {
                    Box(EnableUserInteraction(Clickable(Square().With<Record>(&cancels), [&] { ++front; }), true));
                });
            });
        });
        h.Click();
        CHECK_EQ(front, 1);
        h.Touch(true);
        enabled.Set(false); h.Pump();
        CHECK_EQ(cancels, 1);
        h.Touch(false);
        CHECK_EQ(front, 1);
        CHECK_EQ(behind, 0);
        h.Click();
        CHECK_EQ(behind, 1);
        enabled.Set(true); h.Pump();
        h.Click();
        CHECK_EQ(front, 2);
        CHECK_EQ(cancels, 1);
        CHECK(!h.owner.HasInteractionFilters());
    }
}

TEST(UserInteractionUnplacedPointerPathCancelsAndRestarts) {
    rt::State<bool> placed(true);
    int cancels = 0, clicks = 0;
    Harness h;
    // isCancelPointerInputOnUnplacedEnabled is the default.
    h.Run([&] {
        auto layout = LayoutMod({}, [&](MeasureScope& s, Measurable& m, const Constraints& constraints) {
            auto& child = m.Measure(constraints);
            return s.Layout(child.Width(), child.Height(), [&](PlacementScope& ps) {
                if (placed.Get()) ps.Place(child, 0, 0);
            });
        });
        Box(layout, Alignment::TopStart(), false, [&] {
            Box(Clickable(Square().With<Record>(&cancels), [&] { ++clicks; }));
        });
    });
    h.Touch(true);
    placed.Set(false); h.Pump();
    CHECK_EQ(cancels, 1);
    h.Touch(false);
    placed.Set(true); h.Pump();
    CHECK_EQ(clicks, 0);
    h.Click();
    CHECK_EQ(clicks, 1);
}

// A SubcomposeLayout's slot content is placed by the layout's own pass: its holder re-laying
// out (the slot remeasured) doesn't unplace it, so a gesture inside isn't cancelled; content the
// layout stops placing still cancels.
TEST(UserInteractionSubcomposedContentKeepsItsGestureWhenTheSlotRelaysOut) {
    rt::State<int> width(100);
    rt::State<bool> placed(true);
    int cancels = 0, clicks = 0;
    Harness h;
    h.Run([&] {
        SubcomposeLayout(Modifier{}, [&](SubcomposeMeasureScope& s, const Constraints& c) {
            std::vector<Placeable*> ps;
            for (Measurable* m : s.Subcompose(rt::Key(std::int64_t(0)), [&] {
                     Box(Clickable(SizeMod(Modifier{}, Dp(float(width.Get())), Dp(100)).With<Record>(&cancels), [&] { ++clicks; }));
                 }))
                ps.push_back(&m->Measure(c));
            const bool place = placed.Get();
            // Its size changes with the content's: the slot holders take this size, so they
            // re-lay out too.
            return s.Layout(width.Get() + 50, c.maxHeight, [ps, place](PlacementScope& p) {
                if (place) for (Placeable* pl : ps) p.Place(*pl, 0, 0);
            });
        });
    });
    h.Touch(true);
    width.Set(120); h.Pump();   // the slot and its holder lay out again
    CHECK_EQ(cancels, 0);
    h.Touch(false);
    CHECK_EQ(clicks, 1);
    h.Touch(true);
    placed.Set(false); h.Pump();
    CHECK_EQ(cancels, 1);
    h.Touch(false);
    CHECK_EQ(clicks, 1);
}

TEST(UserInteractionDisabledOnSameNodeWorksInBothModifierOrders) {
    for (bool outer : { false, true }) {
        rt::State<bool> enabled(false);
        int clicks = 0;
        Harness h;
        h.Run([&] {
            auto m = Square();
            if (outer) m = EnableUserInteraction(m, enabled.Get());
            m = Clickable(m, [&] { ++clicks; });
            if (!outer) m = EnableUserInteraction(m, enabled.Get());
            Box(m);
        });
        h.Click();
        CHECK_EQ(clicks, 0);
        enabled.Set(true); h.Pump();
        h.Click();
        CHECK_EQ(clicks, 1);
    }
}

TEST(UserInteractionClearsCapturedFocusAndRejectsKeysAndRequests) {
    rt::State<bool> enabled(true);
    FocusRequester focus;
    int keys = 0;
    Harness h;
    h.Run([&] {
        Box(EnableUserInteraction({}, enabled.Get()), Alignment::TopStart(), false, [&] {
            auto m = OnKeyEvent(Square(), [&](const auto&) { ++keys; return true; });
            Box(Focusable(FocusRequesterModifier(EnableUserInteraction(m, true), focus)));
        });
    });
    CHECK(focus.RequestFocus());
    CHECK(focus.CaptureFocus());
    CHECK(h.owner.DispatchKeyEvent({ 50, KeyEventType::KeyDown }));
    enabled.Set(false); h.Pump();
    CHECK(!h.owner.ActiveFocus());
    CHECK(!h.owner.HasFocusableContent());
    CHECK(!focus.RequestFocus());
    CHECK(!h.owner.MoveFocus(FocusDirection::Next));
    CHECK(!h.owner.DispatchKeyEvent({ 50, KeyEventType::KeyDown }));
    CHECK_EQ(keys, 1);
    enabled.Set(true); h.Pump();
    CHECK(!h.owner.ActiveFocus());
    CHECK(focus.RequestFocus());
}

TEST(UserInteractionDisabledBarrierDoesNotBlockSiblingFocusOrTouch) {
    rt::State<bool> barrier(true), enabled(false);
    FocusRequester focus;
    int clicks = 0;
    Harness h;
    h.Run([&] {
        Box(Square(), Alignment::TopStart(), false, [&] {
            Box(Focusable(FocusRequesterModifier(Clickable(Square(), [&] { ++clicks; }), focus)));
            Box(InteractionBarrier(EnableUserInteraction(Square(), enabled.Get()), barrier.Get()));
        });
    });
    CHECK(focus.RequestFocus());
    h.Click();
    CHECK_EQ(clicks, 1);
    enabled.Set(true); h.Pump();
    CHECK(!h.owner.ActiveFocus());
    CHECK(!focus.RequestFocus());
    h.Click();
    CHECK_EQ(clicks, 1);
    barrier.Set(false); h.Pump();
    CHECK(focus.RequestFocus());
    h.Click();
    CHECK_EQ(clicks, 2);
}

TEST(UserInteractionDisabledContentIsReportedButNotInteractive) {
    rt::State<bool> enabled(false);
    int fills = 0, translations = 0;
    Harness h;
    h.owner.SetAutofillHost({});
    h.Run([&] {
        Box(Square(), Alignment::TopStart(), false, [&] {
            Box(Semantics(Square(), [](SemanticsConfiguration& c) { c.text = { "behind" }; }));
            Box(EnableUserInteraction(Square(), enabled.Get()), Alignment::TopStart(), false, [&] {
                Box(Semantics(EnableUserInteraction(Square(), true), [&](SemanticsConfiguration& c) {
                    c.text = { "front" };
                    c.contentType = { { "emailAddress" } };
                    c.onFillData = [&](const FillableData&) { ++fills; return true; };
                    c.setTextSubstitution = [&](const std::string&) { ++translations; return true; };
                }));
            });
        });
    });
    auto& a = h.owner.Accessibility();
    int front = 0, behind = 0;
    for (const auto& [id, node] : a.ServiceNodes()) if (!node.config.text.empty()) {
        if (node.config.text[0] == "front") front = id;
        if (node.config.text[0] == "behind") behind = id;
    }
    CHECK(front && behind);
    CHECK(a.Find(front) == nullptr && a.Find(behind));
    CHECK_EQ(a.HitTest(30, 30), behind);
    auto& capture = a.ContentCapture();
    capture.SetEnabled(true);
    capture.OnStart();
    const auto events = capture.TakeEvents();
    CHECK(std::ranges::any_of(events, [front](const auto& e) { return e.id == front; }));
    CHECK(std::ranges::any_of(events, [behind](const auto& e) { return e.id == behind; }));
    capture.TranslationResponses({ { front, "translated" } });
    CHECK_EQ(translations, 0);
    const auto structure = h.owner.Autofill()->Structure();
    CHECK(std::ranges::any_of(structure, [front](const auto& e) { return e.id == front && !e.enabled; }));
    h.owner.Autofill()->PerformAutofill(front, {});
    CHECK_EQ(fills, 0);
    enabled.Set(true); h.Pump();
    CHECK(a.Find(front));
    CHECK_EQ(a.HitTest(30, 30), front);
    capture.TranslationResponses({ { front, "translated" } });
    h.owner.Autofill()->PerformAutofill(front, {});
    CHECK_EQ(translations, 1);
    CHECK_EQ(fills, 1);
}
