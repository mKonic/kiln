// A component that animates composes itself again, not what is around it: every Material
// component here is hovered, pressed, held and released while the scope around it is watched.
#include "Check.h"

#include "kiln/foundation/Semantics.h"
#include "kiln/material3/AppBar.h"
#include "kiln/material3/Button.h"
#include "kiln/material3/Card.h"
#include "kiln/material3/Checkbox.h"
#include "kiln/material3/Chip.h"
#include "kiln/material3/FloatingActionButton.h"
#include "kiln/material3/IconButton.h"
#include "kiln/material3/ListItem.h"
#include "kiln/material3/MaterialTheme.h"
#include "kiln/material3/Menu.h"
#include "kiln/material3/NavigationBar.h"
#include "kiln/material3/NavigationDrawer.h"
#include "kiln/material3/NavigationRail.h"
#include "kiln/material3/RadioButton.h"
#include "kiln/material3/SegmentedButton.h"
#include "kiln/material3/Slider.h"
#include "kiln/material3/SplitButton.h"
#include "kiln/material3/Switch.h"
#include "kiln/material3/Tab.h"
#include "kiln/material3/Text.h"
#include "kiln/material3/TextField.h"
#include "kiln/material3/ToggleButton.h"
#include "kiln/test/ComposeUiTest.h"

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::material3;
using namespace kiln::test;
using ui::Modifier;

namespace {
    // How often the code around the component runs: while a mouse uses it, and when `on` changes.
    struct Runs { int used = 0, changed = 0; };
    Runs Around(const kiln::Function<void(bool on)>& component) {
        Runs out;
        int runs = 0;
        RunComposeUiTest([&](ComposeUiTest& t) {
            rt::State<bool> on(false);
            t.SetContent([&] {
                MaterialTheme([&] {
                    Column(TestTag(Modifier{}, "around"), [&] {
                        ++runs;
                        component(on.Get());
                    });
                });
            });
            t.WaitForIdle();
            t.MainClock().autoAdvance = false;   // a text field's cursor never rests
            const auto mouse = [&](auto&& f) {
                t.OnNodeWithTag("around").PerformMouseInput(f);
                t.MainClock().AdvanceTimeBy(1000);
            };
            runs = 0;
            mouse([](auto& m) { m.MoveTo({ 24, 24 }); });
            mouse([](auto& m) { m.Press(); });
            mouse([](auto& m) { m.Release(); });
            mouse([](auto& m) { m.MoveTo({ 600, 600 }); });
            out.used = runs;
            runs = 0;
            on.Set(true);
            t.MainClock().AdvanceTimeBy(1000);
            out.changed = runs;
        });
        return out;
    }

    void Label() { Text("Label"); }
    const kiln::Function<void()> kClick = [] {};
    const kiln::Function<void(bool)> kChange = [](bool) {};
}

TEST(AnimatingComponentsDoNotComposeWhatIsAroundThem) {
    struct Case { const char* name; kiln::Function<void(bool)> component; };
    const Case cases[] = {
        { "Button", [](bool on) { ButtonOptions o; o.enabled = !on; Button(kClick, {}, o, Label); } },
        { "Button with shapes", [](bool) { ButtonOptions o; o.shapes = ButtonDefaults::shapes(); Button(kClick, {}, o, Label); } },
        { "ElevatedButton", [](bool) { ElevatedButton(kClick, {}, {}, Label); } },
        { "Card", [](bool) { Card(kClick, {}, {}, Label); } },
        { "ElevatedCard", [](bool) { ElevatedCard(kClick, {}, {}, Label); } },
        { "OutlinedCard", [](bool) { OutlinedCard(kClick, {}, {}, Label); } },
        { "Checkbox", [](bool on) { Checkbox(on, kChange); } },
        { "ElevatedAssistChip", [](bool) { ElevatedAssistChip(kClick, Label); } },
        { "FilterChip", [](bool on) { FilterChip(on, kClick, Label); } },
        { "ElevatedFilterChip", [](bool on) { ElevatedFilterChip(on, kClick, Label); } },
        { "InputChip", [](bool on) { InputChip(on, kClick, Label); } },
        { "FloatingActionButton", [](bool) { FloatingActionButton(kClick, {}, {}, Label); } },
        { "ExtendedFloatingActionButton", [](bool on) { ExtendedFloatingActionButton(Label, Label, kClick, {}, !on); } },
        { "IconButton", [](bool) { IconButton(kClick, {}, {}, Label); } },
        { "IconButton with shapes", [](bool) { IconButtonOptions o; o.shapes = IconButtonDefaults::shapes(); FilledIconButton(kClick, {}, o, Label); } },
        { "FilledIconToggleButton", [](bool on) { FilledIconToggleButton(on, kChange, {}, {}, Label); } },
        { "ListItem", [](bool on) { ListItem(on, kClick, {}, {}, Label); } },
        { "DropdownMenuItem", [](bool on) { SelectableDropdownMenuItem(on, kClick, Label, MenuDefaults::itemShapes(), {}, {}); } },
        { "NavigationBarItem", [](bool on) { NavigationBar({}, {}, [on] { NavigationBarItem(on, kClick, Label, {}, { .label = Label }); }); } },
        { "NavigationRailItem", [](bool on) { NavigationRailItem(on, kClick, Label, {}, { .label = Label }); } },
        { "NavigationDrawerItem", [](bool on) { NavigationDrawerItem(Label, on, kClick); } },
        { "RadioButton", [](bool on) { RadioButton(on, kClick); } },
        { "SegmentedButton", [](bool on) { SingleChoiceSegmentedButtonRow({}, [on] { SegmentedButton(on, kClick, RectangleShape(), Label); }); } },
        { "Slider", [](bool) { auto& state = *rt::Composition::Current()->Remember<std::shared_ptr<SliderState>>([] { return std::make_shared<SliderState>(); }); Slider(state, [](float) {}); } },
        { "Switch", [](bool on) { Switch(on, kChange); } },
        { "Tab", [](bool on) { Tab(on, kClick, {}, Label, {}); } },
        { "TextField", [](bool) { TextFieldOptions o; o.label = [](const TextFieldLabelScope&) { Label(); }; TextField(RememberTextFieldState(), {}, o); } },
        { "OutlinedTextField", [](bool on) { OutlinedTextField(RememberTextFieldState(), {}, { .isError = on }); } },
        { "ToggleButton", [](bool on) { ToggleButton(on, kChange, {}, {}, Label); } },
        { "ElevatedToggleButton", [](bool on) { ElevatedToggleButton(on, kChange, {}, {}, Label); } },
    };
    for (const Case& c : cases) {
        const Runs runs = Around(c.component);
        if (runs.used != 0 || runs.changed > 1) std::printf("%s: %d while used, %d after a change\n", c.name, runs.used, runs.changed);
        CHECK_EQ(runs.used, 0);
        CHECK(runs.changed <= 1);
    }
}
