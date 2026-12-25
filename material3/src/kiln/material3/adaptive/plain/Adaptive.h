#pragma once

// Layouts that follow the window, for languages other than C++ (kiln_adaptive.h, kpp::adaptive,
// kiln::adaptive): what the window is like, a navigation bar or rail, lists beside their details, and
// screens over a back stack that is a list of texts. C++ apps use kiln/material3/adaptive/ and
// kiln/navigation3/.

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/Dialog.h"
#include "kiln/material3/adaptive/NavigationSuiteScaffold.h"
#include "kiln/material3/adaptive/ThreePaneScaffoldNavigator.h"
#include "kiln/navigation3/DeepLink.h"
#include "kiln/navigation3/NavDisplay.h"
#include "kiln/navigation3/ResultEventBus.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::material3::adaptive::plain {

    using foundation::EnterTransition;
    using foundation::ExitTransition;
    using ui::Modifier;

    // --- The window -------------------------------------------------------------------------------

    enum class SizeClass : std::uint8_t { Compact, Medium, Expanded, Large, ExtraLarge };
    struct Window {
        SizeClass width = SizeClass::Compact;      // from 600, 840, 1200 and 1600 dp
        SizeClass height = SizeClass::Compact;     // from 480 and 900 dp
        bool isTabletop = false;                   // folded half way, one half on a table
        int hinges = 0;
    };
    // Content that reads it runs again when the window changes.
    Window CurrentWindow();
    // A fold or hinge, in px of the window.
    struct Hinge {
        ui::Rect bounds;
        bool isVertical = false;
        bool isHalfOpen = false;
        bool isSeparating = false;                 // its two sides are areas of their own
        bool isOccluding = false;                  // it hides what is under it
    };
    void EachHinge(kiln::Function<void(const Hinge& hinge)> hinge);
    // The content is on a window with this hinge: to look at how it is laid out.
    void WithHinge(const Hinge& hinge, kiln::Function<void()> content = {}, rt::Key key = {});

    // --- A navigation bar or rail -----------------------------------------------------------------

    enum class SuiteType : std::uint8_t {
        Auto,                                      // a short bar or a rail, as the window calls for
        ShortBar, ShortBarMedium, Rail, WideRail, OldBar, OldRail, Drawer, None,
    };
    // What Auto is here.
    SuiteType CurrentSuiteType();
    // Shows or hides it.
    class SuiteState : public LongLived {
    public:
        bool IsShown() const { return m_S->CurrentValue() == NavigationSuiteScaffoldValue::Visible; }
        bool WillBeShown() const { return m_S->TargetValue() == NavigationSuiteScaffoldValue::Visible; }
        bool IsAnimating() const { return m_S->IsAnimating(); }
        void Show() { m_Job = rt::Launch(rt::Dispatcher::Main(), m_S->Show()); }
        void Hide() { m_Job = rt::Launch(rt::Dispatcher::Main(), m_S->Hide()); }
        void Toggle() { m_Job = rt::Launch(rt::Dispatcher::Main(), m_S->Toggle()); }
        // Without an animation.
        void Snap(bool shown) {
            m_Job = rt::Launch(rt::Dispatcher::Main(), m_S->SnapTo(shown ? NavigationSuiteScaffoldValue::Visible : NavigationSuiteScaffoldValue::Hidden));
        }
        KILN_INTERNAL explicit SuiteState(std::shared_ptr<NavigationSuiteScaffoldState> s) : m_S(std::move(s)) {}
        KILN_INTERNAL std::shared_ptr<NavigationSuiteScaffoldState> m_S;
    private:
        rt::Job m_Job;
    };
    std::shared_ptr<SuiteState> RememberSuiteState(bool shown = true, rt::Key key = {});

    struct SuiteOptions {
        SuiteType type = SuiteType::Auto;
        // The theme's, unless they are given.
        ui::Color suiteColor = ui::Color::Unspecified(), suiteContentColor = ui::Color::Unspecified();
        ui::Color containerColor = ui::Color::Unspecified(), contentColor = ui::Color::Unspecified();
        foundation::Arrangement itemArrangement = foundation::Arrangement::Top();     // of a rail or drawer
        ui::AlignmentH actionAlignment = NavigationSuiteScaffoldDefaults::primaryActionContentAlignment;
    };
    // `items` shows SuiteItems. `action`, such as a floating button, is above a bar or at the top of a
    // rail. The content has the rest.
    void SuiteScaffold(const Modifier& modifier = {}, const SuiteOptions& options = {}, std::shared_ptr<SuiteState> state = nullptr, kiln::Function<void()> items = {},
                       kiln::Function<void()> action = {}, kiln::Function<void()> content = {}, rt::Key key = {});
    struct SuiteItemOptions {
        SuiteType type = SuiteType::Auto;          // the scaffold's, when it was given one
        std::optional<bool> enabled;
        std::shared_ptr<foundation::MutableInteractionSource> interactionSource;
        ui::Color selectedIconColor = ui::Color::Unspecified(), selectedTextColor = ui::Color::Unspecified(), indicatorColor = ui::Color::Unspecified();
        ui::Color unselectedIconColor = ui::Color::Unspecified(), unselectedTextColor = ui::Color::Unspecified();
        ui::Color disabledIconColor = ui::Color::Unspecified(), disabledTextColor = ui::Color::Unspecified();
    };
    void SuiteItem(bool selected, const Modifier& modifier = {}, const SuiteItemOptions& options = {}, kiln::Function<void()> onClick = {},
                   kiln::Function<void()> icon = {}, kiln::Function<void()> label = {}, kiln::Function<void()> badge = {}, rt::Key key = {});

    // --- Panes ------------------------------------------------------------------------------------

    // Of a list with details: the details are Main and the list is Side. Of supporting panes: Main,
    // and what supports it is Side.
    enum class Pane : std::uint8_t { Main, Side, Extra };
    enum class PaneState : std::uint8_t { Expanded, Hidden, Reflowed, Levitated };
    enum class HingeAvoidance : std::uint8_t { Always, Separating, Occluding, Never };
    enum class BackUntil : std::uint8_t { Latest, LayoutChanges, PaneChanges, ContentChanges };

    // What a pane does when there is no room for it: nothing shows, it goes below another one, or
    // over the others.
    enum class NoRoom : std::uint8_t { Hide, Reflow, Levitate };
    enum class Edge : std::uint8_t { None, Top, Bottom, Start, End };
    struct Adapt {
        NoRoom kind = NoRoom::Hide;
        Pane under = Pane::Main;                               // Reflow
        // Levitate:
        ui::Alignment alignment = ui::Alignment::Center();
        bool scrim = true;                                     // darkens the others; a tap on it goes back
        ui::Color scrimColor = ui::Color::Unspecified();
        bool onlyIfSinglePane = false;                         // else it is hidden
        Edge at = Edge::None;                                  // the edge it is at: the opposite one can be dragged
        std::optional<float> minSize, maxSize;                 // dp
    };
    // A place the line between two panes rests at after a drag.
    enum class AnchorKind : std::uint8_t { Part, FromStart, FromEnd };
    struct Anchor {
        AnchorKind kind = AnchorKind::Part;
        float at = 0;                                          // a part of the width, 0 to 1; or dp
    };
    struct Destination {
        Pane pane = Pane::Main;
        std::optional<std::string> content;
    };
    struct PanesOptions {
        // As many panes as the window has room for, unless these say otherwise.
        std::optional<int> columns, rows;
        bool twoOnMedium = false;                              // side by side from 600 dp, not 840
        HingeAvoidance avoid = HingeAvoidance::Separating;
        std::optional<float> paneWidth, paneHeight;            // dp, of those that do not say their own
        std::optional<float> columnGap, rowGap;                // dp
        std::optional<bool> focusCurrent;                      // the pane that is gone to takes the focus
        std::optional<Adapt> main, side, extra;
        bool historyAware = true;                              // the panes gone to last are the ones that stay
        std::vector<Destination> start;                        // the list, or the main pane
        std::vector<Anchor> anchors;
        int startAnchor = -1;
        anim::SpecPtr anchorSpec;                              // how the line goes to one of these
        foundation::FlingBehavior fling;                       // how it goes on after a drag, in place of that
        kiln::Function<float(float px)> takeDrag;              // how much of a drag is not for the line
    };
    // Which panes show, and the way back.
    class Panes : public LongLived {
    public:
        KILN_INTERNAL Panes() = default;
        Panes(const Panes&) = delete;
        // Shows a pane, with what it is about: an item's id.
        void Go(Pane pane, std::optional<std::string> content = std::nullopt);
        bool CanGoBack(BackUntil until = BackUntil::LayoutChanges) const;
        // False when there is nowhere to go; what the current pane was about is forgotten all the same.
        bool GoBack(BackUntil until = BackUntil::LayoutChanges);
        // Shows a part of the way back, 0 to 1; 0 returns.
        void SeekBack(float part, BackUntil until = BackUntil::LayoutChanges);
        // Content that reads these runs again when they change.
        Pane Current() const;
        // What `pane` was last shown with.
        std::optional<std::string> Content(Pane pane) const;
        PaneState State(Pane pane) const;
        PaneState StateBefore(Pane pane, BackUntil until = BackUntil::LayoutChanges) const;
        bool IsShown(Pane pane) const { return State(pane) != PaneState::Hidden; }
        int Columns() const { return m_Nav->ScaffoldDirective().maxHorizontalPartitions; }
        float Progress() const { return m_Nav->ScaffoldState().ProgressFraction(); }
        bool IsGoingBack() const { return m_Nav->ScaffoldState().IsPredictiveBackInProgress(); }
        // The line between two panes: the first one's width in px, or its part of the whole.
        void SetFirstWidth(int px) { m_Split->SetFirstPaneWidth(px); }
        void SetFirstPart(float part) { m_Split->SetFirstPaneProportion(part); }
        void MoveToAnchor(int index);
        // -1 between them.
        int CurrentAnchor() const;
        void ResetSplit() { m_Split->Clear(); }
        KILN_INTERNAL std::array<ScrimContent, 3> m_Scrims;
        KILN_INTERNAL ThreePaneScaffoldNavigator<std::string>* m_Nav = nullptr;
        KILN_INTERNAL PaneExpansionState* m_Split = nullptr;
        KILN_INTERNAL std::vector<PaneExpansionAnchor> m_Anchors;
        KILN_INTERNAL bool m_List = true;
    private:
        rt::Job m_Job;
    };
    // Kept across recreation. The first starts with its list, the other with its main pane.
    Panes& RememberListPanes(const PanesOptions& options = {}, rt::Key key = {});
    Panes& RememberSupportingPanes(const PanesOptions& options = {}, rt::Key key = {});

    // How a pane looks beside the others.
    struct PaneLook {
        std::optional<float> width, height;                    // dp
        std::optional<float> widthPart, heightPart;            // of all of them
        float margin = 0;                                      // dp, from the edges of the window
        foundation::ShapePtr shape;
        std::optional<EnterTransition> enter;
        std::optional<ExitTransition> exit;
        anim::SpecPtr bounds;                                  // how it moves while it stays
        bool still = false;                                    // without any of these animations
    };
    enum class PaneOrder : std::uint8_t { Usual, MainSideExtra, MainExtraSide, SideMainExtra, SideExtraMain, ExtraMainSide, ExtraSideMain };
    struct PanesLookOptions {
        std::optional<PaneLook> mainLook, sideLook, extraLook;
        bool dragHandle = false;                               // between two panes
        BackUntil backUntil = BackUntil::LayoutChanges;        // the back gesture
        PaneOrder order = PaneOrder::Usual;                    // from the start: a list first, or the main pane
    };
    // `handle` is shown between two panes instead of the usual one.
    void PanesLayout(Panes& panes, const Modifier& modifier = {}, const PanesLookOptions& options = {}, kiln::Function<void()> main = {},
                     kiln::Function<void()> side = {}, kiln::Function<void()> extra = {}, kiln::Function<void()> handle = {}, rt::Key key = {});

    // --- Screens over a back stack ----------------------------------------------------------------

    // The keys of the screens, the last one on top: any text, such as "note/7". Content that reads it runs
    // again when it changes.
    class BackStack : public LongLived {
    public:
        KILN_INTERNAL BackStack() = default;
        BackStack(const BackStack&) = delete;
        void Push(const std::string& key) { m_S->Add(key); }
        // Never the last one.
        bool Pop();
        // Leaves those above `key`; false when it is not there.
        bool PopTo(const std::string& key);
        // Instead of the one on top.
        void ReplaceTop(const std::string& key);
        void Set(const std::vector<std::string>& keys);
        std::vector<std::string> Keys() const { return m_S->ToList(); }
        std::string Top() const;
        int Count() const { return int(m_S->ToList().size()); }
        bool Has(const std::string& key) const { return m_S->Contains(key); }
        // A result for the screen that waits for it, now or later: see OnResult.
        void SendResult(const std::string& name, const std::string& value) { m_Results->SendResult(name, std::any(value)); }
        void ForgetResults(const std::string& name) { m_Results->RemoveResult(name); }
        KILN_INTERNAL kiln::navigation3::NavBackStack<std::string>* m_S = nullptr;
        KILN_INTERNAL kiln::navigation3::ResultEventBusPtr m_Results = std::make_shared<kiln::navigation3::ResultEventBus>();
    };
    // Kept across recreation.
    BackStack& RememberBackStack(const std::vector<std::string>& start, rt::Key key = {});
    // Gives `result` what screens send with this name, while the content shows.
    void OnResult(BackStack& stack, const std::string& name, kiln::Function<void(const std::string& value)> result, rt::Key key = {});

    // What one key shows.
    class Screen {
    public:
        std::string Key() const { return m_Key; }
        void Content(kiln::Function<void()> content) { m_Content = std::move(content); }
        // Screens with the same id share what they remember; the key, unless it is given.
        void SetId(const std::string& id) { m_Id = id; }
        // Over the screen before it.
        void Dialog(const foundation::DialogProperties& properties = {});
        // With DisplayOptions' panes: which pane it is of those that show together. Groups of one
        // name do; `placeholder` shows while there are no details.
        void ListPane(const std::string& group = "", kiln::Function<void()> placeholder = {});
        void DetailPane(const std::string& group = "");
        void MainPane(const std::string& group = "");
        void SupportingPane(const std::string& group = "");
        void ExtraPane(const std::string& group = "");
        void PaneSize(std::optional<float> width, std::optional<float> height = std::nullopt);       // dp
        void PanePart(std::optional<float> width, std::optional<float> height = std::nullopt);       // of all the panes
        void PaneTransition(const EnterTransition& enter, const ExitTransition& exit);
        // How it comes when it is gone to, when it is come back to, and with a back gesture.
        void Transition(const EnterTransition& enter, const ExitTransition& exit);
        void PopTransition(const EnterTransition& enter, const ExitTransition& exit);
        void GestureTransition(const EnterTransition& enter, const ExitTransition& exit);
        Screen(const Screen&) = delete;
        KILN_INTERNAL explicit Screen(std::string key) : m_Key(std::move(key)) {}
        KILN_INTERNAL std::string m_Key;
        KILN_INTERNAL std::optional<std::string> m_Id;
        KILN_INTERNAL kiln::navigation3::NavMetadata m_Data;
        KILN_INTERNAL kiln::Function<void()> m_Content;
    };
    // The screens an `arrange` shows together, the first of them first.
    class Together {
    public:
        int Count() const { return int(m_E.size()); }
        std::string Key(int index) const { return m_E.at(std::size_t(index)).Key(); }
        void Show(int index) const { m_E.at(std::size_t(index)).Content(); }
        Together(const Together&) = delete;
        KILN_INTERNAL explicit Together(kiln::navigation3::NavEntries<std::string> e) : m_E(std::move(e)) {}
    private:
        kiln::navigation3::NavEntries<std::string> m_E;
    };
    // The screen an `around` is around.
    class Inner {
    public:
        std::string Key() const { return m_E.Key(); }
        void Show() const { m_E.Content(); }
        Inner(const Inner&) = delete;
        KILN_INTERNAL explicit Inner(kiln::navigation3::NavEntry<std::string> e) : m_E(std::move(e)) {}
    private:
        kiln::navigation3::NavEntry<std::string> m_E;
    };
    struct DisplayOptions {
        ui::Alignment alignment = ui::Alignment::TopStart();
        bool listPanes = false, supportingPanes = false;       // screens that say so show beside each other
        bool panesWhenSingle = false;                          // also where there is room for one only
        std::optional<PanesOptions> panes;                     // for these; start does not count
        bool dragHandle = false;                               // between them
        std::optional<foundation::SizeTransform> sizeTransform;             // how the space goes from one screen's size to the other's
        bool sharedScreens = false;                            // a screen moves from one place to another, it does not fade
        std::optional<EnterTransition> enter, popEnter, gestureEnter;       // slides a little and fades; a gesture makes the screen smaller
        std::optional<ExitTransition> exit, popExit, gestureExit;
        kiln::Function<void()> onBack;                         // instead of BackStack's Pop
        kiln::Function<void(const std::string& id)> onRemoved; // a screen that is gone for good
        // How many of the last `count` screens show together, and how: 0 or 1 is the usual.
        kiln::Function<int(int count, const std::string& top)> together;
        kiln::Function<void(Together& screens)> arrange;
        kiln::Function<void(Inner& screen)> around;            // around each screen
    };
    // `screen` says what a key shows. The back gesture goes back.
    void Display(BackStack& stack, kiln::Function<void(Screen& screen)> screen, const Modifier& modifier = {}, const DisplayOptions& options = {}, rt::Key key = {});

    // --- Links ------------------------------------------------------------------------------------

    // Which pattern a link matches, and what is in its {places}.
    class Link {
    public:
        // -1: none of them.
        int Index() const { return m_Index; }
        std::optional<std::string> Argument(const std::string& name) const;
        // Of a query argument that is there several times.
        std::vector<std::string> Arguments(const std::string& name) const;
        Link(const Link&) = delete;
        KILN_INTERNAL Link(int index, kiln::navigation3::DeepLinkArguments arguments) : m_Index(index), m_Arguments(std::move(arguments)) {}
    private:
        int m_Index;
        kiln::navigation3::DeepLinkArguments m_Arguments;
    };
    // Patterns: "https://example.com/note/{id}?tab={tab}"; ".*" is anything.
    std::shared_ptr<Link> MatchLink(const std::string& uri, const std::vector<std::string>& patterns);

}
