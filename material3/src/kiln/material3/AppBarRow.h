#pragma once

// AppBarRow.kt, AppBarColumn.kt, AppBarDsl.kt: a row (or column) of app bar items that moves the
// items that do not fit, or are past maxItemCount, into an overflow menu.

#include "kiln/foundation/Interaction.h"
#include <kiln/Function.h>
#include "kiln/LongLived.h"
#include "kiln/foundation/Shapes.h"
#include "kiln/material3/IconButton.h"
#include "kiln/runtime/State.h"
#include "kiln/ui/Modifier.h"

#include <climits>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::material3 {

    // The overflow menu's state.
    class AppBarMenuState : public LongLived {
    public:
        bool IsShowing() const { return m_Showing.Get(); }   // observable
        void Dismiss() { m_Showing.Set(false); }
        void Show() { m_Showing.Set(true); }

    private:
        rt::State<bool> m_Showing{ false };
    };

    namespace internal {
        // An item: how it shows in the bar and how in the overflow menu.
        struct AppBarItem {
            kiln::Function<void()> appbarContent;
            kiln::Function<void(AppBarMenuState&)> menuContent;
        };
    }

    // AppBarScope (AppBarRowScope, AppBarColumnScope): what the content adds items with.
    class AppBarScope {
    public:
        // An IconButton with a tooltip; in the menu an item that runs onClick and closes the menu.
        void ClickableItem(kiln::Function<void()> onClick, kiln::Function<void()> icon, std::string label, bool enabled = true);
        // An IconToggleButton with a tooltip; in the menu an item that flips it.
        void ToggleableItem(bool checked, kiln::Function<void(bool)> onCheckedChange, kiln::Function<void()> icon, std::string label,
                            bool enabled = true);
        void CustomItem(kiln::Function<void()> appbarContent, kiln::Function<void(AppBarMenuState&)> menuContent);

        const std::vector<internal::AppBarItem>& Items() const { return m_Items; }

    private:
        std::vector<internal::AppBarItem> m_Items;
    };
    using AppBarRowScope = AppBarScope;
    using AppBarColumnScope = AppBarScope;

    // Unset overflowIndicator: AppBarOverflowIndicator. With more items than maxItemCount, at most
    // maxItemCount - 1 show, the last place going to the indicator.
    void AppBarRow(const ui::Modifier& modifier, kiln::Function<void(AppBarMenuState&)> overflowIndicator, int maxItemCount,
                   kiln::Function<void(AppBarScope&)> content);
    inline void AppBarRow(const ui::Modifier& modifier, kiln::Function<void(AppBarScope&)> content) {
        AppBarRow(modifier, {}, INT_MAX, std::move(content));
    }
    void AppBarColumn(const ui::Modifier& modifier, kiln::Function<void(AppBarMenuState&)> overflowIndicator, int maxItemCount,
                      kiln::Function<void(AppBarScope&)> content);
    inline void AppBarColumn(const ui::Modifier& modifier, kiln::Function<void(AppBarScope&)> content) {
        AppBarColumn(modifier, {}, INT_MAX, std::move(content));
    }

    // The default overflow indicator: a "More options" IconButton (with a tooltip) that toggles
    // the menu.
    struct AppBarOverflowIndicatorOptions {
        bool enabled = true;
        foundation::ShapePtr shape;                 // null: IconButtonDefaults::standardShape
        std::optional<IconButtonColors> colors;     // unset: iconButtonColors()
        std::shared_ptr<foundation::MutableInteractionSource> interactionSource;
    };
    void AppBarOverflowIndicator(AppBarMenuState& menuState, const ui::Modifier& modifier = {}, const AppBarOverflowIndicatorOptions& options = {});

}
