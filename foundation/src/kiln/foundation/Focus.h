#pragma once

#include "kiln/foundation/Interaction.h"
#include <kiln/Function.h>

// Focus and key modifiers over kiln::ui's focus system (spec 03 req. 4-5, 06 req. 3).

#include "kiln/ui/LayoutNode.h"

namespace kiln::foundation {

    using namespace kiln::ui;

    // focusTarget with a focusability and a state callback.
    Modifier Focusable(Modifier m, Focusability f = Focusability::Always,
                       kiln::Function<void(FocusState)> onFocusChange = {},
                       std::shared_ptr<MutableInteractionSource> interactionSource = nullptr);
    // focusProperties { }: applies to the next focusable down the chain (or in children).
    Modifier FocusPropertiesMod(Modifier m, kiln::Function<void(ui::FocusProperties&)> properties);
    // onFocusChanged: reports the state of the first focus target after it (deduplicated).
    Modifier OnFocusChanged(Modifier m, kiln::Function<void(FocusState)> onChange);
    Modifier FocusRequesterModifier(Modifier m, FocusRequester& requester);
    // focusRestorer: the focus group after it remembers which child had focus when focus left it and
    // gives it back when focus comes in again: FocusGroup(FocusRestorer(m)). `fallback` when that child is gone: null enters
    // the default child, FocusProperties::Cancel() keeps focus out.
    Modifier FocusRestorer(Modifier m, FocusRequester* fallback = nullptr);
    // focusGroup: a never-focusable focus target grouping its children (focus searches stay
    // inside first; focusProperties before it, such as onEnter / onExit, apply to the group).
    Modifier FocusGroup(Modifier m);
    // onKeyEvent / onPreviewKeyEvent: return true to consume.
    Modifier OnKeyEvent(Modifier m, kiln::Function<bool(const KeyEvent&)> onKey,
                        kiln::Function<bool(const KeyEvent&)> onPreview = {});
    // onInterceptKeyBeforeSoftKeyboard / onPreInterceptKeyBeforeSoftKeyboard: keys before the
    // IME sees them, when focused. Return true to consume.
    Modifier OnInterceptKeyBeforeSoftKeyboard(Modifier m, kiln::Function<bool(const KeyEvent&)> onKey,
                                              kiln::Function<bool(const KeyEvent&)> onPreKey = {});
    // interactionBarrier: focus targets that this node fully covers (drawn above them, within
    // its visible bounds) cannot take focus and are skipped by focus search; one that is focused
    // when the barrier comes to cover it loses focus. Ancestors and descendants are not covered.
    Modifier InteractionBarrier(Modifier m, bool enabled = true);
    // Disabling a subtree cancels active gestures and evicts focus. Touches then
    // pass through to siblings; a nested true cannot override a disabled ancestor.
    Modifier EnableUserInteraction(Modifier m, bool enabled);
    // onRotaryScrollEvent / onPreRotaryScrollEvent: rotary encoder turns, when focused.
    Modifier OnRotaryScrollEvent(Modifier m, kiln::Function<bool(const RotaryScrollEvent&)> onEvent,
                                 kiln::Function<bool(const RotaryScrollEvent&)> onPreEvent = {});

}
