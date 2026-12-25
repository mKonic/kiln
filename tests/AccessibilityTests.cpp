#include "Check.h"
#include <kiln/Function.h>

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Popup.h"
#include "kiln/foundation/Focus.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/text/BasicText.h"
#include "kiln/foundation/Shapes.h"
#include "kiln/ui/Accessibility.h"

#include <algorithm>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::ui;

namespace {
    struct Harness {
        Owner owner;
        rt::Dispatcher& d = rt::Dispatcher::Main();
        rt::Composition composition{ owner.Root(), d };
        AccessibilityDelegate& a11y = owner.Accessibility();
        Harness() {
            owner.SetDensity({ 1, 1 });
            owner.Config().touchSlop = 8;
            a11y.SetEnabled(true);
        }
        void Run(kiln::Function<void()> content) { composition.SetContent(std::move(content)); Pump(); }
        void Pump() { composition.Recompose(); owner.MeasureAndLayout({ 300, 300 }); }
        std::int64_t frameNs = 0;
        void Frames(int n) { for (int i = 0; i < n; ++i) { frameNs += 16'000'000; d.RunFrame(frameNs); Pump(); } }
        void Touch(PointerEventType type, float x, float y, bool down, std::int64_t t) {
            RawPointerEvent e;
            e.type = type;
            e.uptimeMillis = t;
            e.pointers.push_back({ 1, { x, y }, down, PointerType::Touch, {} });
            owner.ProcessPointer(e);
            d.RunPending();
            Pump();
        }
        // The node whose config has this text first.
        const AccessibilityNode* ByText(const std::string& t) {
            for (const auto& [id, n] : a11y.Nodes())
                if (!n.config.text.empty() && n.config.text.front() == t) return &n;
            return nullptr;
        }
        const AccessibilityNode* ByDescription(const std::string& t) {
            for (const auto& [id, n] : a11y.Nodes())
                if (!n.config.contentDescription.empty() && n.config.contentDescription.front() == t && !n.fake) return &n;
            return nullptr;
        }
        bool HasAction(const AccessibilityNodeInfo& info, int action) {
            return std::any_of(info.actions.begin(), info.actions.end(), [&](const auto& a) { return a.id == action; });
        }
    };
    Modifier Label(Modifier m, std::string s) {
        return Semantics(std::move(m), [s](SemanticsConfiguration& c) { c.text.push_back(s); });
    }
    bool Has(const std::vector<AccessibilityEvent>& events, int type, std::optional<int> change = std::nullopt, int id = a11y::kInvalidId) {
        return std::any_of(events.begin(), events.end(), [&](const AccessibilityEvent& e) {
            return e.type == type && (!change || e.contentChangeTypes == change) && (id == a11y::kInvalidId || e.id == id);
        });
    }
}

TEST(AccessibilityTreeIsUnmergedWithFakeNodes) {
    Harness h;
    h.Run([&] {
        Box(Semantics(SizeMod({}, Dp(100), Dp(40)), [](SemanticsConfiguration& c) {
            c.contentDescription = { "Send" };
            c.role = Role::Button;
            c.onClick = [] { return true; };
        }, true), Alignment::TopStart(), false, [&] { Box(Label(SizeMod({}, Dp(50), Dp(20)), "label")); });
    });
    const AccessibilityNode* button = h.ByDescription("Send");
    const AccessibilityNode* text = h.ByText("label");
    CHECK(button && text);
    if (!button || !text) return;
    // The text stays its own node under the merging button (Compose exports the unmerged tree).
    CHECK_EQ(text->parent, button->id);
    // Fake nodes: the content description first, the role last.
    CHECK_EQ(int(button->replacedChildren.size()), 3);
    if (button->replacedChildren.size() == 3) {
        CHECK_EQ(button->replacedChildren[0], button->id + a11y::kContentDescriptionFakeNodeIdOffset);
        CHECK_EQ(button->replacedChildren[1], text->id);
        CHECK_EQ(button->replacedChildren[2], button->id + a11y::kRoleFakeNodeIdOffset);
    }
    const auto info = h.a11y.CreateNodeInfo(button->id);
    CHECK(info.has_value());
    if (!info) return;
    CHECK(info->screenReaderFocusable);
    CHECK(info->clickable && h.HasAction(*info, a11y::Click));
    CHECK(!info->contentDescription);              // on the fake child instead
    CHECK_EQ(info->className, std::string("android.view.View"));   // the role is on its fake child
    const auto fake = h.a11y.CreateNodeInfo(button->id + a11y::kRoleFakeNodeIdOffset);
    CHECK(fake && fake->className == "android.widget.Button");
    const auto cd = h.a11y.CreateNodeInfo(button->id + a11y::kContentDescriptionFakeNodeIdOffset);
    CHECK(cd && cd->contentDescription == std::optional<std::string>("Send"));
    const auto t = h.a11y.CreateNodeInfo(text->id);
    CHECK(t && t->className == "android.widget.TextView" && t->text == std::optional<std::string>("label"));
    CHECK(t && !t->screenReaderFocusable);         // inside a merging node
}

TEST(AccessibilityTouchBoundsGrowToTheMinimumTarget) {
    Harness h;
    h.Run([&] {
        Box(Modifier{}, Alignment::TopStart(), false, [&] {
            Box(Semantics(SizeMod(OffsetMod({}, Dp(100), Dp(100)), Dp(20), Dp(20)), [](SemanticsConfiguration& c) {
                c.contentDescription = { "small" };
                c.onClick = [] { return true; };
            }, true));
        });
    });
    const AccessibilityNode* n = h.ByDescription("small");
    CHECK(n != nullptr);
    if (!n) return;
    CHECK(n->adjustedBounds == (IntRect{ 86, 86, 134, 134 }));   // 20 grown to 48 about its centre
    CHECK(n->boundsInRoot.left == 100 && n->boundsInRoot.right == 120);
}

TEST(AccessibilityDropsCoveredAndHiddenNodes) {
    Harness h;
    h.Run([&] {
        Box(SizeMod({}, Dp(100), Dp(100)), Alignment::TopStart(), false, [&] {
            Box(Label(SizeMod({}, Dp(50), Dp(50)), "under"));
            Box(Semantics(SizeMod({}, Dp(100), Dp(100)), [](SemanticsConfiguration& c) { c.contentDescription = { "cover" }; }));
            Box(Semantics(SizeMod({}, Dp(10), Dp(10)), [](SemanticsConfiguration& c) {
                c.text.push_back("hidden");
                c.hideFromAccessibility = true;
            }));
        });
    });
    CHECK(h.ByText("under") == nullptr);   // fully under the cover
    CHECK(h.ByDescription("cover") != nullptr);
    const AccessibilityNode* hidden = h.ByText("hidden");
    CHECK(hidden != nullptr);
    if (hidden) {
        const auto info = h.a11y.CreateNodeInfo(hidden->id);
        CHECK(info && !info->visibleToUser && !info->screenReaderFocusable && !info->importantForAccessibility);
    }
}

TEST(AContainerHidesWhatItCovers) {
    // isContainer, which Surface has: nothing to read of its own, but what lies fully under it is gone.
    Harness h;
    bool container = true;
    rt::State<int> version{ 0 };
    h.Run([&] {
        version.Get();
        Box(SizeMod({}, Dp(100), Dp(100)), Alignment::TopStart(), false, [&] {
            Box(Label(SizeMod({}, Dp(50), Dp(50)), "under"));
            Box(Semantics(SizeMod({}, Dp(100), Dp(100)), [&](SemanticsConfiguration& c) { c.isContainer = container; }), Alignment::TopStart(), false, [&] {
                Box(Label(SizeMod({}, Dp(20), Dp(20)), "inside"));
            });
        });
    });
    CHECK(h.ByText("under") == nullptr);
    CHECK(h.ByText("inside") != nullptr);
    container = false;
    version.Set(1);
    h.Pump();
    CHECK(h.ByText("under") != nullptr);
}

TEST(WhatIsNotFocusableDoesNotSaySo) {
    Harness h;
    h.Run([&] {
        Column(Modifier{}, [&] {
            Box(Focusable(Label(SizeMod({}, Dp(50), Dp(50)), "on"), Focusability::Always));
            Box(Focusable(Label(SizeMod({}, Dp(50), Dp(50)), "off"), Focusability::Never));
        });
    });
    const auto* on = h.ByText("on");
    const auto* off = h.ByText("off");
    CHECK(on && on->config.requestFocus);
    CHECK(off && !off->config.requestFocus && !off->config.focused);
}

TEST(AccessibilityStateDescriptionsAndRanges) {
    Harness h;
    float progress = 0.25f;
    h.Run([&] {
        Column(Modifier{}, [&] {
            Box(Semantics(SizeMod({}, Dp(50), Dp(20)), [](SemanticsConfiguration& c) {
                c.text.push_back("wifi");
                c.role = Role::Switch;
                c.toggleableState = 1;
            }));
            Box(Semantics(SizeMod({}, Dp(50), Dp(20)), [&](SemanticsConfiguration& c) {
                c.progressBarRangeInfo = ProgressBarRangeInfo{ progress, 0, 1, 0 };
                c.setProgress = [&](float v) { progress = v; return true; };
            }));
            Box(Semantics(SizeMod({}, Dp(50), Dp(20)), [](SemanticsConfiguration& c) {
                c.progressBarRangeInfo = ProgressBarRangeInfo::Indeterminate();
            }));
        });
    });
    const AccessibilityNode* sw = h.ByText("wifi");
    CHECK(sw != nullptr);
    if (sw) {
        const auto info = h.a11y.CreateNodeInfo(sw->id);
        CHECK(info && info->stateDescription == std::optional<std::string>("On") && info->checkable && info->checked == std::optional(true));
        CHECK(info && info->roleDescription == std::optional<std::string>("Switch"));
    }
    std::optional<AccessibilityNodeInfo> slider, spinner;
    for (const auto& [id, n] : h.a11y.Nodes()) {
        if (!n.config.progressBarRangeInfo) continue;
        if (n.config.setProgress) slider = h.a11y.CreateNodeInfo(id);
        else spinner = h.a11y.CreateNodeInfo(id);
    }
    CHECK(slider && slider->className == "android.widget.SeekBar" && slider->stateDescription == std::optional<std::string>("25 percent."));
    CHECK(slider && slider->rangeInfo && slider->rangeInfo->current == 0.25f);
    CHECK(slider && h.HasAction(*slider, a11y::ScrollForward) && h.HasAction(*slider, a11y::SetProgress));
    CHECK(spinner && spinner->className == "android.widget.ProgressBar" && spinner->stateDescription == std::optional<std::string>("In progress"));
    // Scroll forward steps a slider by a twentieth.
    if (slider) {
        CHECK(h.a11y.PerformAction(slider->id, a11y::ScrollForward));
        CHECK(std::abs(progress - 0.30f) < 1e-5f);
    }
}

TEST(AccessibilitySelectableGroupReportsCollectionAndItemInfo) {
    Harness h;
    h.Run([&] { Column(Modifier{}, [&] {
        Row(SelectableGroup(Modifier{}), [&] {
            for (int i = 0; i < 3; ++i)
                Box(Selectable(SizeMod({}, Dp(40), Dp(40)), i == 1, [] {}));
        });
        Column(Semantics(Modifier{}, [](SemanticsConfiguration& c) {
            c.collectionInfo = std::pair{ 2, 1 };
        }), [&] {
            Box(Semantics(SizeMod({}, Dp(10), Dp(10)), [](SemanticsConfiguration& c) {
                c.text.push_back("x");
                c.collectionItemInfo = CollectionItemInfo{ 1, 1, 0, 1 };
            }));
        });
    }); });
    int group = a11y::kInvalidId;
    std::vector<int> items;
    for (const auto& [id, n] : h.a11y.Nodes()) {
        if (n.config.selectableGroup) group = id;
        if (n.config.selected) items.push_back(id);
    }
    CHECK_EQ(int(items.size()), 3);
    const auto g = h.a11y.CreateNodeInfo(group);
    CHECK(g && g->collectionInfo == (std::pair<int, int>{ 1, 3 }));   // a row of three
    for (int id : items) {
        const auto info = h.a11y.CreateNodeInfo(id);
        CHECK(info && info->collectionItemInfo && info->collectionItemInfo->rowIndex == 0);
        CHECK(info && info->checkable && info->stateDescription);   // "Selected" / "Not selected"
    }
    const AccessibilityNode* x = h.ByText("x");
    CHECK(x != nullptr);
    if (x) {
        const auto info = h.a11y.CreateNodeInfo(x->id);
        CHECK(info && info->collectionItemInfo && info->collectionItemInfo->rowIndex == 1);
    }
}

TEST(AccessibilityTraversalOrderFollowsRowsAndIndices) {
    Harness h;
    h.Run([&] {
        Column(Modifier{}, [&] {
            Row(Modifier{}, [&] {
                Box(Label(SizeMod({}, Dp(40), Dp(20)), "a"));
                Box(Label(SizeMod({}, Dp(40), Dp(20)), "b"));
            });
            Box(Semantics(SizeMod({}, Dp(40), Dp(20)), [](SemanticsConfiguration& c) {
                c.text.push_back("first");
                c.traversalIndex = -1;
            }));
        });
    });
    const auto* a = h.ByText("a");
    const auto* b = h.ByText("b");
    const auto* first = h.ByText("first");
    CHECK(a && b && first);
    if (!a || !b || !first) return;
    const auto& before = h.a11y.TraversalBefore();
    CHECK(before.count(first->id) && before.at(first->id) == a->id);
    CHECK(before.count(a->id) && before.at(a->id) == b->id);
    const auto info = h.a11y.CreateNodeInfo(a->id);
    CHECK(info && info->traversalBefore == b->id && info->traversalAfter == first->id);
}

namespace {
    // AndroidComposeViewAccessibilityTraversalTest's layouts: boxes at given places, each a merging
    // node with its text.
    struct Placed { std::string text; float x, y, width, height; std::vector<Placed> children; bool clickable = false; };
    void Place(const std::vector<Placed>& nodes) {
        for (const Placed& n : nodes) {
            Modifier m = Semantics(SizeMod(WrapContent(OffsetMod({}, Dp(n.x), Dp(n.y)), Axis::Both, Alignment::TopStart(), true), Dp(n.width), Dp(n.height)), [n](SemanticsConfiguration& c) {
                c.text.push_back(n.text);
                if (n.clickable) c.onClick = [] { return true; };
            }, true);
            Box(m, Alignment::TopStart(), false, [n] { Place(n.children); }, rt::Key(n.text));
        }
    }
    // A clipped scroller of `height`, at `y`.
    void Scroller(float y, float width, float height, bool group, std::vector<Placed> rows) {
        Modifier m = ClipToBounds(SizeMod(OffsetMod({}, Dp(0), Dp(y)), Dp(width), Dp(height)));
        m = Semantics(std::move(m), [group](SemanticsConfiguration& c) {
            if (group) c.isTraversalGroup = true;
            c.verticalScrollAxisRange = ScrollAxisRange{ [] { return 40.0f; }, [] { return 100.0f; } };
        });
        Box(m, Alignment::TopStart(), false, [rows] { Place(rows); });
    }
    std::vector<std::string> Order(Harness& h, const std::string& first) {
        std::vector<std::string> out;
        const auto* n = h.ByText(first);
        const auto& before = h.a11y.TraversalBefore();
        for (int id = n ? n->id : -1; id >= 0;) {
            const auto it = h.a11y.Nodes().find(id);
            if (it != h.a11y.Nodes().end() && !it->second.config.text.empty()) out.push_back(it->second.config.text.front());
            const auto next = before.find(id);
            id = next == before.end() ? -1 : next->second;
        }
        return out;
    }
    using Texts = std::vector<std::string>;
}

TEST(AccessibilityReadsRowsCutOffByAScrollerInTheirOwnOrder) {
    {
        // Rows past the top and bottom; a button of each entirely scrolled out.
        Harness h;
        h.Run([&] {
            Box(Modifier{}, Alignment::TopStart(), false, [&] {
                Scroller(0, 100, 100, true, { { "row1", 0, -40, 100, 60, { { "row1 button", 70, 10, 20, 20, {} } } },
                                              { "row2", 0, 30, 100, 30, {} },
                                              { "row3", 0, 80, 100, 60, { { "expand", 40, 30, 20, 20, {} }, { "checkbox", 70, 15, 20, 40, {} } } } });
            });
        });
        CHECK(Order(h, "row1") == (Texts{ "row1", "row1 button", "row2", "row3", "expand", "checkbox" }));
    }
    {
        // A row scrolled up under a header outside the scroller reads after it.
        Harness h;
        h.Run([&] {
            Box(Semantics(SizeMod({}, Dp(100), Dp(140)), [](SemanticsConfiguration& c) { c.isTraversalGroup = true; }), Alignment::TopStart(), false, [&] {
                Place({ { "header", 50, 0, 50, 40, {} } });
                Scroller(40, 100, 100, false, { { "row1", 0, -30, 40, 60, { { "row1 button", 10, 5, 20, 20, {} } } }, { "row2", 0, 40, 40, 30, {} } });
            });
        });
        CHECK(Order(h, "header") == (Texts{ "header", "row1", "row1 button", "row2" }));
    }
    {
        // A tall card with two rows of buttons below the edge.
        Harness h;
        h.Run([&] {
            Box(Modifier{}, Alignment::TopStart(), false, [&] {
                Scroller(0, 100, 100, true, { { "card", 0, 40, 100, 150, { { "visible", 70, 10, 20, 20, {} }, { "upper", 70, 70, 20, 20, {} }, { "lower", 10, 120, 20, 20, {} } } } });
            });
        });
        CHECK(Order(h, "card") == (Texts{ "card", "visible", "upper", "lower" }));
    }
}

TEST(AccessibilityReportsScrolledOutChildrenOfAVisibleCard) {
    const auto bounds = [](Harness& h, const std::string& text) {
        const auto* n = h.ByText(text);
        return n ? n->adjustedBounds : IntRect{ -1, -1, -1, -1 };
    };
    const auto visible = [](Harness& h, const std::string& text) {
        const auto* n = h.ByText(text);
        const auto info = n ? h.a11y.CreateNodeInfo(n->id) : std::nullopt;
        return info && info->visibleToUser;
    };
    for (bool clickable : { false, true }) {
        Harness h;
        h.Run([&] {
            Box(Modifier{}, Alignment::TopStart(), false, [&] {
                // At 50 to 150 of a 100 high scroller.
                Scroller(0, 100, 100, false, { { "card", 0, 50, 100, 100, { { "seen", 0, 0, 100, 20, {} }, { "cut", 0, 35, 100, 20, {} }, { "gone", 0, 60, 100, 20, {} } }, clickable },
                                               { "outside", 0, 120, 100, 50, { { "its child", 0, 0, 20, 20, {} } } } });
            });
        });
        CHECK(bounds(h, "card") == (IntRect{ 0, 50, 100, 100 }));
        CHECK(bounds(h, "seen") == (IntRect{ 0, 50, 100, 70 }) && visible(h, "seen"));
        CHECK(bounds(h, "cut") == (IntRect{ 0, 85, 100, 100 }) && visible(h, "cut"));   // what is on screen of it
        CHECK(bounds(h, "gone") == (IntRect{ 0, 110, 100, 130 }) && !visible(h, "gone"));   // reported, whole
        CHECK(!h.ByText("outside") && !h.ByText("its child"));
    }
    {
        // A child scrolled out lies over a node above the scroller, but covers nothing there.
        Harness h;
        h.Run([&] {
            Box(Modifier{}, Alignment::TopStart(), false, [&] {
                Place({ { "above", 0, 0, 100, 100, {} } });
                Scroller(100, 100, 100, false, { { "card", 0, -100, 100, 200, { { "hidden part", 0, 0, 100, 100, {} }, { "shown part", 0, 100, 100, 100, {} } } } });
            });
        });
        CHECK(bounds(h, "above") == (IntRect{ 0, 0, 100, 100 }));
        CHECK(bounds(h, "hidden part") == (IntRect{ 0, 0, 100, 100 }) && !visible(h, "hidden part"));
        CHECK(bounds(h, "shown part") == (IntRect{ 0, 100, 100, 200 }) && visible(h, "shown part"));
    }
    {
        // An overlay over the lower half of the screen covers a card's child as it would any node.
        Harness h;
        h.Run([&] {
            Box(Modifier{}, Alignment::TopStart(), false, [&] {
                Scroller(0, 100, 100, false, { { "card", 0, -50, 100, 100, { { "child", 0, 50, 100, 50, {} } } } });
                Place({ { "overlay", 0, 25, 100, 25, {} } });
            });
        });
        CHECK(bounds(h, "child") == (IntRect{ 0, 0, 100, 25 }));
    }
    {
        // Nor does a visible child's touch target take from a node above the scroller.
        Harness h;
        h.owner.Config().minimumTouchTargetSize = Dp(40);
        h.Run([&] {
            Box(Modifier{}, Alignment::TopStart(), false, [&] {
                Place({ { "above", 60, 0, 20, 100, {} } });
                Scroller(100, 100, 100, false, { { "card", 0, -30, 100, 60, { { "button", 60, 30, 20, 20, {}, true } } } });
            });
        });
        CHECK(bounds(h, "above") == (IntRect{ 60, 0, 80, 100 }));
    }
}

TEST(AccessibilityTextTraversalMovesByWords) {
    Harness h;
    h.Run([&] { Box(Label(SizeMod({}, Dp(200), Dp(20)), "hello big world")); });
    const auto* n = h.ByText("hello big world");
    CHECK(n != nullptr);
    if (!n) return;
    const int id = n->id;
    const auto info = h.a11y.CreateNodeInfo(id);
    CHECK(info && (info->movementGranularities & a11y::Word) && h.HasAction(*info, a11y::NextAtMovementGranularity));
    h.a11y.TakeEvents();
    AccessibilityActionArgs args;
    args.granularity = a11y::Word;
    CHECK(h.a11y.PerformAction(id, a11y::NextAtMovementGranularity, args));
    auto events = h.a11y.TakeEvents();
    // The cursor moves to the end of "hello"; the traversed event names the word.
    CHECK(std::any_of(events.begin(), events.end(), [](const AccessibilityEvent& e) {
        return e.type == a11y::ViewTextSelectionChanged && e.fromIndex == 5 && e.toIndex == 5;
    }));
    CHECK(std::any_of(events.begin(), events.end(), [](const AccessibilityEvent& e) {
        return e.type == a11y::ViewTextTraversedAtMovementGranularity && e.fromIndex == 0 && e.toIndex == 5 && e.movementGranularity == a11y::Word;
    }));
    CHECK(h.a11y.PerformAction(id, a11y::NextAtMovementGranularity, args));
    events = h.a11y.TakeEvents();
    CHECK(std::any_of(events.begin(), events.end(), [](const AccessibilityEvent& e) {
        return e.type == a11y::ViewTextTraversedAtMovementGranularity && e.fromIndex == 6 && e.toIndex == 9;
    }));
    args.granularity = a11y::Character;
    CHECK(h.a11y.PerformAction(id, a11y::PreviousAtMovementGranularity, args));
    events = h.a11y.TakeEvents();
    CHECK(std::any_of(events.begin(), events.end(), [](const AccessibilityEvent& e) {
        return e.type == a11y::ViewTextTraversedAtMovementGranularity && e.fromIndex == 8 && e.toIndex == 9;
    }));
}

TEST(AccessibilityFocusClearsWhenItsNodeGoes) {
    // accessibilityFocus_clearedWhenFocusedNodeDetached / ...HiddenFromAccessibility / ...retained.
    for (bool leaves : { true, false }) {
        Harness h;
        rt::State<bool> gone{ false };
        rt::State<int> other{ 0 };
        h.Run([&] {
            Column(Modifier{}, [&] {
                Box(Label(SizeMod({}, Dp(50), Dp(20)), "other " + std::to_string(other.Get())), Alignment::TopStart(), false, {}, rt::Key(1));
                if (leaves && gone.Get()) return;
                Box(Semantics(SizeMod({}, Dp(50), Dp(20)), [hide = gone.Get()](SemanticsConfiguration& c) {
                    c.text.push_back("focused");
                    if (hide) c.hideFromAccessibility = true;
                }), Alignment::TopStart(), false, {}, rt::Key(2));
            });
        });
        const auto update = [&] {
            rt::Observation::ApplyChanges();
            h.d.RunPending();
            h.Pump();
            h.a11y.CheckForSemanticsChanges();
            return h.a11y.TakeEvents();
        };
        update();
        const auto* n = h.ByText("focused");
        CHECK(n);
        if (!n) return;
        const int id = n->id;
        CHECK(h.a11y.PerformAction(id, a11y::AccessibilityFocus));
        h.a11y.TakeEvents();
        other.Set(1);
        CHECK(!Has(update(), a11y::ViewAccessibilityFocusCleared));   // a change elsewhere keeps it
        gone.Set(true);
        CHECK(Has(update(), a11y::ViewAccessibilityFocusCleared));
        CHECK(!h.a11y.PerformAction(id, a11y::ClearAccessibilityFocus));   // nothing left to clear
    }
}

TEST(AccessibilityPropertyChangesSendEvents) {
    Harness h;
    rt::State<bool> onState(false), paneState(false);
    rt::State<int> actionsState(1);
    auto* on = &onState;
    auto* pane = &paneState;
    auto* actions = &actionsState;
    h.Run([&] {
        Column(Modifier{}, [&] {
            const bool checked = on->Get();
            Box(Semantics(SizeMod({}, Dp(50), Dp(20)), [checked](SemanticsConfiguration& c) {
                c.text.push_back("toggle");
                c.toggleableState = checked ? 1 : 0;
            }));
            const int n = actions->Get();
            Box(Semantics(SizeMod({}, Dp(50), Dp(20)), [n](SemanticsConfiguration& c) {
                c.text.push_back("menu");
                if (n >= 1) c.customActions.push_back({ "Archive", [] { return true; } });
                if (n >= 2) c.customActions.insert(c.customActions.begin(), { "Delete", [] { return true; } });
            }));
            if (pane->Get())
                Box(Semantics(SizeMod({}, Dp(50), Dp(20)), [](SemanticsConfiguration& c) { c.paneTitle = "Sheet"; }));
        });
    });
    h.a11y.CheckForSemanticsChanges();
    h.a11y.TakeEvents();
    const int toggle = h.ByText("toggle")->id;
    const int menu = h.ByText("menu")->id;
    auto first = h.a11y.CreateNodeInfo(menu);
    int archiveId = 0;
    for (const auto& a : first->actions) if (a.label == std::optional<std::string>("Archive")) archiveId = a.id;
    CHECK_EQ(archiveId, a11y::kCustomActionIdBase);

    on->Set(true);
    pane->Set(true);
    actions->Set(2);
    h.Pump();
    h.a11y.CheckForSemanticsChanges();
    auto events = h.a11y.TakeEvents();
    CHECK(Has(events, a11y::WindowContentChanged, a11y::Checked, toggle));
    CHECK(Has(events, a11y::WindowStateChanged, a11y::PaneAppeared));
    CHECK(Has(events, a11y::WindowContentChanged, a11y::Undefined, menu));   // the custom actions changed
    // "Archive" keeps its id; "Delete" takes the next free one.
    const auto info = h.a11y.CreateNodeInfo(menu);
    for (const auto& a : info->actions) {
        if (a.label == std::optional<std::string>("Archive")) CHECK_EQ(a.id, a11y::kCustomActionIdBase);
        if (a.label == std::optional<std::string>("Delete")) CHECK_EQ(a.id, a11y::kCustomActionIdBase + 1);
    }

    pane->Set(false);
    h.Pump();
    h.a11y.CheckForSemanticsChanges();
    events = h.a11y.TakeEvents();
    CHECK(Has(events, a11y::WindowStateChanged, a11y::PaneDisappeared));
}

TEST(AccessibilityScrollEventsReportRangesAndForwardDeltas) {
    Harness h;
    ScrollState state;
    h.Run([&] {
        Box(Modifier{}, Alignment::TopStart(), false, [&] {
            Column(VerticalScroll(SizeMod({}, Dp(100), Dp(100)), state), [&] {
                for (int i = 0; i < 10; ++i) Box(SizeMod(Modifier{}, Dp(100), Dp(50)), Alignment::TopStart(), false, {}, rt::Key(i));
            });
        });
    });
    h.a11y.CheckForSemanticsChanges();   // the first copy
    h.a11y.CheckForSemanticsChanges();   // observing the scroller
    h.a11y.FlushBoundsUpdates();
    h.a11y.TakeEvents();
    h.Touch(PointerEventType::Press, 50, 90, true, 0);
    h.Touch(PointerEventType::Move, 50, 70, true, 100);
    h.Touch(PointerEventType::Move, 50, 40, true, 200);
    h.Touch(PointerEventType::Release, 50, 40, false, 400);
    CHECK(h.a11y.HasPendingBoundsUpdates());
    h.a11y.FlushBoundsUpdates();
    auto events = h.a11y.TakeEvents();
    const auto scrolled = std::find_if(events.begin(), events.end(), [](const AccessibilityEvent& e) { return e.type == a11y::ViewScrolled; });
    CHECK(scrolled != events.end());
    if (scrolled != events.end()) {
        CHECK(!scrolled->scrollX && scrolled->scrollY == std::optional(42) && scrolled->maxScrollY == std::optional(400));
        CHECK_EQ(scrolled->scrollDeltaY, 42);   // finger up = forward = positive
        CHECK_EQ(scrolled->scrollDeltaX, 0);
    }
    CHECK(Has(events, a11y::WindowContentChanged, a11y::Subtree));
    // A programmatic scroll reports its range without a pixel delta.
    state.ScrollTo(10);
    h.Pump();
    h.a11y.FlushBoundsUpdates();
    events = h.a11y.TakeEvents();
    const auto again = std::find_if(events.begin(), events.end(), [](const AccessibilityEvent& e) { return e.type == a11y::ViewScrolled; });
    CHECK(again != events.end() && again->scrollY == std::optional(10) && again->scrollDeltaY == 0);
    // Scroll actions page by the viewport.
    int scroller = a11y::kInvalidId;
    for (const auto& [id, n] : h.a11y.Nodes()) if (n.config.verticalScrollAxisRange) scroller = id;
    const auto info = h.a11y.CreateNodeInfo(scroller);
    CHECK(info && info->className == "android.widget.ScrollView" && info->scrollable);
    CHECK(info && h.HasAction(*info, a11y::ScrollDown) && h.HasAction(*info, a11y::ScrollUp));
    CHECK(h.a11y.PerformAction(scroller, a11y::ScrollForward));
    h.d.RunPending();
    h.Frames(60);
    CHECK_EQ(state.Value(), 110);
}

TEST(AccessibilityShowOnScreenScrollsTheItemIn) {
    Harness h;
    ScrollState state;
    h.Run([&] {
        Box(Modifier{}, Alignment::TopStart(), false, [&] { Column(VerticalScroll(SizeMod({}, Dp(100), Dp(100)), state), [&] {
            for (int i = 0; i < 10; ++i) Box(Semantics(SizeMod(Modifier{}, Dp(100), Dp(50)), [i](SemanticsConfiguration& c) {
                c.text.push_back("item " + std::to_string(i));
                c.onClick = [] { return true; };
            }, true), Alignment::TopStart(), false, {}, rt::Key(i));
        }); });
    });
    // Item 1 (50..100) partly scrolled off the top: showing it brings its top back.
    state.ScrollTo(70);
    h.Pump();
    const auto* partial = h.ByText("item 1");
    CHECK(partial != nullptr);
    if (!partial) return;
    // Clipped by the scroller; the touch bounds keep 48 px (calculateMinimumTouchTargetOffset).
    CHECK(partial->boundsInRoot.top == 0 && partial->boundsInRoot.bottom == 30);
    CHECK(partial->adjustedBounds == (IntRect{ 0, 0, 100, 30 }));
    CHECK(h.a11y.PerformAction(partial->id, a11y::ShowOnScreen));
    h.d.RunPending();
    h.Frames(60);
    CHECK_EQ(state.Value(), 50);
}

TEST(AccessibilityHoverFindsTheDeepestImportantNode) {
    Harness h;
    h.Run([&] {
        Box(Semantics(SizeMod({}, Dp(100), Dp(100)), [](SemanticsConfiguration& c) {
            c.onClick = [] { return true; };
        }, true), Alignment::TopStart(), false, [&] { Box(Label(SizeMod({}, Dp(50), Dp(50)), "inner")); });
    });
    const auto* inner = h.ByText("inner");
    CHECK(inner && h.a11y.HitTest(10, 10) == inner->id);
    CHECK(h.a11y.HitTest(80, 80) == inner->parent);
    CHECK(h.a11y.DispatchHover(9, 10, 10));
    const auto events = h.a11y.TakeEvents();
    CHECK(inner && Has(events, a11y::ViewHoverEnter, std::nullopt, inner->id));
}

TEST(AccessibilityStringsComeFromTheLocale) {
    const auto de = a11y::Strings::ForLocale("de-DE");
    CHECK_EQ(de.stateOn, std::string("An"));
    const auto en = a11y::Strings::ForLocale("xx");
    CHECK_EQ(en.notSelected, std::string("Not selected"));
}

TEST(AccessibilityTextChangesCarryTheImeChangeTypes) {
    Harness h;
    rt::State<std::string> textState("ab");
    rt::State<bool> composing(false);
    auto* text = &textState;
    auto* comp = &composing;
    h.Run([&] {
        const std::string t = text->Get();
        const bool c = comp->Get();
        Box(Semantics(SizeMod({}, Dp(50), Dp(20)), [t, c](SemanticsConfiguration& s) {
            s.testTag = "field";
            s.editableText = t;
            s.setText = [](const std::string&) { return true; };
            if (c) s.textCompositionRange = std::make_pair(2, 3);
            s.inputTextSuggestionState = InputTextSuggestionState{ true, c };
        }));
    });
    h.a11y.CheckForSemanticsChanges();
    h.a11y.TakeEvents();
    text->Set("abc");
    comp->Set(true);
    h.Pump();
    h.a11y.CheckForSemanticsChanges();
    bool found = false;
    for (const auto& e : h.a11y.TakeEvents())
        if (e.type == a11y::ViewTextChanged) { found = true; CHECK(e.textChangeTypes == std::optional<int>(1 | 2 | 4)); }
    CHECK(found);
}

TEST(AccessibilityRenderingInfoReportsTheBackgroundColour) {
    // BackgroundNode.applySemantics + Api37Impl.setExtraRenderingInfo: a solid background's colour
    // (times the modifier's alpha) and its shape; a gradient has no single colour.
    Harness h;
    const auto gradient = gfx::Brush::LinearGradient({ Color(0xFFFF0000u), Color(0xFF0000FFu) });
    h.Run([&] {
        Column(Modifier{}, [&] {
            Box(Label(Background(SizeMod({}, Dp(40), Dp(20)), Color(0xFF336699u), CornerShape::Rounded(Dp(4))), "solid"));
            Box(Label(Background(SizeMod({}, Dp(40), Dp(20)), gfx::Brush::SolidColor(Color(0xFF00FF00u)), CornerShape{}, 0.5f), "half"));
            Box(Label(Background(SizeMod({}, Dp(40), Dp(20)), gradient), "gradient"));
            Box(Label(SizeMod({}, Dp(40), Dp(20)), "plain"));
        });
    });
    const auto rendering = [&](const std::string& text) -> std::optional<AccessibilityExtraData::RenderingInfo> {
        const AccessibilityNode* n = h.ByText(text);
        if (!n) return std::nullopt;
        const auto info = h.a11y.CreateNodeInfo(n->id);
        CHECK(info && std::ranges::count(info->extraDataKeys, std::string(a11y::kExtraDataRenderingInfoKey)) == 1);
        return h.a11y.ExtraData(n->id, a11y::kExtraDataRenderingInfoKey, {}).renderingInfo;
    };
    const auto solid = rendering("solid");
    CHECK(solid && solid->backgroundColor == Color(0xFF336699u) && !solid->textColor && !solid->linkTextColor);
    const AccessibilityNode* solidNode = h.ByText("solid");
    CHECK(solidNode && solidNode->config.shape != nullptr);
    const auto half = rendering("half");
    CHECK(half && half->backgroundColor == Color(0x8000FF00u));
    const auto grad = rendering("gradient");
    CHECK(grad && !grad->backgroundColor);
    const AccessibilityNode* plain = h.ByText("plain");
    CHECK(plain && !plain->config.backgroundColor && !plain->config.shape);
}

TEST(AccessibilityShapeComesFromLayersThatClip) {
    // SimpleGraphicsLayerModifier / BlurNode applySemantics: the shape of a layer that clips to
    // it; one that only has a shape (for its shadow, say) gives none.
    Harness h;
    const auto rounded = RoundedCorner(Dp(6));
    rt::State<bool> clips{ true };
    h.Run([&] {
        Column(Modifier{}, [&] {
            GraphicsLayerParams shapeOnly;
            shapeOnly.clipShape = rounded;
            Box(Label(Clip(SizeMod({}, Dp(40), Dp(20)), rounded), "clip"));
            Box(Label(GraphicsLayer(SizeMod({}, Dp(40), Dp(20)), shapeOnly), "shape only"));
            Box(Label(GraphicsLayer(SizeMod({}, Dp(40), Dp(20)), [&](GraphicsLayerParams& p) { p.clip = clips.Get(); p.clipShape = rounded; }), "block"));
            Box(Label(Blur(SizeMod({}, Dp(40), Dp(20)), Dp(4), BlurredEdgeTreatment::Of(rounded)), "blur"));
            Box(Label(BackdropBlur(SizeMod({}, Dp(40), Dp(20)), Dp(4), BlurredEdgeTreatment::Of(rounded)), "backdrop"));
            Box(Label(BackdropBlur(SizeMod({}, Dp(40), Dp(20)), Dp(4), BlurredEdgeTreatment::Unbounded()), "unbounded"));
        });
    });
    const auto shape = [&](const char* text) -> std::shared_ptr<const gfx::Shape> {
        const AccessibilityNode* n = h.ByText(text);
        CHECK(n);
        return n ? n->config.shape : nullptr;
    };
    for (const char* text : { "clip", "block", "blur", "backdrop" }) CHECK(shape(text) == rounded);
    CHECK(!shape("shape only") && !shape("unbounded"));
    clips.Set(false);
    h.Pump();
    CHECK(!shape("block"));
}

TEST(AccessibilityShapeIsPlacedAtItsModifierWithTheRealOutline) {
    // calculateShapeBoundsInRoot and Outline.toRegion: the shape modifier's unclipped bounds,
    // not the node's, and the path itself rather than its bounding box.
    Harness h;
    const auto triangle = std::make_shared<gfx::GenericShape>([](gfx::Path& p, Size s, LayoutDirection) {
        p.MoveTo(0, 0); p.LineTo(s.width, 0); p.LineTo(0, s.height); p.Close();
    });
    const auto shaped = [&](Modifier m, std::shared_ptr<const gfx::Shape> s) {
        return Semantics(std::move(m), [s](SemanticsConfiguration& c) { c.shape = s; });
    };
    h.Run([&] {
        Column(ClipToBounds(SizeMod({}, Dp(60), Dp(100))), [&] {
            Box(shaped(Padding(Label({}, "triangle"), Dp(10)), triangle), Alignment::TopStart(), false, [] { Box(SizeMod({}, Dp(20), Dp(20))); });
            Box(shaped(RequiredSize(Label({}, "clipped"), Dp(80), Dp(20)), RoundedCorner(Dp(4))));
        });
    });
    const auto extra = [&](const char* text, const char* key) {
        const AccessibilityNode* n = h.ByText(text);
        CHECK(n != nullptr);
        return n ? h.a11y.ExtraData(n->id, key, {}) : AccessibilityExtraData{};
    };
    const auto region = extra("triangle", a11y::kExtraDataShapeRegionKey);
    CHECK_EQ(int(region.shapeOutline.size()), 1);
    if (region.shapeOutline.size() == 1) {
        const auto& pts = region.shapeOutline[0].points;
        CHECK(std::ranges::find(pts, Offset{ 10, 10 }) != pts.end());
        CHECK(std::ranges::find(pts, Offset{ 30, 10 }) != pts.end());
        CHECK(std::ranges::find(pts, Offset{ 30, 30 }) == pts.end());
    }
    const auto rounded = extra("clipped", a11y::kExtraDataShapeTypeKey);
    CHECK(rounded.shapeRect && rounded.shapeRect->Width() == 80 && rounded.shapeRect->Height() == 20);
}

// A layer that moves and clips cuts its content where it moved it to.
TEST(AMovedClippingLayerKeepsItsContentVisible) {
    Harness h;
    h.Run([&] {
        Box(GraphicsLayer(SizeMod({}, Dp(40), Dp(40)), [](GraphicsLayerParams& p) { p.clip = true; p.translationX = 100; }), Alignment::TopStart(), false,
            [&] { Box(Label(SizeMod({}, Dp(20), Dp(20)), "moved")); });
    });
    const AccessibilityNode* n = h.ByText("moved");
    CHECK(n);
    if (n) CHECK_EQ(n->boundsInRoot, (Rect{ 100, 0, 120, 20 }));
}

// A link is a span of its text for screen readers, not a node of its own.
TEST(ALinkIsToldAsPartOfItsText) {
    Harness h;
    h.Run([&] {
        text::AnnotatedStringBuilder b;
        b.Append("read ");
        b.WithLink(text::LinkAnnotation::Url("https://test.invalid/"), [&] { b.Append("help"); });
        BasicText(b.ToAnnotatedString());
    });
    const AccessibilityNode* n = h.ByText("read help");
    CHECK(n && n->children.empty() && n->config.textSpans.size() == 1);
    CHECK(!h.ByText("help"));
}

// A popup is a window of its own: what is in it cannot be touched outside of it.
TEST(ASmallThingInAPopupIsTouchedOnlyInsideThePopup) {
    Harness h;
    h.Run([&] {
        Box(OffsetMod(SizeMod({}, Dp(100), Dp(100)), Dp(100), Dp(100)), Alignment::TopStart(), false, [&] {
            Popup(Alignment::TopStart(), {}, {}, {}, [&] { Box(Clickable(Label(SizeMod({}, Dp(20), Dp(20)), "small"), [] {})); });
        });
    });
    h.Pump();
    const AccessibilityNode* n = h.ByText("small");
    CHECK(n);
    if (n) CHECK_EQ(n->touchBoundsInRoot, (Rect{ 100, 100, 120, 120 }));
}

// A layer is laid on what it wraps (placeWithLayer): a clip cuts at the size that measured, also where that overflows.
TEST(AClipBeforeAnOverflowingSizeCutsAtThatSize) {
    Harness h;
    Size block, shape;
    h.Run([&] {
        Box(OffsetMod({}, Dp(100), Dp(100)), Alignment::TopStart(), false, [&] {
            Box(SizeMod({}, Dp(40), Dp(20)), Alignment::TopStart(), false, [&] {
                Box(Label(RequiredSize(GraphicsLayer({}, [&](GraphicsLayerParams& p) {
                    block = p.size;
                    p.clip = true;
                    p.clipShape = std::make_shared<gfx::GenericShape>([&](gfx::Path& path, Size s, LayoutDirection) { shape = s; path.AddRect({ 0, 0, s.width, s.height }); });
                }), Dp(60), Dp(80)), "big"));
            });
        });
    });
    h.owner.Draw(DrawTarget{});
    const Size real{ 60, 80 };
    CHECK(block == real && shape == real);
    const AccessibilityNode* n = h.ByText("big");
    CHECK(n);
    if (n) CHECK_EQ(n->boundsInRoot, (Rect{ 90, 70, 150, 150 }));
}

// A popup that takes the focus is a touch-modal window in Compose: Android hides the windows under it from screen readers.
TEST(OnlyAPopupThatTakesTheFocusHidesWhatIsUnderIt) {
    for (bool focusable : { false, true }) {
        Harness h;
        h.Run([&] {
            Box(Label(SizeMod({}, Dp(300), Dp(20)), "under"));
            Popup(Alignment::TopStart(), IntOffset{ 0, 100 }, {}, PopupProperties{ .focusable = focusable }, [&] { Box(Label(SizeMod({}, Dp(20), Dp(20)), "menu")); });
        });
        h.Pump();
        CHECK(h.ByText("menu"));
        CHECK_EQ(h.ByText("under") == nullptr, focusable);
        int kept = 0;
        for (const auto& [id, n] : h.owner.Accessibility().ServiceNodes()) kept += !n.config.text.empty();
        CHECK_EQ(kept, 2);
    }
}

// The anchor stays first for a backward selection, as TextView reports it (TalkBack needs it so);
// what only autofill reads is no change for a screen reader.
TEST(AccessibilityReportsABackwardSelectionAsItIsAndNoAutofillChanges) {
    Harness h;
    rt::State<int> end{ 4 };
    rt::State<std::string> typed{ "a" };
    h.Run([&] {
        Box(Semantics(SizeMod({}, Dp(200), Dp(20)), [e = end.Get(), t = typed.Get()](SemanticsConfiguration& c) {
            c.editableText = "hello";
            c.contentDescription = {};
            c.textSelection = std::pair(4, e);
            c.inputText = t;
            c.contentType = std::vector<std::string>{ t };
        }));
    });
    int id = -1;
    for (const auto& [i, n] : h.a11y.Nodes()) if (n.config.editableText) id = i;
    CHECK(id != -1);
    h.Pump();
    h.a11y.CheckForSemanticsChanges();
    h.a11y.TakeEvents();
    end.Set(1);
    h.Pump();
    h.a11y.CheckForSemanticsChanges();
    auto events = h.a11y.TakeEvents();
    CHECK(std::any_of(events.begin(), events.end(), [](const AccessibilityEvent& e) {
        return e.type == a11y::ViewTextSelectionChanged && e.fromIndex == 4 && e.toIndex == 1;
    }));
    const auto info = h.a11y.CreateNodeInfo(id);
    CHECK(info && info->textSelection == std::pair(4, 1));
    typed.Set("b");
    h.Pump();
    h.a11y.CheckForSemanticsChanges();
    CHECK(h.a11y.TakeEvents().empty());
}
