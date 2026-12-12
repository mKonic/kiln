#pragma once

// ScrollField.kt: a field whose value is picked by scrolling an endless wheel of numbers
// 0..itemCount-1 (the current one centred, larger and emphasised).

#include "kiln/animation/Decay.h"
#include "kiln/animation/Spec.h"
#include "kiln/foundation/Interaction.h"
#include <kiln/Function.h>
#include "kiln/foundation/Shapes.h"
#include "kiln/foundation/Pager.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/Task.h"
#include "kiln/ui/Modifier.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace kiln::material3 {

    class ScrollFieldState {
    public:
        ScrollFieldState(foundation::PagerState& pagerState, int itemCount);
        int ItemCount() const { return m_ItemCount; }
        // The centred option; setting it jumps there (without stopping a scroll).
        int SelectedOption() const;
        void SetSelectedOption(int option);
        rt::Task<> ScrollToOption(int option);
        rt::Task<> AnimateScrollToOption(int option);
        // Where a scroll in progress is heading.
        int TargetOption() const;
        bool IsScrollInProgress() const { return m_Pager->IsScrollInProgress(); }
        foundation::PagerState& Pager() const { return *m_Pager; }

    private:
        int TargetPage(int option) const;   // the page of `option` nearest the current one
        foundation::PagerState* m_Pager;
        int m_ItemCount;
    };

    // rememberScrollFieldState: starts on `index` (clamped to the items).
    std::shared_ptr<ScrollFieldState> RememberScrollFieldState(int itemCount, int index = 0, rt::Key key = {});

    struct ScrollFieldColors {
        ui::Color containerColor, contentColor, selectedContentColor, disabledContainerColor, disabledContentColor,
            disabledSelectedContentColor;
        bool operator==(const ScrollFieldColors&) const = default;
    };

    namespace ScrollFieldDefaults {
        inline constexpr ui::Dp ScrollFieldHeight{ 120 };
        inline constexpr ui::Dp ItemHeight{ 52 };
        foundation::ShapePtr shape();
        ScrollFieldColors colors();
        // The number, in two digits, growing to displayLargeEmphasized as it is selected.
        // The selection spec defaults to ScrollField's selectionAnimationSpec, else
        // selectionAnimationSpec() below.
        void Item(int index, bool selected, const ui::Modifier& modifier = {}, bool enabled = true, anim::SpecPtr selectionAnimationSpec = nullptr,
                  std::optional<ScrollFieldColors> colors = std::nullopt);
        // A pager fling settling on an item at most `maxFlingItems` away (at least 1). Unset
        // specs: spline decay, and a StiffnessMediumLow spring.
        foundation::TargetedFlingBehavior flingBehavior(ScrollFieldState& state, int maxFlingItems = 1,
                                                        std::shared_ptr<const anim::DecaySpec> decayAnimationSpec = nullptr,
                                                        anim::SpecPtr snapAnimationSpec = nullptr);
        anim::SpecPtr selectionAnimationSpec();            // the theme's fast spatial spec
        anim::SpecPtr overshootSelectionAnimationSpec();   // spring(0.4, StiffnessMediumLow)
    }

    namespace internal {
        // ScrollField's selectionAnimationSpec, read by ScrollFieldDefaults.Item (null outside one).
        rt::Local<anim::SpecPtr>& LocalSelectionAnimationSpec();
    }

    struct ScrollFieldOptions {
        bool enabled = true;
        std::optional<ScrollFieldColors> colors;
        // The state description of an option (default: its number in the locale's digits).
        kiln::Function<std::string(int index)> fieldAccessibilityDescription;
        std::shared_ptr<foundation::MutableInteractionSource> interactionSource;
        // An item's content (default: ScrollFieldDefaults::Item).
        kiln::Function<void(int index, bool selected, bool enabled)> field;
        foundation::TargetedFlingBehavior flingBehavior;   // null: ScrollFieldDefaults::flingBehavior(state)
        anim::SpecPtr selectionAnimationSpec;              // null: ScrollFieldDefaults::selectionAnimationSpec()
        ui::Dp itemHeight = ScrollFieldDefaults::ItemHeight;   // internal (the time picker's)
    };
    void ScrollField(ScrollFieldState& state, std::optional<std::string> contentDescription, const ui::Modifier& modifier = {},
                     const ScrollFieldOptions& options = {});

}
