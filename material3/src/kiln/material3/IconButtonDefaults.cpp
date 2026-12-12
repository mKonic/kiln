#include "kiln/material3/IconButton.h"

#include "kiln/material3/MaterialTheme.h"
#include "kiln/material3/tokens/FilledIconButtonTokens.h"
#include "kiln/material3/tokens/FilledTonalIconButtonTokens.h"
#include "kiln/material3/tokens/IconButtonTokens.h"
#include "kiln/material3/tokens/StandardIconButtonTokens.h"
#include "kiln/material3/tokens/OutlinedIconButtonTokens.h"
#include "kiln/material3/tokens/IconButtonXSmallTokens.h"
#include "kiln/material3/tokens/IconButtonSmallTokens.h"
#include "kiln/material3/tokens/IconButtonMediumTokens.h"
#include "kiln/material3/tokens/IconButtonLargeTokens.h"
#include "kiln/material3/tokens/IconButtonXLargeTokens.h"

namespace kiln::material3::IconButtonDefaults {

    using namespace tokens;
    using ui::Color;
    using ui::Dp;
    using foundation::ShapePtr;

    namespace {
        Color LocalColor() { return rt::Composition::Current()->Read(LocalContentColor); }
        IconButtonColors Transparent(Color content, Color disabled, float alpha) {
            return { Color::Transparent(), content, Color::Transparent(), disabled.WithAlpha(alpha) };
        }
        IconToggleButtonColors TransparentToggle(Color content, Color disabled, float alpha, Color checkedContainer, Color checkedContent) {
            return { Color::Transparent(), content, Color::Transparent(), disabled.WithAlpha(alpha), checkedContainer, checkedContent };
        }
        foundation::BorderStroke Border(bool enabled, Color color) {
            return { IconButtonSmallTokens::OutlinedOutlineWidth, enabled ? color : color.WithAlpha(OutlinedIconButtonTokens::DisabledOpacity) };
        }
        ui::DpSize Container(IconButtonWidthOption width, Dp height, Dp icon, Dp narrow, Dp uniform, Dp wide) {
            Dp space;
            switch (width) {
                case IconButtonWidthOption::Narrow: space = narrow; break;
                case IconButtonWidthOption::Uniform: space = uniform; break;
                case IconButtonWidthOption::Wide: space = wide; break;
            }
            return { icon + space, height };
        }
    }

    IconButtonColors iconButtonColors() {
        const Color content = LocalColor();
        return Transparent(content, content, StandardIconButtonTokens::DisabledOpacity);
    }
    IconButtonColors iconButtonVibrantColors() {
        return Transparent(Value(StandardIconButtonTokens::Color), Value(StandardIconButtonTokens::DisabledColor), StandardIconButtonTokens::DisabledOpacity);
    }
    IconToggleButtonColors iconToggleButtonColors() {
        const Color content = LocalColor();
        return TransparentToggle(content, content, StandardIconButtonTokens::DisabledOpacity, Color::Transparent(), Value(StandardIconButtonTokens::SelectedColor));
    }
    IconToggleButtonColors iconToggleButtonVibrantColors() {
        return TransparentToggle(Value(StandardIconButtonTokens::UnselectedColor), Value(StandardIconButtonTokens::DisabledColor), StandardIconButtonTokens::DisabledOpacity,
                                  Color::Transparent(), Value(StandardIconButtonTokens::SelectedColor));
    }
    IconButtonColors filledIconButtonColors() {
        return { Value(FilledIconButtonTokens::ContainerColor), Value(FilledIconButtonTokens::Color),
                 Value(FilledIconButtonTokens::DisabledContainerColor).WithAlpha(FilledIconButtonTokens::DisabledContainerOpacity),
                 Value(FilledIconButtonTokens::DisabledColor).WithAlpha(FilledIconButtonTokens::DisabledOpacity) };
    }
    IconToggleButtonColors filledIconToggleButtonColors() {
        return { Value(FilledIconButtonTokens::UnselectedContainerColor), Value(FilledIconButtonTokens::UnselectedColor),
                 Value(FilledIconButtonTokens::DisabledContainerColor).WithAlpha(FilledIconButtonTokens::DisabledContainerOpacity),
                 Value(FilledIconButtonTokens::DisabledColor).WithAlpha(FilledIconButtonTokens::DisabledOpacity),
                 Value(FilledIconButtonTokens::SelectedContainerColor), Value(FilledIconButtonTokens::SelectedColor) };
    }
    IconButtonColors filledTonalIconButtonColors() {
        return { Value(FilledTonalIconButtonTokens::ContainerColor), Value(FilledTonalIconButtonTokens::Color),
                 Value(FilledTonalIconButtonTokens::DisabledContainerColor).WithAlpha(FilledTonalIconButtonTokens::DisabledContainerOpacity),
                 Value(FilledTonalIconButtonTokens::DisabledColor).WithAlpha(FilledTonalIconButtonTokens::DisabledOpacity) };
    }
    IconToggleButtonColors filledTonalIconToggleButtonColors() {
        return { Value(FilledTonalIconButtonTokens::UnselectedContainerColor), Value(FilledTonalIconButtonTokens::UnselectedColor),
                 Value(FilledTonalIconButtonTokens::DisabledContainerColor).WithAlpha(FilledTonalIconButtonTokens::DisabledContainerOpacity),
                 Value(FilledTonalIconButtonTokens::DisabledColor).WithAlpha(FilledTonalIconButtonTokens::DisabledOpacity),
                 Value(FilledTonalIconButtonTokens::SelectedContainerColor), Value(FilledTonalIconButtonTokens::SelectedColor) };
    }
    IconButtonColors outlinedIconButtonColors() {
        const Color content = LocalColor();
        return Transparent(content, content, OutlinedIconButtonTokens::DisabledOpacity);
    }
    IconButtonColors outlinedIconButtonVibrantColors() {
        return Transparent(Value(OutlinedIconButtonTokens::Color), Value(OutlinedIconButtonTokens::DisabledColor), OutlinedIconButtonTokens::DisabledOpacity);
    }
    IconToggleButtonColors outlinedIconToggleButtonColors() {
        const Color content = LocalColor(), checked = Value(OutlinedIconButtonTokens::SelectedContainerColor);
        return TransparentToggle(content, content, OutlinedIconButtonTokens::DisabledOpacity, checked, ContentColorFor(checked));
    }
    IconToggleButtonColors outlinedIconToggleButtonVibrantColors() {
        return TransparentToggle(Value(OutlinedIconButtonTokens::UnselectedColor), Value(OutlinedIconButtonTokens::DisabledColor),
                                  OutlinedIconButtonTokens::DisabledOpacity, Value(OutlinedIconButtonTokens::SelectedContainerColor),
                                  Value(OutlinedIconButtonTokens::SelectedColor));
    }

    foundation::BorderStroke outlinedIconButtonBorder(bool enabled) { return Border(enabled, LocalColor()); }
    foundation::BorderStroke outlinedIconButtonVibrantBorder(bool enabled) { return Border(enabled, Value(OutlinedIconButtonTokens::OutlineColor)); }
    std::optional<foundation::BorderStroke> outlinedIconToggleButtonBorder(bool enabled, bool checked) {
        return checked ? std::nullopt : std::optional(outlinedIconButtonBorder(enabled));
    }
    std::optional<foundation::BorderStroke> outlinedIconToggleButtonVibrantBorder(bool enabled, bool checked) {
        return checked ? std::nullopt : std::optional(outlinedIconButtonVibrantBorder(enabled));
    }

    ShapePtr standardShape() { return smallRoundShape(); }
    ShapePtr filledShape() { return smallRoundShape(); }
    ShapePtr outlinedShape() { return smallRoundShape(); }
    ShapePtr extraSmallRoundShape() { return Value(IconButtonXSmallTokens::ContainerShapeRound); }
    ShapePtr extraSmallSquareShape() { return Value(IconButtonXSmallTokens::ContainerShapeSquare); }
    ShapePtr extraSmallPressedShape() { return Value(IconButtonXSmallTokens::PressedContainerShape); }
    ShapePtr extraSmallSelectedRoundShape() { return Value(IconButtonXSmallTokens::SelectedContainerShapeRound); }
    ShapePtr extraSmallSelectedSquareShape() { return Value(IconButtonXSmallTokens::SelectedContainerShapeSquare); }
    ShapePtr smallRoundShape() { return Value(IconButtonSmallTokens::ContainerShapeRound); }
    ShapePtr smallSquareShape() { return Value(IconButtonSmallTokens::ContainerShapeSquare); }
    ShapePtr smallPressedShape() { return Value(IconButtonSmallTokens::PressedContainerShape); }
    ShapePtr smallSelectedRoundShape() { return Value(IconButtonSmallTokens::SelectedContainerShapeRound); }
    ShapePtr smallSelectedSquareShape() { return Value(IconButtonSmallTokens::SelectedContainerShapeSquare); }
    ShapePtr mediumRoundShape() { return Value(IconButtonMediumTokens::ContainerShapeRound); }
    ShapePtr mediumSquareShape() { return Value(IconButtonMediumTokens::ContainerShapeSquare); }
    ShapePtr mediumPressedShape() { return Value(IconButtonMediumTokens::PressedContainerShape); }
    ShapePtr mediumSelectedRoundShape() { return Value(IconButtonMediumTokens::SelectedContainerShapeRound); }
    ShapePtr mediumSelectedSquareShape() { return Value(IconButtonMediumTokens::SelectedContainerShapeSquare); }
    ShapePtr largeRoundShape() { return Value(IconButtonLargeTokens::ContainerShapeRound); }
    ShapePtr largeSquareShape() { return Value(IconButtonLargeTokens::ContainerShapeSquare); }
    ShapePtr largePressedShape() { return Value(IconButtonLargeTokens::PressedContainerShape); }
    ShapePtr largeSelectedRoundShape() { return Value(IconButtonLargeTokens::SelectedContainerShapeRound); }
    ShapePtr largeSelectedSquareShape() { return Value(IconButtonLargeTokens::SelectedContainerShapeSquare); }
    ShapePtr extraLargeRoundShape() { return Value(IconButtonXLargeTokens::ContainerShapeRound); }
    ShapePtr extraLargeSquareShape() { return Value(IconButtonXLargeTokens::ContainerShapeSquare); }
    ShapePtr extraLargePressedShape() { return Value(IconButtonXLargeTokens::PressedContainerShape); }
    ShapePtr extraLargeSelectedRoundShape() { return Value(IconButtonXLargeTokens::SelectedContainerShapeRound); }
    ShapePtr extraLargeSelectedSquareShape() { return Value(IconButtonXLargeTokens::SelectedContainerShapeSquare); }
    IconButtonShapes shapes(ShapePtr shape, ShapePtr pressedShape) {
        return IconButtonShapes{ smallRoundShape(), smallPressedShape() }.Copy(std::move(shape), std::move(pressedShape));
    }
    IconToggleButtonShapes toggleableShapes(ShapePtr shape, ShapePtr pressedShape, ShapePtr checkedShape) {
        return IconToggleButtonShapes{ smallRoundShape(), smallPressedShape(), smallSelectedRoundShape() }
            .Copy(std::move(shape), std::move(pressedShape), std::move(checkedShape));
    }

    const Dp ExtraSmallIconSize = IconButtonXSmallTokens::IconSize, SmallIconSize = IconButtonSmallTokens::IconSize,
             MediumIconSize = IconButtonMediumTokens::IconSize, LargeIconSize = IconButtonLargeTokens::IconSize,
             ExtraLargeIconSize = IconButtonXLargeTokens::IconSize;
    ui::DpSize extraSmallContainerSize(IconButtonWidthOption width) {
        return Container(width, IconButtonXSmallTokens::ContainerHeight, IconButtonXSmallTokens::IconSize,
                         IconButtonXSmallTokens::NarrowLeadingSpace + IconButtonXSmallTokens::NarrowTrailingSpace,
                         IconButtonXSmallTokens::DefaultLeadingSpace * 2,
                         IconButtonXSmallTokens::WideLeadingSpace + IconButtonXSmallTokens::WideTrailingSpace);
    }
    ui::DpSize smallContainerSize(IconButtonWidthOption width) {
        return Container(width, IconButtonSmallTokens::ContainerHeight, IconButtonSmallTokens::IconSize,
                         IconButtonSmallTokens::NarrowLeadingSpace + IconButtonSmallTokens::NarrowTrailingSpace,
                         IconButtonSmallTokens::DefaultLeadingSpace * 2,
                         IconButtonSmallTokens::WideLeadingSpace + IconButtonSmallTokens::WideTrailingSpace);
    }
    ui::DpSize mediumContainerSize(IconButtonWidthOption width) {
        return Container(width, IconButtonMediumTokens::ContainerHeight, IconButtonMediumTokens::IconSize,
                         IconButtonMediumTokens::NarrowLeadingSpace + IconButtonMediumTokens::NarrowTrailingSpace,
                         IconButtonMediumTokens::DefaultLeadingSpace * 2,
                         IconButtonMediumTokens::WideLeadingSpace + IconButtonMediumTokens::WideTrailingSpace);
    }
    ui::DpSize largeContainerSize(IconButtonWidthOption width) {
        return Container(width, IconButtonLargeTokens::ContainerHeight, IconButtonLargeTokens::IconSize,
                         IconButtonLargeTokens::NarrowLeadingSpace + IconButtonLargeTokens::NarrowTrailingSpace,
                         IconButtonLargeTokens::DefaultLeadingSpace * 2,
                         IconButtonLargeTokens::WideLeadingSpace + IconButtonLargeTokens::WideTrailingSpace);
    }
    ui::DpSize extraLargeContainerSize(IconButtonWidthOption width) {
        return Container(width, IconButtonXLargeTokens::ContainerHeight, IconButtonXLargeTokens::IconSize,
                         IconButtonXLargeTokens::NarrowLeadingSpace + IconButtonXLargeTokens::NarrowTrailingSpace,
                         IconButtonXLargeTokens::DefaultLeadingSpace * 2,
                         IconButtonXLargeTokens::WideLeadingSpace + IconButtonXLargeTokens::WideTrailingSpace);
    }


    // --- parameterised colours ------------------------------------------------------------------

    namespace {
        // contentColor.copy(alpha = opacity), as Compose computes it: an Unspecified colour comes
        // out as black at that alpha (a specified colour).
        Color AtOpacity(Color c, float opacity) { return (c.Specified() ? c : Color(0xFF000000u)).WithAlpha(opacity); }
    }

    IconButtonColors iconButtonColors(Color container, OptColor content, Color disabledContainer, OptColor disabledContent) {
        const Color c = content.value_or(LocalColor());
        return iconButtonColors().Copy(container, c, disabledContainer, disabledContent.value_or(AtOpacity(c, StandardIconButtonTokens::DisabledOpacity)));
    }
    IconButtonColors iconButtonVibrantColors(Color container, Color content, Color disabledContainer, OptColor disabledContent) {
        return iconButtonVibrantColors().Copy(container, content, disabledContainer,
                                              disabledContent.value_or(AtOpacity(content, StandardIconButtonTokens::DisabledOpacity)));
    }
    IconButtonColors filledIconButtonColors(Color container, OptColor content, Color disabledContainer, Color disabledContent) {
        return filledIconButtonColors().Copy(container, content.value_or(ContentColorFor(container)), disabledContainer, disabledContent);
    }
    IconButtonColors filledTonalIconButtonColors(Color container, OptColor content, Color disabledContainer, Color disabledContent) {
        return filledTonalIconButtonColors().Copy(container, content.value_or(ContentColorFor(container)), disabledContainer, disabledContent);
    }
    IconButtonColors outlinedIconButtonColors(Color container, OptColor content, Color disabledContainer, OptColor disabledContent) {
        const Color c = content.value_or(LocalColor());
        return outlinedIconButtonColors().Copy(container, c, disabledContainer,
                                               disabledContent.value_or(AtOpacity(c, OutlinedIconButtonTokens::DisabledOpacity)));
    }
    IconButtonColors outlinedIconButtonVibrantColors(Color container, Color content, Color disabledContainer, OptColor disabledContent) {
        return outlinedIconButtonVibrantColors().Copy(container, content, disabledContainer,
                                                      disabledContent.value_or(AtOpacity(content, OutlinedIconButtonTokens::DisabledOpacity)));
    }
    IconToggleButtonColors iconToggleButtonColors(Color container, OptColor content, Color disabledContainer, OptColor disabledContent,
                                                  Color checkedContainer, Color checkedContent) {
        const Color c = content.value_or(LocalColor());
        return iconToggleButtonColors().Copy(container, c, disabledContainer,
                                             disabledContent.value_or(AtOpacity(c, StandardIconButtonTokens::DisabledOpacity)), checkedContainer,
                                             checkedContent);
    }
    IconToggleButtonColors iconToggleButtonVibrantColors(Color container, Color content, Color disabledContainer, OptColor disabledContent,
                                                         Color checkedContainer, Color checkedContent) {
        return iconToggleButtonVibrantColors().Copy(container, content, disabledContainer,
                                                    disabledContent.value_or(AtOpacity(content, StandardIconButtonTokens::DisabledOpacity)),
                                                    checkedContainer, checkedContent);
    }
    IconToggleButtonColors filledIconToggleButtonColors(Color container, Color content, Color disabledContainer, Color disabledContent,
                                                        Color checkedContainer, OptColor checkedContent) {
        return filledIconToggleButtonColors().Copy(container, content, disabledContainer, disabledContent, checkedContainer,
                                                   checkedContent.value_or(ContentColorFor(checkedContainer)));
    }
    IconToggleButtonColors filledTonalIconToggleButtonColors(Color container, OptColor content, Color disabledContainer, Color disabledContent,
                                                             Color checkedContainer, OptColor checkedContent) {
        return filledTonalIconToggleButtonColors().Copy(container, content.value_or(ContentColorFor(container)), disabledContainer, disabledContent,
                                                        checkedContainer, checkedContent.value_or(ContentColorFor(checkedContainer)));
    }
    IconToggleButtonColors outlinedIconToggleButtonColors(Color container, OptColor content, Color disabledContainer, OptColor disabledContent,
                                                          Color checkedContainer, OptColor checkedContent) {
        const Color c = content.value_or(LocalColor());
        return outlinedIconToggleButtonColors().Copy(container, c, disabledContainer,
                                                     disabledContent.value_or(AtOpacity(c, OutlinedIconButtonTokens::DisabledOpacity)),
                                                     checkedContainer, checkedContent.value_or(ContentColorFor(checkedContainer)));
    }
    IconToggleButtonColors outlinedIconToggleButtonVibrantColors(Color container, Color content, Color disabledContainer, OptColor disabledContent,
                                                                 Color checkedContainer, OptColor checkedContent) {
        return outlinedIconToggleButtonVibrantColors().Copy(container, content, disabledContainer,
                                                            disabledContent.value_or(AtOpacity(content, OutlinedIconButtonTokens::DisabledOpacity)),
                                                            checkedContainer, checkedContent.value_or(ContentColorFor(checkedContainer)));
    }

}
