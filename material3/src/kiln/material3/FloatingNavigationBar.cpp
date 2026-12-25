#include "kiln/material3/FloatingNavigationBar.h"

#include "kiln/material3/MaterialTheme.h"
#include "kiln/material3/tokens/NavigationBarHorizontalItemTokens.h"
#include "kiln/material3/tokens/NavigationBarTokens.h"
#include "kiln/material3/tokens/NavigationBarVerticalItemTokens.h"

namespace kiln::material3 {

    using namespace tokens;
    using ui::Color;
    using ui::Dp;

    namespace FloatingNavigationBarItemDefaults {
        NavigationItemColors colors() {
            const Color active = Value(NavigationBarTokens::ItemActiveIconColor), inactiveIcon = Value(NavigationBarTokens::ItemInactiveIconColor),
                        inactiveLabel = Value(NavigationBarTokens::ItemInactiveLabelTextColor);
            // The label has the active icon's colour (no token of its own yet).
            return { active, active, active, Value(NavigationBarTokens::ItemActiveIndicatorColor), inactiveIcon, inactiveLabel,
                     inactiveIcon.WithAlpha(DisabledAlpha), inactiveLabel.WithAlpha(DisabledAlpha) };
        }
        NavigationItemColors colors(Color selectedIconColor, Color selectedTextColor, Color selectedIndicatorColor, Color unselectedIconColor,
                                    Color unselectedTextColor, Color disabledIconColor, Color disabledTextColor) {
            return colors().Copy(selectedIconColor, selectedTextColor, selectedTextColor, selectedIndicatorColor, unselectedIconColor, unselectedTextColor,
                                 disabledIconColor, disabledTextColor);
        }
    }

    void FloatingNavigationBarItem(bool selected, kiln::Function<void()> onClick, kiln::Function<void()> icon, kiln::Function<void()> label,
                                   const ui::Modifier& modifier, const FloatingNavigationBarItemOptions& o) {
        const NavigationItemColors colors = o.colors.value_or(FloatingNavigationBarItemDefaults::colors());
        const bool top = o.iconPosition == NavigationItemIconPosition::Top;
        const Dp horizontal = top ? internal::FloatingItemTopIconIndicatorHorizontalPadding : internal::FloatingItemStartIconIndicatorHorizontalPadding;
        const Dp vertical = internal::FloatingItemIndicatorVerticalPadding;
        internal::NavigationItemParams p;
        p.selected = selected;
        p.onClick = std::move(onClick);
        p.icon = std::move(icon);
        p.labelTextStyle = Value(top ? NavigationBarVerticalItemTokens::LabelTextFont : NavigationBarHorizontalItemTokens::LabelTextFont);
        p.indicatorShape = Value(NavigationBarTokens::ItemActiveIndicatorShape);
        p.indicatorPadding = { horizontal, vertical, horizontal, vertical };
        p.indicatorToLabelVerticalPadding = internal::FloatingItemTopIconToLabel;
        p.startIconToLabelHorizontalPadding = internal::FloatingItemStartIconToLabel;
        p.textColor = colors.TextColor(selected, o.enabled, top);
        p.iconColor = colors.IconColor(selected, o.enabled);
        p.indicatorColor = colors.selectedIndicatorColor;
        p.modifier = modifier;
        p.enabled = o.enabled;
        p.label = std::move(label);
        p.iconPosition = o.iconPosition;
        p.interactionSource = o.interactionSource;
        internal::FullIndicatorNavigationItem(p, internal::FloatingItemIndicatorMinWidth, internal::FloatingItemIndicatorHeight);
    }

}
