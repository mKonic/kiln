#pragma once

// Scrollbar.kt, InteractiveScrollbar.kt: scrollbars for a scrolling component, one to look at and
// one whose thumb drags and whose track takes presses. A scrollbar is
// drawn at the end edge of a vertical scroller (start in RTL) and the bottom of a horizontal
// one, only while the content is longer than the viewport. By default it shows while the
// content scrolls and fades out once scrolling stops.

#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Interaction.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/ui/Modifier.h"

#include <memory>
#include <optional>

namespace kiln::ui { class LayoutNode; }

namespace kiln::material3 {

    namespace NonInteractiveScrollbarDefaults {
        inline constexpr float ThumbOpacity = 0.7f;
        inline constexpr int ThumbFadeDurationMillis = 250;
        inline constexpr int ThumbFadeDelayMillis = 400;
        // outline at ThumbOpacity.
        ui::Color thumbColor();
        inline constexpr ui::Dp Thickness{ 4 };
        inline constexpr ui::Dp ThumbMinLength{ 24 };
        // Of the track's length.
        inline constexpr float ThumbMaxLengthFraction = 0.9f;
        inline constexpr ui::Dp MainAxisTrackInset{ 2 };
        inline constexpr ui::Dp CrossAxisTrackInset{ 0 };
    }

    struct NonInteractiveScrollbarOptions {
        ui::Color thumbColor = ui::Color::Unspecified();   // unspecified: NonInteractiveScrollbarDefaults::thumbColor
        ui::Color trackColor = ui::Color::Transparent();
        ui::Dp thickness = NonInteractiveScrollbarDefaults::Thickness;
        // The scrollbar is not drawn when the track is shorter than this.
        ui::Dp thumbMinLength = NonInteractiveScrollbarDefaults::ThumbMinLength;
        float thumbMaxLengthFraction = NonInteractiveScrollbarDefaults::ThumbMaxLengthFraction;   // 0..1
        // Off: always visible.
        bool isFadeEnabled = true;
        int fadeDurationMillis = NonInteractiveScrollbarDefaults::ThumbFadeDurationMillis;
        int fadeDelayMillis = NonInteractiveScrollbarDefaults::ThumbFadeDelayMillis;
        ui::Dp mainAxisTrackInset = NonInteractiveScrollbarDefaults::MainAxisTrackInset;
        ui::Dp crossAxisTrackInset = NonInteractiveScrollbarDefaults::CrossAxisTrackInset;
    };

    // Modifier.nonInteractiveScrollbar, on the scrolling component: with VerticalScroll /
    // HorizontalScroll it goes outside them (NonInteractiveScrollbar(m) passed to VerticalScroll),
    // or it is drawn along the scrolled content. `state` (a scroll state's
    // ScrollIndicator()) must outlive the modifier. Throws std::invalid_argument when
    // thumbMaxLengthFraction is outside 0..1. Call during composition for the default colour.
    ui::Modifier NonInteractiveScrollbar(ui::Modifier m, const foundation::ScrollIndicatorState& state, foundation::Orientation orientation,
                                         const NonInteractiveScrollbarOptions& options = {});

    // The thumb's colours by what is done to it (dragged over pressed over hovered), and the track's.
    struct InteractiveScrollbarColors {
        ui::Color thumbColor, hoveredThumbColor, pressedThumbColor, draggedThumbColor, trackColor;
        ui::Color ThumbColor(bool hovered, bool pressed, bool dragged) const {
            return dragged ? draggedThumbColor : pressed ? pressedThumbColor : hovered ? hoveredThumbColor : thumbColor;
        }
        bool operator==(const InteractiveScrollbarColors&) const = default;
    };

    namespace InteractiveScrollbarDefaults {
        inline constexpr ui::Dp Thickness{ 8 };
        inline constexpr ui::Dp CrossAxisTrackInset{ 2 };
        inline constexpr ui::Dp MainAxisTrackInset{ 2 };
        inline constexpr ui::Dp ThumbMinLength{ 24 };
        inline constexpr float ThumbMaxLengthFraction = 0.9f;
        inline constexpr int ThumbFadeDurationMillis = 250;
        inline constexpr int ThumbFadeDelayMillis = 400;
        inline constexpr float ThumbOpacity = 0.7f, HoveredThumbOpacity = 0.8f, PressedThumbOpacity = 0.95f;
        // outline at those opacities over no track; an unspecified colour is the default.
        InteractiveScrollbarColors colors();
        InteractiveScrollbarColors colors(ui::Color thumbColor, ui::Color hoveredThumbColor = ui::Color::Unspecified(),
                                          ui::Color pressedThumbColor = ui::Color::Unspecified(), ui::Color draggedThumbColor = ui::Color::Unspecified(),
                                          ui::Color trackColor = ui::Color::Unspecified());
    }

    struct InteractiveScrollbarOptions {
        std::optional<InteractiveScrollbarColors> colors;   // unset: InteractiveScrollbarDefaults::colors
        ui::Dp thickness = InteractiveScrollbarDefaults::Thickness;
        ui::Dp thumbMinLength = InteractiveScrollbarDefaults::ThumbMinLength;
        float thumbMaxLengthFraction = InteractiveScrollbarDefaults::ThumbMaxLengthFraction;   // 0..1
        bool isFadeEnabled = true;
        int fadeDurationMillis = InteractiveScrollbarDefaults::ThumbFadeDurationMillis;
        int fadeDelayMillis = InteractiveScrollbarDefaults::ThumbFadeDelayMillis;
        ui::Dp mainAxisTrackInset = InteractiveScrollbarDefaults::MainAxisTrackInset;
        ui::Dp crossAxisTrackInset = InteractiveScrollbarDefaults::CrossAxisTrackInset;
        // The thumb's presses, drags and hovers; what it holds also picks the thumb's colour.
        std::shared_ptr<foundation::MutableInteractionSource> thumbInteractionSource;
    };

    // Modifier.interactiveScrollbar, placed as NonInteractiveScrollbar is. `onThumbDrag` and
    // `onTrackPress` get where to scroll to, a fraction (0..1) of the scroll range: for a pressed
    // track, what centres the thumb there; a press held goes on as a drag once the thumb is under
    // it. Hidden by its fade, a touch goes through to the content; a mouse over it brings it back.
    ui::Modifier InteractiveScrollbar(ui::Modifier m, const foundation::ScrollIndicatorState& state, foundation::Orientation orientation,
                                      kiln::Function<void(float)> onThumbDrag, kiln::Function<void(float)> onTrackPress,
                                      const InteractiveScrollbarOptions& options = {});

    namespace internal {
        // What a scrollbar drew last (tests): nothing, or its colours (alpha applied) and rects,
        // in the node's local pixels.
        struct ScrollbarFrame {
            bool drawn = false;
            ui::Color thumbColor, trackColor;
            ui::Rect thumb, track;
        };
        // The last frame of the first scrollbar on `node`, if it has one.
        std::optional<ScrollbarFrame> LastScrollbarFrame(const ui::LayoutNode& node);
    }

}
