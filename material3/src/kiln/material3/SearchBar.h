#pragma once

// SearchBar.kt: search bars. A collapsed SearchBar (or one in an SearchTopAppBar, which can
// scroll away with the content) expands into ExpandedFullScreenSearchBar (its own window, the
// input field moving and growing into it) or ExpandedDockedSearchBar (a popup dropping down
// from it), both following the predictive back gesture or Back. The input field expands the
// bar when tapped, focused by touch, typed in, or on Down with a keyboard; Search runs onSearch.
// The older SearchBar / DockedSearchBar take an expanded flag instead of a state.
//
// Not ported: the overloads that take the query as a String (they need the value-based
// BasicTextField kiln lacks) and the Styleable variants (Compose's internal style system).

#include "kiln/animation/Animatable.h"
#include <kiln/Function.h>
#include "kiln/foundation/Dialog.h"
#include "kiln/foundation/Insets.h"
#include "kiln/foundation/Interaction.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Popup.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Shapes.h"
#include "kiln/foundation/text/BasicTextField.h"
#include "kiln/material3/TextFieldColors.h"
#include "kiln/runtime/Saveable.h"
#include "kiln/runtime/Task.h"
#include "kiln/ui/Geometry.h"
#include "kiln/ui/Modifier.h"
#include "kiln/ui/NestedScroll.h"

#include <functional>
#include <memory>
#include <optional>

namespace kiln::material3 {

    enum class SearchBarValue : std::uint8_t { Collapsed, Expanded };

    // Where the collapsed bar sits in its window, in pixels.
    struct SearchBarBounds {
        float left = 0, top = 0, right = 0, bottom = 0;
        float Width() const { return right - left; }
        float Height() const { return bottom - top; }
        bool operator==(const SearchBarBounds&) const = default;
    };

    class SearchBarState {
    public:
        // Fade specs: how the expanded content fades (contained and with-gap bars); unset: snap.
        SearchBarState(SearchBarValue initialValue, anim::SpecPtr animationSpecForExpand, anim::SpecPtr animationSpecForCollapse,
                       anim::SpecPtr animationSpecForContentFadeIn = nullptr, anim::SpecPtr animationSpecForContentFadeOut = nullptr);
        // Restored from saved progress values (SearchBarState.Saver).
        SearchBarState(float progress, float contentProgress, anim::SpecPtr animationSpecForExpand, anim::SpecPtr animationSpecForCollapse,
                       anim::SpecPtr animationSpecForContentFadeIn, anim::SpecPtr animationSpecForContentFadeOut);

        // 0 collapsed .. 1 expanded; reading it subscribes every frame.
        float Progress() const;
        bool IsAnimating() const { return m_Animatable->IsRunning(); }
        SearchBarValue TargetValue() const;
        // Expanded once past 2% (a spring's tolerance); reading it subscribes only to changes.
        SearchBarValue CurrentValue() const { return m_Current.Get(); }
        rt::Task<> AnimateToExpanded();
        rt::Task<> AnimateToCollapsed();
        void SnapTo(float fraction);

        // Saves both progress values; restores finite ones. Unset fade specs snap.
        static rt::Saver<std::shared_ptr<SearchBarState>> Saver(anim::SpecPtr animationSpecForExpand, anim::SpecPtr animationSpecForCollapse,
                                                                anim::SpecPtr animationSpecForContentFadeIn = nullptr,
                                                                anim::SpecPtr animationSpecForContentFadeOut = nullptr);

        // Internal.
        float ContentProgress() const;
        float RawProgress() const { return m_Animatable->Float(); }   // uncoerced
        bool IsExpanded() const { return CurrentValue() == SearchBarValue::Expanded; }
        rt::State<bool> expandsToFullScreen{ false };
        // The full-screen window has drawn: the collapsed bar can go without a flicker.
        rt::State<bool> fullScreenDrawn{ false };
        // The collapsed bar's bounds in its window (empty until it is placed).
        rt::State<SearchBarBounds> collapsedBounds{ SearchBarBounds{} };
        rt::State<bool> collapsedPlaced{ false };
        // Where the expansion under way grows out of: a bar that moves meanwhile does not move that.
        std::optional<SearchBarBounds> expandOrigin;
        // collapsedCoords?.size?.width, else unset.
        std::optional<int> CollapsedWidth() const;
        anim::SpecPtr animationSpecForExpand, animationSpecForCollapse, animationSpecForContentFadeIn, animationSpecForContentFadeOut;

    private:
        void Derive();
        std::shared_ptr<anim::Animatable> m_Animatable, m_ContentAnimatable;
        rt::State<SearchBarValue> m_Current{ SearchBarValue::Collapsed };
    };

    // rememberSearchBarState. Unset specs: the motion scheme's slow spatial (expand) and default
    // spatial (collapse).
    std::shared_ptr<SearchBarState> RememberSearchBarState(SearchBarValue initialValue = SearchBarValue::Collapsed, anim::SpecPtr animationSpecForExpand = nullptr,
                                                           anim::SpecPtr animationSpecForCollapse = nullptr, rt::Key key = {});
    // For ExpandedFullScreenContainedSearchBar: fast spatial both ways, the content fading in and out.
    std::shared_ptr<SearchBarState> RememberContainedSearchBarState(SearchBarValue initialValue = SearchBarValue::Collapsed,
                                                                    anim::SpecPtr animationSpecForExpand = nullptr, anim::SpecPtr animationSpecForCollapse = nullptr,
                                                                    anim::SpecPtr animationSpecForContentFadeIn = nullptr,
                                                                    anim::SpecPtr animationSpecForContentFadeOut = nullptr, rt::Key key = {});
    // For ExpandedDockedSearchBarWithGap: default spatial to expand, fast spatial to collapse.
    std::shared_ptr<SearchBarState> RememberSearchBarWithGapState(SearchBarValue initialValue = SearchBarValue::Collapsed,
                                                                  anim::SpecPtr animationSpecForExpand = nullptr, anim::SpecPtr animationSpecForCollapse = nullptr,
                                                                  anim::SpecPtr animationSpecForContentFadeIn = nullptr,
                                                                  anim::SpecPtr animationSpecForContentFadeOut = nullptr, rt::Key key = {});

    // How far an SearchTopAppBar has scrolled away (0 shown .. scrollOffsetLimit hidden).
    class SearchBarScrollState {
    public:
        SearchBarScrollState(float initialScrollOffsetLimit, float initialScrollOffset, float initialContentOffset);
        float ScrollOffset() const { return m_ScrollOffset.Get(); }
        void SetScrollOffset(float offset);   // kept within [scrollOffsetLimit, 0]
        float ScrollOffsetLimit() const { return m_Limit.Get(); }
        void SetScrollOffsetLimit(float limit) { m_Limit.Set(limit); }
        float ContentOffset() const { return m_ContentOffset.Get(); }
        void SetContentOffset(float offset) { m_ContentOffset.Set(offset); }
        // How much of the bar has content scrolled under it, 0 to 1.
        float OverlappedFraction() const;
        static rt::Saver<std::shared_ptr<SearchBarScrollState>> Saver();

        // Internal: the content whose own scroll offset counts, not the sum of what it scrolled.
        rt::State<const foundation::ScrollableState*> content{ nullptr };

    private:
        rt::State<float> m_Limit, m_ScrollOffset, m_ContentOffset;
    };
    std::shared_ptr<SearchBarScrollState> RememberSearchBarScrollState(float initialScrollOffsetLimit = -std::numeric_limits<float>::max(),
                                                                       float initialScrollOffset = 0, float initialContentOffset = 0, rt::Key key = {});

    class SearchBarScrollBehavior {
    public:
        virtual ~SearchBarScrollBehavior() = default;
        virtual std::shared_ptr<SearchBarScrollState> ScrollState() const = 0;
        virtual std::shared_ptr<ui::NestedScrollConnection> NestedScrollConnection() const = 0;
        // On the bar's content, inside its window insets: drags it, clips it and shrinks it by the
        // scroll offset.
        virtual ui::Modifier SearchBarScrollBehaviorModifier() const = 0;
        // The same in two parts, for a bar with a painted background: the drag on all of it, the
        // rest on the content.
        virtual ui::Modifier DragModifier() const { return {}; }
        virtual ui::Modifier ContentScrollModifier() const { return SearchBarScrollBehaviorModifier(); }
        float OverlappedFraction() const { return ScrollState()->OverlappedFraction(); }
    };

    struct SearchBarColors {
        ui::Color containerColor, dividerColor;
        TextFieldColors inputFieldColors;
        bool operator==(const SearchBarColors&) const = default;
    };

    struct SearchTopAppBarColors {
        SearchBarColors searchBarColors;
        ui::Color scrolledSearchBarContainerColor = ui::Color::Unspecified();   // Unspecified: no change on scroll
        ui::Color appBarContainerColor;
        ui::Color scrolledAppBarContainerColor = ui::Color::Unspecified();
        ui::Color appBarNavigationIconColor, appBarActionIconColor;
        // Between the plain and scrolled colours (FastOutLinearIn on the fraction).
        ui::Color SearchBarContainerColor(float colorTransitionFraction) const;
        ui::Color AppBarContainerColor(float colorTransitionFraction) const;
        bool operator==(const SearchTopAppBarColors&) const = default;
    };

    struct SearchBarInputFieldOptions {
        bool enabled = true, readOnly = false;
        std::optional<text::TextStyle> textStyle;   // unset: LocalTextStyle
        kiln::Function<void()> placeholder, leadingIcon, trailingIcon, prefix, suffix;
        foundation::InputTransformationPtr inputTransformation;
        foundation::OutputTransformationPtr outputTransformation;
        foundation::ScrollState* scrollState = nullptr;   // null: remembered
        foundation::ShapePtr shape;                       // null: inputFieldShape
        std::optional<TextFieldColors> colors;            // unset: inputFieldColors()
        std::shared_ptr<foundation::MutableInteractionSource> interactionSource;
        foundation::KeyboardOptions keyboardOptions;      // the IME action is always Search
        foundation::TextFieldLineLimits lineLimits = foundation::TextFieldLineLimits::SingleLine();
    };

    namespace SearchBarDefaults {
        extern const ui::Dp TonalElevation, ShadowElevation, InputFieldHeight, dockedDropdownGapSize;
        foundation::ShapePtr inputFieldShape();
        foundation::ShapePtr fullScreenShape();
        ui::Color collapsedContainedSearchBarColor();
        ui::Color fullScreenContainedSearchBarColor();
        foundation::ShapePtr dockedShape();
        foundation::ShapePtr dockedDropdownShape();
        ui::Color dockedDropdownScrimColor();
        inline const foundation::PaddingValues AppBarContentPadding{};
        // System bars and the display cutout, horizontal and top.
        foundation::WindowInsets windowInsets();
        foundation::WindowInsets fullScreenWindowInsets();   // safe drawing

        // enterAlwaysSearchBarScrollBehavior: the bar scrolls away with the content and comes back
        // as soon as the content scrolls the other way. Unset specs: default effects (snap) and the
        // spline decay (fling); null ones: no snapping, no fling. `reverseLayout` is Compose's older
        // way for reversed content, deprecated there for the overload below.
        std::shared_ptr<SearchBarScrollBehavior> enterAlwaysSearchBarScrollBehavior(std::shared_ptr<SearchBarScrollState> scrollState = nullptr,
                                                                                   kiln::Function<bool()> canScroll = {},
                                                                                   std::optional<anim::SpecPtr> snapAnimationSpec = std::nullopt,
                                                                                   std::optional<std::shared_ptr<const anim::DecaySpec>> flingAnimationSpec = std::nullopt,
                                                                                   bool reverseLayout = false);
        // For content that starts scrolled, is scrolled from code or is laid out in reverse:
        // `scrollableState`'s scroll indicator says what is under the bar. It must outlive the behaviour.
        std::shared_ptr<SearchBarScrollBehavior> enterAlwaysSearchBarScrollBehavior(foundation::ScrollableState& scrollableState,
                                                                                   std::shared_ptr<SearchBarScrollState> scrollState = nullptr,
                                                                                   kiln::Function<bool()> canScroll = {},
                                                                                   std::optional<anim::SpecPtr> snapAnimationSpec = std::nullopt,
                                                                                   std::optional<std::shared_ptr<const anim::DecaySpec>> flingAnimationSpec = std::nullopt);

        SearchBarColors colors();
        SearchBarColors colors(ui::Color containerColor, ui::Color dividerColor, TextFieldColors inputFieldColors);
        // The contained bar: its expanded colour while expanded, with a field in the collapsed colour.
        SearchBarColors containedColors(const SearchBarState& state);
        SearchTopAppBarColors searchTopAppBarColors();
        SearchTopAppBarColors searchTopAppBarColors(std::optional<SearchBarColors> searchBarColors,
                                                     std::optional<ui::Color> scrolledSearchBarContainerColor = {},
                                                     std::optional<ui::Color> appBarContainerColor = {},
                                                     std::optional<ui::Color> scrolledAppBarContainerColor = {},
                                                     std::optional<ui::Color> appBarNavigationIconColor = {},
                                                     std::optional<ui::Color> appBarActionIconColor = {});
        // A transparent field over the bar's container (TextFieldDefaults.colors with the search
        // bar's tokens).
        TextFieldColors inputFieldColors();

        // The input field for a SearchBarState: expands the bar when focused by touch, tapped,
        // typed in, or on Down from a keyboard (Down in an expanded bar moves focus into its
        // results); Search runs onSearch with the text. Focus clears when the bar collapses.
        void InputField(foundation::TextFieldState& textFieldState, std::shared_ptr<SearchBarState> searchBarState, kiln::Function<void(std::string)> onSearch,
                        const ui::Modifier& modifier = {}, const SearchBarInputFieldOptions& options = {});
        // The input field for the expanded-flag search bars: focus asks to expand.
        void InputField(foundation::TextFieldState& state, kiln::Function<void(std::string)> onSearch, bool expanded, kiln::Function<void(bool)> onExpandedChange,
                        const ui::Modifier& modifier = {}, const SearchBarInputFieldOptions& options = {});
    }

    struct SearchBarOptions {
        foundation::ShapePtr shape;                  // null: inputFieldShape
        std::optional<SearchBarColors> colors;       // unset: colors()
        std::optional<ui::Dp> tonalElevation, shadowElevation;
    };
    // The collapsed search bar: the input field on its container. It records where it sits so
    // the expanded bar can grow out of it.
    void SearchBar(std::shared_ptr<SearchBarState> state, kiln::Function<void()> inputField, const ui::Modifier& modifier = {},
                   const SearchBarOptions& options = {});

    // How wide the bar in a SearchTopAppBar is.
    struct SearchBarWidth {
        bool adaptive = false;
        ui::Dp maxWidth = ui::Dp::Unspecified();   // of an adaptive one
        // From 360 to 720 dp.
        static SearchBarWidth Bounded() { return {}; }
        // All the space up to 312 dp, 312 dp up to 624, and half of the space from there.
        static SearchBarWidth Adaptive(ui::Dp maxWidth = ui::Dp::Unspecified()) { return { true, maxWidth }; }
        bool operator==(const SearchBarWidth&) const = default;
    };

    struct SearchTopAppBarOptions {
        kiln::Function<void()> navigationIcon, actions;
        foundation::ShapePtr shape;
        std::optional<SearchTopAppBarColors> colors;   // unset: searchTopAppBarColors()
        std::optional<ui::Dp> tonalElevation, shadowElevation;
        foundation::PaddingValues contentPadding = SearchBarDefaults::AppBarContentPadding;
        std::optional<foundation::WindowInsets> windowInsets;   // unset: SearchBarDefaults::windowInsets
        std::shared_ptr<SearchBarScrollBehavior> scrollBehavior;
        // Where the bar is between the navigation icon and the actions, when it does not fill that.
        ui::AlignmentH searchBarHorizontalAlignment = ui::AlignmentH::CenterHorizontally();
        SearchBarWidth searchBarWidth;
    };
    // A top app bar holding a collapsed search bar between a navigation icon and actions; its
    // colour changes when content scrolls under it, and a scroll behaviour can hide it.
    void SearchTopAppBar(std::shared_ptr<SearchBarState> state, kiln::Function<void()> inputField, const ui::Modifier& modifier = {},
                          const SearchTopAppBarOptions& options = {});
    // TopSearchBar (renamed SearchTopAppBar in Compose): the bar on a transparent app bar.
    void TopSearchBar(std::shared_ptr<SearchBarState> state, kiln::Function<void()> inputField, const ui::Modifier& modifier = {},
                      const SearchBarOptions& options = {}, std::optional<foundation::WindowInsets> windowInsets = std::nullopt,
                      std::shared_ptr<SearchBarScrollBehavior> scrollBehavior = nullptr);

    struct ExpandedFullScreenSearchBarOptions {
        foundation::ShapePtr collapsedShape;              // null: inputFieldShape
        std::optional<SearchBarColors> colors;            // unset: colors() (contained: containedColors(state))
        std::optional<ui::Dp> tonalElevation, shadowElevation;
        kiln::Function<foundation::WindowInsets()> windowInsets;   // null: fullScreenWindowInsets
        foundation::DialogProperties properties;
    };
    // While the state is expanded: a window where the bar grows from the collapsed one to fill
    // the screen, the field focused and the content below a divider.
    void ExpandedFullScreenSearchBar(std::shared_ptr<SearchBarState> state, kiln::Function<void()> inputField, const ui::Modifier& modifier,
                                     const ExpandedFullScreenSearchBarOptions& options, kiln::Function<void()> content);
    // The contained variant: the field keeps its pill inside a fading full-screen container.
    void ExpandedFullScreenContainedSearchBar(std::shared_ptr<SearchBarState> state, kiln::Function<void()> inputField, const ui::Modifier& modifier,
                                              const ExpandedFullScreenSearchBarOptions& options, kiln::Function<void()> content);

    struct ExpandedDockedSearchBarOptions {
        foundation::ShapePtr shape;                   // null: dockedShape
        std::optional<SearchBarColors> colors;
        std::optional<ui::Dp> tonalElevation, shadowElevation;
        foundation::PopupProperties properties = [] {
            foundation::PopupProperties p;
            p.focusable = true;
            p.clippingEnabled = false;
            return p;
        }();
        // With a gap (ExpandedDockedSearchBarWithGap): the results drop in a separate card.
        foundation::ShapePtr dropdownShape;           // null: dockedDropdownShape
        std::optional<ui::Dp> dropdownGapSize;        // unset: dockedDropdownGapSize
        std::optional<ui::Color> dropdownScrimColor;  // unset: dockedDropdownScrimColor
    };
    // While the state is expanded: a popup over the collapsed bar that drops down to show the
    // results under the field (up to two thirds of the window).
    void ExpandedDockedSearchBar(std::shared_ptr<SearchBarState> state, kiln::Function<void()> inputField, const ui::Modifier& modifier,
                                 const ExpandedDockedSearchBarOptions& options, kiln::Function<void()> content);
    // The results in their own card below a gap, over a scrim (up to half the window).
    void ExpandedDockedSearchBarWithGap(std::shared_ptr<SearchBarState> state, kiln::Function<void()> inputField, const ui::Modifier& modifier,
                                        const ExpandedDockedSearchBarOptions& options, kiln::Function<void()> content);

    struct ExpandableSearchBarOptions {
        foundation::ShapePtr shape;                   // null: inputFieldShape (DockedSearchBar: dockedShape)
        std::optional<SearchBarColors> colors;
        std::optional<ui::Dp> tonalElevation, shadowElevation;
        std::optional<foundation::WindowInsets> windowInsets;   // SearchBar only; unset: windowInsets()
    };
    // The expanded-flag search bar (deprecated in Compose): grows in place to fill its space,
    // following the predictive back gesture; content shows below a divider while expanded.
    void SearchBar(kiln::Function<void()> inputField, bool expanded, kiln::Function<void(bool)> onExpandedChange, const ui::Modifier& modifier,
                   const ExpandableSearchBarOptions& options, kiln::Function<void()> content);
    // The expanded-flag docked search bar: the results drop down below the field.
    void DockedSearchBar(kiln::Function<void()> inputField, bool expanded, kiln::Function<void(bool)> onExpandedChange, const ui::Modifier& modifier,
                         const ExpandableSearchBarOptions& options, kiln::Function<void()> content);

    namespace internal {
        inline constexpr ui::Dp SearchBarMinWidth{ 360 }, SearchBarMaxWidth{ 720 }, SearchBarVerticalPadding{ 8 }, SearchBarAsTopBarPadding{ 8 },
            SearchTopAppBarVerticalPadding{ 4 }, DockedExpandedTableMinHeight{ 240 }, SearchBarAdaptiveWidthBreakpoint{ 312 };
    }

}
