#pragma once

// Ready-made glass controls: buttons, toolbars, a tab bar, a switch, a slider, a menu that grows
// out of its button and a sheet. All are controlled: they show the value they are given and
// report what the user asks for.

#include "kiln/foundation/Compose.h"
#include "kiln/glass/Glass.h"

#include <kiln/Function.h>
#include <string>
#include <vector>

namespace kiln::glass {

    // The colour of what is chosen or on, and of GlassStyle::Tint where a part tints itself.
    inline rt::Local<Color> LocalGlassAccent{ Color(0xFF0A6CFFu) };
    // The colour to draw content with inside a part: what reads on its glass.
    inline rt::Local<Color> LocalGlassContentColor{ Color::Unspecified() };
    // The look of menus and sheets that have none of their own: they hold more words than a button
    // does, over other words. Unset: frosted.
    inline rt::Local<std::optional<GlassLook>> LocalGlassPanelLook{ std::nullopt };
    // The look of a tab bar without its own: its small labels need the page behind them softer.
    // Unset: the look of the rest, blurred at least as much as GlassLook::Soft and a little more.
    inline rt::Local<std::optional<GlassLook>> LocalGlassBarLook{ std::nullopt };
    // Text in that colour.
    void GlassText(const std::string& text, float size = 16, bool bold = false, Modifier m = {});

    struct GlassButtonOptions {
        GlassStyle style = GlassStyle{}.Interactive();
        CornerShape shape = CornerShape::Pill();
        bool enabled = true;
        std::string label;   // what accessibility reads, for a button without text
    };
    // At least 48 dp each way. Inside a GlassButtonGroup it has no glass of its own.
    void GlassButton(kiln::Function<void()> onClick, kiln::Function<void()> content, Modifier m = {}, GlassButtonOptions options = {});
    // Buttons side by side on one piece of glass.
    void GlassButtonGroup(kiln::Function<void()> content, Modifier m = {}, GlassStyle style = {});

    // A row of buttons and groups over the top or bottom of a screen, apart from each other
    // unless `arrangement` says otherwise.
    void GlassToolbar(kiln::Function<void()> content, Modifier m = {}, foundation::Arrangement arrangement = foundation::Arrangement::SpaceBetween());

    struct GlassTab {
        std::string label;
        kiln::Function<void(Color)> icon;   // drawn in the colour given, about 24 dp
    };
    // The chosen tab's mark lifts into a drop of glass while it moves and can be dragged along.
    void GlassTabBar(int selected, kiln::Function<void(int)> onSelect, std::vector<GlassTab> tabs, Modifier m = {}, GlassStyle style = {});

    void GlassSwitch(bool checked, kiln::Function<void(bool)> onCheckedChange, Modifier m = {}, bool enabled = true);

    struct GlassSliderOptions {
        float start = 0, end = 1;
        bool enabled = true;
        kiln::Function<void()> onValueChangeFinished;
    };
    void GlassSlider(float value, kiln::Function<void(float)> onValueChange, Modifier m = {}, GlassSliderOptions options = {});

    struct GlassMenuOptions {
        GlassStyle style = GlassStyle{};
        Dp width{ 250 };
        Dp corner{ 28 };
    };
    // `anchor` (a GlassButton) turns into the menu while `expanded`, and back.
    void GlassMenu(bool expanded, kiln::Function<void()> onDismissRequest, kiln::Function<void()> anchor, kiln::Function<void()> content,
                   Modifier m = {}, GlassMenuOptions options = {});
    // Closes the menu once clicked. `icon` as a GlassTab's.
    void GlassMenuItem(const std::string& text, kiln::Function<void()> onClick, kiln::Function<void(Color)> icon = {}, bool destructive = false,
                       bool enabled = true);

    struct GlassSheetOptions {
        GlassStyle style = GlassStyle{};
        Dp corner{ 36 };
        float scrim = 0.18f;
    };
    // A panel from the bottom, over a dimmed app. Dragging it down, a press outside it and back
    // ask to dismiss it.
    void GlassSheet(bool visible, kiln::Function<void()> onDismissRequest, kiln::Function<void()> content, GlassSheetOptions options = {});

}
