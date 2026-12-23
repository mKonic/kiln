#pragma once

// Testing an app's content: Compose's ui-test (ComposeUiTest, finders, SemanticsMatcher filters,
// assertions, actions, touch injection and the main test clock) over kiln's semantics tree. A
// test composes content into a window of its own, finds nodes the way accessibility sees them,
// acts on them and checks the result, on the host and on devices alike (link kiln_ui_test).
//
//   kiln::test::ComposeUiTest t;
//   t.SetContent([] { Counter(); });
//   t.OnNodeWithText("Add").PerformClick();
//   t.OnNodeWithText("Pressed 1 time").AssertIsDisplayed();
//
// A failed assertion throws kiln::test::AssertionError, its message saying what was expected
// and what the matching nodes look like (printToString).

#include "kiln/lifecycle/SavedStateHandle.h"
#include "kiln/lifecycle/ViewModelCompose.h"
#include "kiln/runtime/ApplyObserver.h"
#include "kiln/runtime/Task.h"
#include "kiln/test/IdlingResource.h"
#include "kiln/test/InputInjection.h"
#include "kiln/test/MonospaceText.h"
#include "kiln/test/TestFailurePolicy.h"
#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/Semantics.h"
#include "kiln/ui/TestMode.h"
#include <kiln/Function.h>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace kiln::rt { class Composition; }
namespace kiln::text { template <typename T> struct Range; struct LinkAnnotation; }

namespace kiln::test {

    class AssertionError : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    class ComposeTimeoutException : public AssertionError {
    public:
        using AssertionError::AssertionError;
    };
    class ComposeNotIdleException : public AssertionError {
    public:
        using AssertionError::AssertionError;
    };

    void AssertIsEqualTo(ui::Dp actual, ui::Dp expected, std::string_view subject, ui::Dp tolerance = ui::Dp(0.5f));
    using LinkMatcher = kiln::Function<bool(const text::Range<text::LinkAnnotation>&)>;

    // A node in a snapshot of the tree, with its ancestors (root first) for the relational
    // matchers.
    struct NodeRef {
        const ui::SemanticsNode* node = nullptr;
        std::vector<const ui::SemanticsNode*> ancestors;
        bool IsRoot() const { return node && node->id == -1; }
        const ui::SemanticsNode* Parent() const { return ancestors.empty() ? nullptr : ancestors.back(); }
    };

    // SemanticsMatcher: a description and a test on a node.
    class SemanticsMatcher {
    public:
        SemanticsMatcher(std::string description, kiln::Function<bool(const NodeRef&)> matches)
            : m_Description(std::move(description)), m_Matches(std::move(matches)) {}
        bool Matches(const NodeRef& node) const { return m_Matches(node); }
        bool MatchesAny(const std::vector<NodeRef>& nodes) const;
        const std::string& Description() const { return m_Description; }
        friend SemanticsMatcher operator&&(const SemanticsMatcher& a, const SemanticsMatcher& b);
        friend SemanticsMatcher operator||(const SemanticsMatcher& a, const SemanticsMatcher& b);
        friend SemanticsMatcher operator!(const SemanticsMatcher& a);

    private:
        std::string m_Description;
        kiln::Function<bool(const NodeRef&)> m_Matches;
    };

    // --- filters (Filters.kt) -------------------------------------------------------------
    SemanticsMatcher IsEnabled();
    SemanticsMatcher IsNotEnabled();
    SemanticsMatcher IsToggleable();
    SemanticsMatcher IsOn();
    SemanticsMatcher IsOff();
    SemanticsMatcher IsSelectable();
    SemanticsMatcher IsSelected();
    SemanticsMatcher IsNotSelected();
    SemanticsMatcher IsFocusable();
    SemanticsMatcher IsNotFocusable();
    SemanticsMatcher IsFocused();
    SemanticsMatcher IsNotFocused();
    SemanticsMatcher HasClickAction();
    SemanticsMatcher HasNoClickAction();
    SemanticsMatcher HasScrollAction();
    SemanticsMatcher HasNoScrollAction();
    SemanticsMatcher HasContentDescription(std::string value, bool substring = false, bool ignoreCase = false);
    SemanticsMatcher HasContentDescriptionExactly(std::vector<std::string> values);
    // Text, input text or editable text equal to (or containing) the value.
    SemanticsMatcher HasText(std::string text, bool substring = false, bool ignoreCase = false);
    // The text items are exactly these (any order), with the editable text when included.
    SemanticsMatcher HasTextExactly(std::vector<std::string> values, bool includeEditableText = true);
    SemanticsMatcher HasStateDescription(std::string value);
    SemanticsMatcher IsHeading();
    SemanticsMatcher HasTestTag(std::string tag);
    SemanticsMatcher HasRole(ui::Role role);
    SemanticsMatcher IsDialog();
    SemanticsMatcher IsPopup();
    SemanticsMatcher IsHiddenFromAccessibility();
    SemanticsMatcher HasImeAction(int imeAction);   // EditorInfo.IME_ACTION_*
    SemanticsMatcher HasSetTextAction();
    SemanticsMatcher HasInsertTextAtCursorAction();
    SemanticsMatcher HasPerformImeAction();
    SemanticsMatcher HasRequestFocusAction();
    SemanticsMatcher HasScrollToIndexAction();
    SemanticsMatcher HasScrollToKeyAction();
    SemanticsMatcher HasScrollToNodeAction();
    SemanticsMatcher HasProgressBarRangeInfo(ui::ProgressBarRangeInfo value);
    SemanticsMatcher IsEditable();
    SemanticsMatcher IsRoot();
    SemanticsMatcher HasParent(SemanticsMatcher matcher);
    SemanticsMatcher HasAnyChild(SemanticsMatcher matcher);
    SemanticsMatcher HasAnySibling(SemanticsMatcher matcher);
    SemanticsMatcher HasAnyAncestor(SemanticsMatcher matcher);
    SemanticsMatcher HasAnyDescendant(SemanticsMatcher matcher);

    class ComposeUiTest;
    class SemanticsNodeInteractionCollection;

    // SemanticsNodeInteraction: the one node a selector finds (asserted when used).
    class SemanticsNodeInteraction {
    public:
        // The node now (its configuration's actions callable); throws when none or several match.
        ui::SemanticsNode FetchSemanticsNode(const std::string& errorMessageOnFail = {}) const;

        SemanticsNodeInteraction& AssertExists(const std::string& errorMessageOnFail = {});
        void AssertDoesNotExist();
        // Placed, with a visible area inside the window.
        SemanticsNodeInteraction& AssertIsDisplayed();
        SemanticsNodeInteraction& AssertIsNotDisplayed();
        bool IsDisplayed() const;
        bool IsNotDisplayed() const { return !IsDisplayed(); }
        SemanticsNodeInteraction& Assert(const SemanticsMatcher& matcher, const std::string& messagePrefix = {});
        SemanticsNodeInteraction& AssertIsEnabled() { return Assert(IsEnabled()); }
        SemanticsNodeInteraction& AssertIsNotEnabled() { return Assert(IsNotEnabled()); }
        SemanticsNodeInteraction& AssertIsOn() { return Assert(IsOn()); }
        SemanticsNodeInteraction& AssertIsOff() { return Assert(IsOff()); }
        SemanticsNodeInteraction& AssertIsSelected() { return Assert(IsSelected()); }
        SemanticsNodeInteraction& AssertIsNotSelected() { return Assert(IsNotSelected()); }
        SemanticsNodeInteraction& AssertIsToggleable() { return Assert(IsToggleable()); }
        SemanticsNodeInteraction& AssertIsSelectable() { return Assert(IsSelectable()); }
        SemanticsNodeInteraction& AssertIsFocused() { return Assert(IsFocused()); }
        SemanticsNodeInteraction& AssertIsNotFocused() { return Assert(IsNotFocused()); }
        SemanticsNodeInteraction& AssertRangeInfoEquals(ui::ProgressBarRangeInfo value) { return Assert(HasProgressBarRangeInfo(value)); }
        SemanticsNodeInteraction& AssertHasClickAction() { return Assert(HasClickAction()); }
        SemanticsNodeInteraction& AssertHasNoClickAction() { return Assert(HasNoClickAction()); }
        SemanticsNodeInteraction& AssertTextEquals(std::vector<std::string> values, bool includeEditableText = true) {
            return Assert(HasTextExactly(std::move(values), includeEditableText));
        }
        SemanticsNodeInteraction& AssertTextContains(std::string value, bool substring = false, bool ignoreCase = false) {
            return Assert(HasText(std::move(value), substring, ignoreCase));
        }
        SemanticsNodeInteraction& AssertContentDescriptionEquals(std::vector<std::string> values) {
            return Assert(HasContentDescriptionExactly(std::move(values)));
        }
        SemanticsNodeInteraction& AssertContentDescriptionContains(std::string value, bool substring = false, bool ignoreCase = false) {
            return Assert(HasContentDescription(std::move(value), substring, ignoreCase));
        }
        // The state description (assertValueEquals).
        SemanticsNodeInteraction& AssertValueEquals(std::string value) { return Assert(HasStateDescription(std::move(value))); }

        // Bounds (BoundsAssertions.kt), in dp unless specified otherwise.
        ui::Rect GetBoundsInRoot() const;            // clipped
        ui::Rect GetUnclippedBoundsInRoot() const;
        ui::Rect GetTouchBoundsInRoot() const;
        ui::Dp GetAlignmentLinePosition(const ui::AlignmentLine& line) const;
        std::optional<ui::Rect> GetFirstLinkBounds(const LinkMatcher& matches = {}) const; // node-local px
        SemanticsNodeInteraction& AssertWidthIsEqualTo(float dp, float tolerance = NAN);
        SemanticsNodeInteraction& AssertHeightIsEqualTo(float dp, float tolerance = NAN);
        SemanticsNodeInteraction& AssertTouchWidthIsEqualTo(float dp, float tolerance = NAN);
        SemanticsNodeInteraction& AssertTouchHeightIsEqualTo(float dp, float tolerance = NAN);
        SemanticsNodeInteraction& AssertWidthIsAtLeast(float dp, float tolerance = NAN);
        SemanticsNodeInteraction& AssertHeightIsAtLeast(float dp, float tolerance = NAN);
        SemanticsNodeInteraction& AssertPositionInRootIsEqualTo(float leftDp, float topDp, float tolerance = NAN);
        SemanticsNodeInteraction& AssertLeftPositionInRootIsEqualTo(float dp, float tolerance = NAN);
        SemanticsNodeInteraction& AssertTopPositionInRootIsEqualTo(float dp, float tolerance = NAN);

        // Actions (Actions.kt, TextActions.kt); each waits for idle after.
        SemanticsNodeInteraction& PerformClick();
        SemanticsNodeInteraction& PerformFirstLinkClick(const LinkMatcher& matches = {});
        SemanticsNodeInteraction& PerformTouchInput(const kiln::Function<void(TouchInjectionScope&)>& block);
        SemanticsNodeInteraction& PerformKeyInput(const kiln::Function<void(KeyInjectionScope&)>& block);
        SemanticsNodeInteraction& PerformMouseInput(const kiln::Function<void(MouseInjectionScope&)>& block);
        SemanticsNodeInteraction& PerformTrackpadInput(const kiln::Function<void(TrackpadInjectionScope&)>& block);
        SemanticsNodeInteraction& PerformRotaryScrollInput(const kiln::Function<void(RotaryInjectionScope&)>& block);
        SemanticsNodeInteraction& PerformMultiModalInput(const kiln::Function<void(MultiModalInjectionScope&)>& block);
        bool PerformKeyPress(const ui::KeyEvent& event);
        SemanticsNodeInteraction& PerformScrollTo();
        SemanticsNodeInteraction& PerformScrollToIndex(int index);
        SemanticsNodeInteraction& PerformScrollToKey(const rt::Key& key);
        SemanticsNodeInteraction& PerformScrollToNode(SemanticsMatcher matcher);
        SemanticsNodeInteraction& PerformTextInput(const std::string& text);
        SemanticsNodeInteraction& PerformTextReplacement(const std::string& text);
        SemanticsNodeInteraction& PerformTextClearance() { return PerformTextReplacement(""); }
        SemanticsNodeInteraction& PerformTextInputSelection(int start, int end);
        SemanticsNodeInteraction& PerformImeAction();
        SemanticsNodeInteraction& RequestFocus();
        SemanticsNodeInteraction& PerformCustomAccessibilityActionWithLabel(const std::string& label);
        SemanticsNodeInteraction& PerformCustomAccessibilityActionWithLabelMatching(const kiln::Function<bool(const std::string&)>& matches,
                                                                                   const std::string& predicateDescription = {});
        // Any action on the node's configuration (performSemanticsAction).
        SemanticsNodeInteraction& PerformSemanticsAction(const std::string& name, const kiln::Function<bool(const ui::SemanticsConfiguration&)>& invoke);

        // Selectors (Selectors.kt).
        SemanticsNodeInteractionCollection OnChildren() const;
        SemanticsNodeInteractionCollection OnDescendants() const;
        SemanticsNodeInteraction OnChild() const;
        SemanticsNodeInteraction OnChildAt(int index) const;
        SemanticsNodeInteraction OnParent() const;
        SemanticsNodeInteractionCollection OnSiblings() const;
        SemanticsNodeInteraction OnSibling() const;
        SemanticsNodeInteractionCollection OnAncestors() const;

        // printToString: the node and its descendants up to maxDepth.
        std::string PrintToString(int maxDepth = INT32_MAX) const;

        struct Selector {
            std::string description;
            kiln::Function<std::vector<NodeRef>(const ui::SemanticsNode& root)> select;
        };

    private:
        friend class ComposeUiTest;
        friend class SemanticsNodeInteractionCollection;
        SemanticsNodeInteraction(ComposeUiTest& test, Selector selector, bool unmerged)
            : m_Test(&test), m_Selector(std::make_shared<Selector>(std::move(selector))), m_Unmerged(unmerged) {}
        // The matching nodes, in a fresh snapshot kept until the next fetch.
        std::vector<NodeRef> Fetch() const;
        NodeRef FetchOne(const std::string& errorMessageOnFail) const;
        ui::Dp BoundsTolerance(float explicitTolerance) const;
        template <class Scope> SemanticsNodeInteraction& PerformInput(const kiln::Function<void(Scope&)>& block, const char* error);
        ComposeUiTest* m_Test;
        std::shared_ptr<Selector> m_Selector;
        bool m_Unmerged;
    };

    class SemanticsNodeInteractionCollection {
    public:
        std::vector<ui::SemanticsNode> FetchSemanticsNodes() const;
        SemanticsNodeInteraction operator[](int index) const;
        SemanticsNodeInteractionCollection& AssertCountEquals(int expected);
        SemanticsNodeInteractionCollection& AssertAny(const SemanticsMatcher& matcher);
        SemanticsNodeInteractionCollection& AssertAll(const SemanticsMatcher& matcher);
        SemanticsNodeInteractionCollection Filter(SemanticsMatcher matcher) const;
        SemanticsNodeInteraction FilterToOne(SemanticsMatcher matcher) const;
        SemanticsNodeInteraction OnFirst() const { return (*this)[0]; }
        SemanticsNodeInteraction OnLast() const;

    private:
        friend class ComposeUiTest;
        friend class SemanticsNodeInteraction;
        SemanticsNodeInteractionCollection(ComposeUiTest& test, SemanticsNodeInteraction::Selector selector, bool unmerged)
            : m_Test(&test), m_Selector(std::make_shared<SemanticsNodeInteraction::Selector>(std::move(selector))), m_Unmerged(unmerged) {}
        std::vector<NodeRef> Fetch() const;
        ComposeUiTest* m_Test;
        std::shared_ptr<SemanticsNodeInteraction::Selector> m_Selector;
        bool m_Unmerged;
    };

    // MainTestClock: the clock frames, animations and delays run on. With autoAdvance (the
    // default) waiting for idle advances it a frame at a time while frames are wanted.
    class MainTestClock {
    public:
        static constexpr std::int64_t frameDelayMillis = 16;
        bool autoAdvance = true;
        std::int64_t CurrentTime() const { return m_Millis; }
        void AdvanceTimeByFrame();
        // Whole frames covering the time (exactly the time with ignoreFrameDuration), each run.
        void AdvanceTimeBy(std::int64_t milliseconds, bool ignoreFrameDuration = false);
        // Frames until the condition holds; throws after timeoutMillis.
        void AdvanceTimeUntil(const kiln::Function<bool()>& condition, std::int64_t timeoutMillis = 1000);

    private:
        friend class ComposeUiTest;
        explicit MainTestClock(ComposeUiTest& test) : m_Test(test) {}
        ComposeUiTest& m_Test;
        std::int64_t m_Millis = 0;
    };

    struct ComposeUiTestOptions {
        ui::IntSize windowSize{ 1080, 1920 };   // px
        float density = 1;
        float fontScale = 1;
        // The text layout; null: MonospaceText (the same on every machine).
        TextBackend* text = nullptr;
        std::int64_t idlingResourceTimeoutMillis = 60'000; // wall-clock time
        ui::InputMode inputMode = ui::InputMode::Touch;
        ui::Dp boundsAssertionTolerance = ui::Dp::Unspecified();
        TestFailurePolicy failurePolicy;
        rt::EffectContext effectContext;   // TestMode::Default unless explicitly overridden
    };

    // ComposeUiTest (runComposeUiTest / createComposeRule): one window of content.
    class ComposeUiTest : public IdlingResourceOwner {
    public:
        explicit ComposeUiTest(ComposeUiTestOptions options = {});
        ~ComposeUiTest() override;
        ComposeUiTest(const ComposeUiTest&) = delete;
        ComposeUiTest& operator=(const ComposeUiTest&) = delete;

        void SetContent(kiln::Function<void()> content);
        // The app lacks this permission until it asks for it; this is what the user answers. It holds all others.
        void AnswerPermission(const std::string& permission, bool granted);
        // What the user picks from now on: files, pictures, a folder, or where something is saved. Nothing: they go back.
        void AnswerPickers(std::vector<std::string> uris) { m_Picks = std::move(uris); }
        ui::Owner& Owner() { return m_Owner; }
        float Density() const { return m_Options.density; }
        MainTestClock& MainClock() { return m_Clock; }

        // Runs after every state apply, not on registration. The block must only read
        // state; no node lookups or synchronization. Dispose checks pending writes.
        // Errors are rethrown on the next synchronization or at RunComposeUiTest exit.
        rt::ObserverHandle RunOnEachSnapshotApply(kiln::Function<void()> block,
                                                  std::source_location registration = std::source_location::current());
        std::string SnapshotFailureTrace(const std::exception_ptr& failure) const;

        // Drains ready UI work, auto-advances animations, and waits for registered resources.
        void WaitForIdle();
        rt::Task<> AwaitIdle();
        bool HasPendingWork() const;
        static constexpr bool IsIdlingResourceSupported() { return true; }
        void RegisterIdlingResource(IdlingResource& resource) override;
        void UnregisterIdlingResource(IdlingResource& resource) override;
        // Wall-clock timeout, independent of the frame clock's autoAdvance setting.
        void WaitUntil(const kiln::Function<bool()>& condition, std::int64_t timeoutMillis = 1000, const std::string& description = {});
        void WaitUntilNodeCount(SemanticsMatcher matcher, int count, std::int64_t timeoutMillis = 1000, bool useUnmergedTree = false);
        void WaitUntilAtLeastOneExists(SemanticsMatcher matcher, std::int64_t timeoutMillis = 1000, bool useUnmergedTree = false);
        void WaitUntilExactlyOneExists(SemanticsMatcher matcher, std::int64_t timeoutMillis = 1000, bool useUnmergedTree = false) {
            WaitUntilNodeCount(std::move(matcher), 1, timeoutMillis, useUnmergedTree);
        }
        void WaitUntilDoesNotExist(SemanticsMatcher matcher, std::int64_t timeoutMillis = 1000, bool useUnmergedTree = false) {
            WaitUntilNodeCount(std::move(matcher), 0, timeoutMillis, useUnmergedTree);
        }
        // The host test owns its UI thread; it does not create a second thread or event loop.
        template <class F> decltype(auto) RunOnUiThread(F&& action) {
            CheckUiThread();
            return std::forward<F>(action)();
        }
        // Cache the semantics trees and skip automatic synchronization within this block.
        // Explicit WaitForIdle and clock advances remain available.
        template <class F> decltype(auto) RunWithoutImplicitWait(F&& action) {
            CheckUiThread();
            struct Restore {
                ComposeUiTest& test;
                bool wasSuppressed;
                ~Restore() {
                    test.m_SuppressImplicitWait = wasSuppressed;
                    if (!wasSuppressed) for (auto& snapshot : test.m_CachedSnapshots) snapshot.reset();
                }
            } restore{*this, std::exchange(m_SuppressImplicitWait, true)};
            return std::forward<F>(action)();
        }
        void RunOnIdle(const kiln::Function<void()>& action) { WaitForIdle(); action(); }

        // An external touch surface sends pad-local contacts to the focused component.
        void SendIndirectPointerInput(ui::IndirectPointerEventPrimaryDirectionalMotionAxis axis, ui::IntSize deviceSize,
                                      const kiln::Function<void(IndirectPointerInjectionScope&)>& block);

        // Finders (Finders.kt).
        SemanticsNodeInteraction OnNode(SemanticsMatcher matcher, bool useUnmergedTree = false);
        SemanticsNodeInteractionCollection OnAllNodes(SemanticsMatcher matcher, bool useUnmergedTree = false);
        SemanticsNodeInteraction OnNodeWithText(std::string text, bool substring = false, bool ignoreCase = false, bool useUnmergedTree = false);
        SemanticsNodeInteractionCollection OnAllNodesWithText(std::string text, bool substring = false, bool ignoreCase = false, bool useUnmergedTree = false);
        SemanticsNodeInteraction OnNodeWithContentDescription(std::string label, bool substring = false, bool ignoreCase = false, bool useUnmergedTree = false);
        SemanticsNodeInteractionCollection OnAllNodesWithContentDescription(std::string label, bool substring = false, bool ignoreCase = false, bool useUnmergedTree = false);
        SemanticsNodeInteraction OnNodeWithTag(std::string tag, bool useUnmergedTree = false);
        SemanticsNodeInteractionCollection OnAllNodesWithTag(std::string tag, bool useUnmergedTree = false);
        SemanticsNodeInteraction OnRoot(bool useUnmergedTree = false);

        // The whole tree, printed (printToLog's text).
        std::string PrintTree(bool useUnmergedTree = false);

    private:
        friend class SemanticsNodeInteraction;
        friend class SemanticsNodeInteractionCollection;
        friend class detail::InputDispatcher;
        friend class MainTestClock;
        // InputDispatcherState: partial gestures and keyboard state survive scope boundaries.
        struct InputState {
            struct Contacts {
                std::map<int, ui::Offset> positions;
                bool updatePending = false;
            } touches, indirect; // root or input-device coordinates, respectively
            ui::IndirectPointerEventPrimaryDirectionalMotionAxis indirectAxis = {};
            ui::IndirectPointerAdapter indirectAdapter;
            ui::Offset cursor;
            std::uint32_t buttons = 0;
            bool cursorEntered = false;
            bool trackpadCursor = false;
            bool panning = false, scaling = false;
            std::vector<int> keysDown;
            std::optional<int> repeatKey;
            std::int64_t repeatAt = 0;
            int repeatCount = 0;
            int capsLock = 0, numLock = 0, scrollLock = 0;
        } m_Input;
        // The tree now, kept alive for the NodeRefs taken from it.
        const ui::SemanticsNode& Snapshot(bool unmerged);
        void RunFrame();
        bool Pump();   // one pass; true when it recomposed
        void CheckUiThread() const;
        void WaitForIdleImplicitly() { CheckSnapshotAccess(); if (!m_SuppressImplicitWait) WaitForIdle(); }
        void CheckSnapshotAccess() const;
        void ThrowSnapshotFailure();
        struct Integrity;
        std::shared_ptr<Integrity> m_Integrity;

        ComposeUiTestOptions m_Options;
        MonospaceText m_DefaultText;
        ui::Owner m_Owner;
        struct Permission { bool answer, held = false; };
        // The window the content is in: as big as the options say, so layouts choose their form by it.
        struct Window final : ui::WindowInfo {
            const ComposeUiTest* test;
            explicit Window(const ComposeUiTest* t) : test(t) {}
            bool IsWindowFocused() const override { return true; }
            ui::IntSize ContainerSize() const override { return test->m_Options.windowSize; }
            ui::DpSize ContainerDpSize() const override { return test->m_Owner.ObservedDensity().ToDpSize(ui::ToSize(ContainerSize())); }
        } m_Window{ this };
        std::map<std::string, Permission> m_Permissions;
        std::vector<std::string> m_Picks;
        bool Holds(const std::string& permission) const;
        ui::ActivityResult AnswerTo(const ui::Intent& intent);
        // The content's ViewModels and what they save, as the test activity has them: a resumed one.
        struct Models final : lifecycle::SavedStateRegistryOwner, lifecycle::ViewModelStoreOwner, lifecycle::HasDefaultViewModelProviderFactory {
            lifecycle::LifecycleRegistry registry{ *this };
            lifecycle::ViewModelStore store;
            rt::SaveableStateRegistry saved;
            Models();
            lifecycle::Lifecycle& GetLifecycle() override { return registry; }
            lifecycle::ViewModelStore& GetViewModelStore() override { return store; }
            rt::SaveableStateRegistry& SavedStateRegistry() override { return saved; }
            lifecycle::ViewModelProvider::FactoryPtr DefaultViewModelProviderFactory() override;
            lifecycle::MutableCreationExtras DefaultViewModelCreationExtras() override;
        };
        std::shared_ptr<Models> m_Models = std::make_shared<Models>();
        std::unique_ptr<rt::Composition> m_Composition;
        MainTestClock m_Clock{ *this };
        std::int64_t m_FrameNanos = 0;
        // Inside a frame: recomposition waits for one when autoAdvance is off (the Recomposer runs
        // on the test clock's frames; layout does not wait).
        bool m_InFrame = false;
        bool m_WasVirtual = false;
        const std::thread::id m_UiThread = std::this_thread::get_id();
        bool m_SuppressImplicitWait = false;
        std::array<std::unique_ptr<ui::SemanticsNode>, 2> m_CachedSnapshots;
        std::vector<std::unique_ptr<ui::SemanticsNode>> m_Snapshots;
        std::vector<IdlingResource*> m_IdlingResources;
    };

    // Runs a native test fixture and reports failures through the configured policy before
    // rethrowing the original exception. Plain ComposeUiTest remains available for test runners
    // that already handle failures themselves.
    void RunComposeUiTest(const kiln::Function<void(ComposeUiTest&)>& block, ComposeUiTestOptions options = {});

    // printToString for one node (and its children up to maxDepth).
    std::string PrintToString(const ui::SemanticsNode& node, int maxDepth = INT32_MAX);

}
