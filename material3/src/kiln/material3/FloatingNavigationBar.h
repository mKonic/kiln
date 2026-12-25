#pragma once

// FloatingNavigationBar.kt: the item of a navigation bar that floats over the content, such as in a
// HorizontalFloatingToolbar. Its indicator is around both icon and label.

#include "kiln/material3/NavigationItem.h"

#include <optional>

namespace kiln::material3 {

    namespace FloatingNavigationBarItemDefaults {
        NavigationItemColors colors();
        // Unspecified ones keep the defaults.
        NavigationItemColors colors(ui::Color selectedIconColor, ui::Color selectedTextColor = ui::Color::Unspecified(),
                                    ui::Color selectedIndicatorColor = ui::Color::Unspecified(), ui::Color unselectedIconColor = ui::Color::Unspecified(),
                                    ui::Color unselectedTextColor = ui::Color::Unspecified(), ui::Color disabledIconColor = ui::Color::Unspecified(),
                                    ui::Color disabledTextColor = ui::Color::Unspecified());
    }

    struct FloatingNavigationBarItemOptions {
        bool enabled = true;
        NavigationItemIconPosition iconPosition = NavigationItemIconPosition::Top;
        std::optional<NavigationItemColors> colors;   // unset: FloatingNavigationBarItemDefaults
        std::shared_ptr<foundation::MutableInteractionSource> interactionSource;
    };
    // The icon or the label may be missing; an icon alone needs a content description.
    void FloatingNavigationBarItem(bool selected, kiln::Function<void()> onClick, kiln::Function<void()> icon, kiln::Function<void()> label,
                                   const ui::Modifier& modifier = {}, const FloatingNavigationBarItemOptions& options = {});

    namespace internal {
        // FloatingNavigationBarItemTokens.
        inline constexpr ui::Dp FloatingItemIndicatorHeight{ 56 }, FloatingItemIndicatorMinWidth{ 72 }, FloatingItemIndicatorVerticalPadding{ 4 },
            FloatingItemTopIconIndicatorHorizontalPadding{ 16 }, FloatingItemStartIconIndicatorHorizontalPadding{ 20 }, FloatingItemTopIconToLabel{ 0 },
            FloatingItemStartIconToLabel{ 4 };
    }

}
