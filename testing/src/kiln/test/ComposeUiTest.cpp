#include "kiln/test/ComposeUiTest.h"
#include "kiln/test/DeviceConfigurationOverride.h"
#include "kiln/foundation/activity/ActivityResult.h"

#include "kiln/foundation/Compose.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/Task.h"
#include "kiln/ui/Configuration.h"
#include "kiln/ui/Locals.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <format>
#include <sstream>

namespace kiln::test {

    namespace {
        std::string Lower(std::string s) {
            for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }
        bool Equal(const std::string& a, const std::string& b, bool ignoreCase) { return ignoreCase ? Lower(a) == Lower(b) : a == b; }
        bool Contains(const std::string& a, const std::string& b, bool ignoreCase) {
            return ignoreCase ? Lower(a).find(Lower(b)) != std::string::npos : a.find(b) != std::string::npos;
        }
        std::string Quote(const std::vector<std::string>& v) {
            std::string out = "[";
            for (std::size_t i = 0; i < v.size(); ++i) out += (i ? ", " : "") + v[i];
            return out + "]";
        }
        const char* RoleName(ui::Role r) {
            switch (r) {
                case ui::Role::Button: return "Button";
                case ui::Role::Checkbox: return "Checkbox";
                case ui::Role::Switch: return "Switch";
                case ui::Role::RadioButton: return "RadioButton";
                case ui::Role::Tab: return "Tab";
                case ui::Role::Image: return "Image";
                case ui::Role::DropdownList: return "DropdownList";
                case ui::Role::ValuePicker: return "ValuePicker";
                case ui::Role::Carousel: return "Carousel";
                default: return "None";
            }
        }
        SemanticsMatcher Key(std::string name, kiln::Function<bool(const ui::SemanticsConfiguration&)> has) {
            return { std::move(name), [has = std::move(has)](const NodeRef& n) { return has(n.node->config); } };
        }

        // Every node of the tree (root first, depth first), with its ancestors.
        void Walk(const ui::SemanticsNode& n, std::vector<const ui::SemanticsNode*>& path, const kiln::Function<void(const NodeRef&)>& visit) {
            visit({ &n, path });
            path.push_back(&n);
            for (const auto& c : n.children) Walk(c, path, visit);
            path.pop_back();
        }
        std::vector<NodeRef> All(const ui::SemanticsNode& root, const SemanticsMatcher& m) {
            std::vector<NodeRef> out;
            std::vector<const ui::SemanticsNode*> path;
            Walk(root, path, [&](const NodeRef& r) { if (m.Matches(r)) out.push_back(r); });
            return out;
        }
        void Print(const ui::SemanticsNode& n, int depth, int maxDepth, std::string& out) {
            const std::string pad(std::size_t(depth) * 2, ' ');
            const auto& c = n.config;
            const auto& b = n.boundsInRoot;
            out += pad + (n.id == -1 ? std::string("Node #root") : std::format("Node #{}", n.id)) +
                   std::format(" at (l={}, t={}, r={}, b={})px", b.left, b.top, b.right, b.bottom);
            if (c.testTag) out += ", Tag: '" + *c.testTag + "'";
            out += "\n";
            auto line = [&](const std::string& s) { out += pad + " " + s + "\n"; };
            if (c.role != ui::Role::None) line(std::string("Role = '") + RoleName(c.role) + "'");
            if (!c.text.empty()) line("Text = '" + Quote(c.text) + "'");
            if (c.editableText) line("EditableText = '" + *c.editableText + "'");
            if (!c.contentDescription.empty()) line("ContentDescription = '" + Quote(c.contentDescription) + "'");
            if (c.stateDescription) line("StateDescription = '" + *c.stateDescription + "'");
            if (c.toggleableState) line(std::string("ToggleableState = '") + (*c.toggleableState == 1 ? "On" : *c.toggleableState == 0 ? "Off" : "Indeterminate") + "'");
            if (c.selected) line(std::string("Selected = '") + (*c.selected ? "true" : "false") + "'");
            if (c.focused) line(std::string("Focused = '") + (*c.focused ? "true" : "false") + "'");
            if (c.disabled) line("Disabled = 'kotlin.Unit'");
            if (c.heading) line("Heading = 'kotlin.Unit'");
            std::vector<std::string> actions;
            if (c.onClick) actions.push_back("OnClick");
            if (c.onLongClick) actions.push_back("OnLongClick");
            if (c.scrollBy) actions.push_back("ScrollBy");
            if (c.scrollToIndex) actions.push_back("ScrollToIndex");
            if (c.setText) actions.push_back("SetText");
            if (c.insertTextAtCursor) actions.push_back("InsertTextAtCursor");
            if (c.setSelection) actions.push_back("SetTextSelection");
            if (c.requestFocus) actions.push_back("RequestFocus");
            if (c.onImeAction) actions.push_back("PerformImeAction");
            if (c.setProgress) actions.push_back("SetProgress");
            if (!actions.empty()) line("Actions = " + Quote(actions));
            if (c.mergeDescendants) line("MergeDescendants = 'true'");
            if (depth < maxDepth)
                for (const auto& ch : n.children) Print(ch, depth + 1, maxDepth, out);
        }

        std::string Describe(const std::vector<NodeRef>& nodes) {
            if (nodes.empty()) return "Nodes found: none\n";
            std::string out = std::format("Found {} nodes:\n", nodes.size());
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                out += std::format("{}) ", i + 1);
                Print(*nodes[i].node, 0, 0, out);
            }
            return out;
        }
    }

    // --- matchers ------------------------------------------------------------------------------

    bool SemanticsMatcher::MatchesAny(const std::vector<NodeRef>& nodes) const {
        return std::ranges::any_of(nodes, [&](const NodeRef& n) { return Matches(n); });
    }

    SemanticsMatcher operator&&(const SemanticsMatcher& a, const SemanticsMatcher& b) {
        return { "(" + a.Description() + ") && (" + b.Description() + ")", [a, b](const NodeRef& n) { return a.Matches(n) && b.Matches(n); } };
    }
    SemanticsMatcher operator||(const SemanticsMatcher& a, const SemanticsMatcher& b) {
        return { "(" + a.Description() + ") || (" + b.Description() + ")", [a, b](const NodeRef& n) { return a.Matches(n) || b.Matches(n); } };
    }
    SemanticsMatcher operator!(const SemanticsMatcher& a) {
        return { "NOT (" + a.Description() + ")", [a](const NodeRef& n) { return !a.Matches(n); } };
    }

    SemanticsMatcher IsEnabled() { return Key("is enabled", [](const auto& c) { return !c.disabled; }); }
    SemanticsMatcher IsNotEnabled() { return Key("is disabled", [](const auto& c) { return c.disabled; }); }
    SemanticsMatcher IsToggleable() { return Key("ToggleableState is defined", [](const auto& c) { return c.toggleableState.has_value(); }); }
    SemanticsMatcher IsOn() { return Key("ToggleableState = 'On'", [](const auto& c) { return c.toggleableState == 1; }); }
    SemanticsMatcher IsOff() { return Key("ToggleableState = 'Off'", [](const auto& c) { return c.toggleableState == 0; }); }
    SemanticsMatcher IsSelectable() { return Key("Selected is defined", [](const auto& c) { return c.selected.has_value(); }); }
    SemanticsMatcher IsSelected() { return Key("Selected = 'true'", [](const auto& c) { return c.selected == true; }); }
    SemanticsMatcher IsNotSelected() { return Key("Selected = 'false'", [](const auto& c) { return c.selected == false; }); }
    SemanticsMatcher IsFocusable() { return Key("Focused is defined", [](const auto& c) { return c.focused.has_value(); }); }
    SemanticsMatcher IsNotFocusable() { return Key("Focused is not defined", [](const auto& c) { return !c.focused.has_value(); }); }
    SemanticsMatcher IsFocused() { return Key("Focused = 'true'", [](const auto& c) { return c.focused == true; }); }
    SemanticsMatcher IsNotFocused() { return Key("Focused = 'false'", [](const auto& c) { return c.focused == false; }); }
    SemanticsMatcher HasClickAction() { return Key("OnClick is defined", [](const auto& c) { return bool(c.onClick); }); }
    SemanticsMatcher HasNoClickAction() { return Key("OnClick is not defined", [](const auto& c) { return !c.onClick; }); }
    SemanticsMatcher HasScrollAction() { return Key("ScrollBy is defined", [](const auto& c) { return bool(c.scrollBy); }); }
    SemanticsMatcher HasNoScrollAction() { return Key("ScrollBy is not defined", [](const auto& c) { return !c.scrollBy; }); }
    SemanticsMatcher HasContentDescription(std::string value, bool substring, bool ignoreCase) {
        return Key(std::format("ContentDescription {} '{}' (ignoreCase: {})", substring ? "contains" : "=", value, ignoreCase),
                   [=](const auto& c) {
                       return std::any_of(c.contentDescription.begin(), c.contentDescription.end(), [&](const std::string& d) {
                           return substring ? Contains(d, value, ignoreCase) : Equal(d, value, ignoreCase);
                       });
                   });
    }
    SemanticsMatcher HasContentDescriptionExactly(std::vector<std::string> values) {
        return Key("ContentDescription = " + Quote(values), [values](const auto& c) {
            auto a = c.contentDescription, b = values;
            std::sort(a.begin(), a.end());
            std::sort(b.begin(), b.end());
            return a == b;
        });
    }
    SemanticsMatcher HasText(std::string text, bool substring, bool ignoreCase) {
        return Key(std::format("Text + InputText + EditableText contains '{}' (ignoreCase: {}){}", text, ignoreCase, substring ? " as substring" : ""),
                   [=](const auto& c) {
                       auto match = [&](const std::string& s) { return substring ? Contains(s, text, ignoreCase) : Equal(s, text, ignoreCase); };
                       return (c.inputText && match(*c.inputText)) || (c.editableText && match(*c.editableText)) ||
                              std::any_of(c.text.begin(), c.text.end(), match);
                   });
    }
    SemanticsMatcher HasTextExactly(std::vector<std::string> values, bool includeEditableText) {
        return Key("Text + EditableText = " + Quote(values), [=](const auto& c) {
            std::vector<std::string> all = c.text;
            if (includeEditableText && c.editableText) all.push_back(*c.editableText);
            auto b = values;
            std::sort(all.begin(), all.end());
            std::sort(b.begin(), b.end());
            return all == b;
        });
    }
    SemanticsMatcher HasStateDescription(std::string value) {
        return Key("StateDescription = '" + value + "'", [value](const auto& c) { return c.stateDescription == value; });
    }
    SemanticsMatcher IsHeading() { return Key("Heading is defined", [](const auto& c) { return c.heading; }); }
    SemanticsMatcher HasTestTag(std::string tag) { return Key("TestTag = '" + tag + "'", [tag](const auto& c) { return c.testTag == tag; }); }
    SemanticsMatcher HasRole(ui::Role role) {
        return Key(std::string("Role = '") + RoleName(role) + "'", [role](const auto& c) { return c.role == role; });
    }
    SemanticsMatcher IsDialog() { return Key("IsDialog is defined", [](const auto& c) { return c.isDialog; }); }
    SemanticsMatcher IsPopup() { return Key("IsPopup is defined", [](const auto& c) { return c.isPopup; }); }
    SemanticsMatcher IsHiddenFromAccessibility() {
        return Key("HideFromAccessibility is defined", [](const auto& c) { return c.hideFromAccessibility || c.invisibleToUser; });
    }
    SemanticsMatcher HasImeAction(int action) {
        return Key(std::format("ImeAction = '{}'", action), [action](const auto& c) { return c.imeAction == action; });
    }
    SemanticsMatcher HasSetTextAction() { return Key("SetText is defined", [](const auto& c) { return bool(c.setText); }); }
    SemanticsMatcher HasInsertTextAtCursorAction() { return Key("InsertTextAtCursor is defined", [](const auto& c) { return bool(c.insertTextAtCursor); }); }
    SemanticsMatcher HasPerformImeAction() { return Key("PerformImeAction is defined", [](const auto& c) { return bool(c.onImeAction); }); }
    SemanticsMatcher HasRequestFocusAction() { return Key("RequestFocus is defined", [](const auto& c) { return bool(c.requestFocus); }); }
    SemanticsMatcher HasScrollToIndexAction() { return Key("ScrollToIndex is defined", [](const auto& c) { return bool(c.scrollToIndex); }); }
    SemanticsMatcher HasScrollToKeyAction() {
        return Key("ScrollToIndex and IndexForKey are defined", [](const auto& c) { return c.scrollToIndex && c.indexForKey; });
    }
    SemanticsMatcher HasScrollToNodeAction() {
        return Key("ScrollToIndex, ScrollBy and a scroll axis are defined", [](const auto& c) {
            return c.scrollToIndex && c.scrollBy && (c.horizontalScrollAxisRange || c.verticalScrollAxisRange);
        });
    }
    SemanticsMatcher HasProgressBarRangeInfo(ui::ProgressBarRangeInfo info) {
        return Key(info.indeterminate ? "ProgressBarRangeInfo is indeterminate" :
                       std::format("ProgressBarRangeInfo = {{current={}, range={}..{}, steps={}}}", info.current, info.start, info.end, info.steps),
                   [info](const auto& c) { return c.progressBarRangeInfo == info; });
    }
    SemanticsMatcher IsEditable() { return Key("EditableText is defined", [](const auto& c) { return c.editableText.has_value() && c.isEditable != false; }); }
    SemanticsMatcher IsRoot() { return { "isRoot", [](const NodeRef& n) { return n.IsRoot(); } }; }
    SemanticsMatcher HasParent(SemanticsMatcher m) {
        return { "hasParentThat(" + m.Description() + ")", [m](const NodeRef& n) {
                    if (n.ancestors.empty()) return false;
                    NodeRef p{ n.ancestors.back(), { n.ancestors.begin(), n.ancestors.end() - 1 } };
                    return m.Matches(p);
                } };
    }
    SemanticsMatcher HasAnyAncestor(SemanticsMatcher m) {
        return { "hasAnyAncestorThat(" + m.Description() + ")", [m](const NodeRef& n) {
                    for (std::size_t i = n.ancestors.size(); i-- > 0;)
                        if (m.Matches({ n.ancestors[i], { n.ancestors.begin(), n.ancestors.begin() + std::ptrdiff_t(i) } })) return true;
                    return false;
                } };
    }
    SemanticsMatcher HasAnyChild(SemanticsMatcher m) {
        return { "hasAnyChildThat(" + m.Description() + ")", [m](const NodeRef& n) {
                    auto path = n.ancestors;
                    path.push_back(n.node);
                    return std::any_of(n.node->children.begin(), n.node->children.end(), [&](const ui::SemanticsNode& c) { return m.Matches({ &c, path }); });
                } };
    }
    SemanticsMatcher HasAnySibling(SemanticsMatcher m) {
        return { "hasAnySiblingThat(" + m.Description() + ")", [m](const NodeRef& n) {
                    const ui::SemanticsNode* parent = n.Parent();
                    if (!parent) return false;
                    return std::any_of(parent->children.begin(), parent->children.end(), [&](const ui::SemanticsNode& c) {
                        return &c != n.node && m.Matches({ &c, n.ancestors });
                    });
                } };
    }
    SemanticsMatcher HasAnyDescendant(SemanticsMatcher m) {
        return { "hasAnyDescendantThat(" + m.Description() + ")", [m](const NodeRef& n) {
                    bool found = false;
                    std::vector<const ui::SemanticsNode*> path = n.ancestors;
                    path.push_back(n.node);
                    for (const auto& c : n.node->children) Walk(c, path, [&](const NodeRef& r) { if (!found && m.Matches(r)) found = true; });
                    return found;
                } };
    }

    // --- the test --------------------------------------------------------------------------------

    ComposeUiTest::ComposeUiTest(ComposeUiTestOptions options) : m_Options(options) {
        auto& d = rt::Dispatcher::Main();
        m_WasVirtual = d.VirtualTime();
        d.SetVirtualTime(true);
        m_Owner.SetDensity({ options.density, options.fontScale });
        m_Owner.SetInputMode(options.inputMode);
        m_Owner.SetDialogHost({ .inWindow = true });
        m_Owner.SetText(options.text ? options.text : &m_DefaultText);
        if (!options.effectContext.Get<ui::TestMode>()) options.effectContext.Set(ui::TestMode::Default);
        rt::EffectContext::Scope context(std::make_shared<rt::EffectContext>(std::move(options.effectContext)));
        m_Composition = std::make_unique<rt::Composition>(m_Owner.Root(), d);
        // The user of whatever the content starts: AnswerPermission and AnswerPickers say what they do.
        ui::ActivityResultHost user;
        user.checkSelfPermission = [this](const std::string& p) { return Holds(p); };
        user.launch = [this](const std::string& key, const ui::Intent& intent) {
            rt::Dispatcher::Main().Post([this, key, result = AnswerTo(intent)] { m_Owner.ActivityResults().DispatchActivityResult(key, result); });
            return true;
        };
        m_Owner.ActivityResults().SetHost(std::move(user));
    }

    ComposeUiTest::~ComposeUiTest() {
        // Never run test callbacks while disposing the content: their captures may
        // already be gone. RunComposeUiTest performs the final synchronization.
        m_Integrity.reset();
        m_Composition->SetContent([] {});
        m_InFrame = true;
        Pump();
        m_Composition.reset();
        rt::Dispatcher::Main().RunPending();
        rt::Dispatcher::Main().SetVirtualTime(m_WasVirtual);
        if (!m_Permissions.empty()) ui::SetPermissionCheck({});
    }

    bool ComposeUiTest::Holds(const std::string& permission) const {
        const auto it = m_Permissions.find(permission);
        return it == m_Permissions.end() || it->second.held;
    }
    void ComposeUiTest::AnswerPermission(const std::string& permission, bool granted) {
        CheckUiThread();
        if (m_Permissions.empty()) ui::SetPermissionCheck([this](const std::string& p) { return Holds(p); });
        m_Permissions[permission] = { granted };
    }
    ui::ActivityResult ComposeUiTest::AnswerTo(const ui::Intent& intent) {
        namespace in = foundation::intents;
        ui::ActivityResult result;
        if (intent.action == in::kActionRequestPermissions) {
            const auto* asked = intent.extras.Get(in::kExtraPermissions);
            const auto* names = asked ? std::get_if<std::vector<std::string>>(asked) : nullptr;
            std::vector<std::int32_t> answers;
            for (const auto& p : names ? *names : std::vector<std::string>{}) {
                if (auto it = m_Permissions.find(p); it != m_Permissions.end()) it->second.held = it->second.answer;
                answers.push_back(Holds(p) ? in::kPermissionGranted : -1);
            }
            result = { ui::kResultOk, intent };
            result.data->extras.Put(in::kExtraPermissionGrantResults, answers);
        } else if (!m_Picks.empty()) {
            result = { ui::kResultOk, ui::Intent{} };
            result.data->data = m_Picks.front();
            result.data->clipUris = m_Picks;
        }
        return result;
    }

    void ComposeUiTest::SetContent(kiln::Function<void()> content) {
        CheckUiThread();
        m_Composition->SetContent([this, content = std::move(content)] {
            const auto density = m_Owner.ObservedDensity();
            ui::Configuration config;
            config.densityDpi = ui::RoundJava(density.density * 160);
            config.fontScale = density.fontScale;
            SetScreenSize(config, density.ToDpSize(ui::ToSize(m_Options.windowSize)));
            m_Composition->Provide(ui::LocalOwner, &m_Owner, [this, density, config, content] {
            m_Composition->Provide(ui::LocalConfiguration, config, [this, density, content] {
            m_Composition->Provide(ui::LocalWindowInfo, static_cast<const ui::WindowInfo*>(&m_Window), [this, density, content] {
            m_Composition->Provide(ui::LocalActivityResultRegistry, &m_Owner.ActivityResults(), [this, density, content] {
                // The test activity hosts the content WRAP_CONTENT: it measures with loose
                // constraints (up to the window) and sits at the top start.
                m_Composition->Provide(ui::LocalDensity, density, [this, content] {
                    m_Composition->Provide(lifecycle::LocalViewModelStoreOwner, lifecycle::ViewModelStoreOwnerPtr(m_Models), [this, content] {
                    m_Composition->Provide(lifecycle::LocalSavedStateRegistryOwner, lifecycle::SavedStateRegistryOwnerPtr(m_Models),
                                           [content] { foundation::Box({}, ui::Alignment::TopStart(), false, content); });
                    });
                });
            });
            });
            });
            });
        });
        // setContent composes now (composeInitial), whatever the clock.
        m_InFrame = true;
        Pump();
        m_InFrame = false;
        WaitForIdle();
    }

    ComposeUiTest::Models::Models() {
        registry.SetCurrentState(lifecycle::State::Created);
        lifecycle::EnableSavedStateHandles(*this);
        registry.SetCurrentState(lifecycle::State::Resumed);
    }
    lifecycle::ViewModelProvider::FactoryPtr ComposeUiTest::Models::DefaultViewModelProviderFactory() {
        return lifecycle::SavedStateViewModelFactory::Instance();
    }
    lifecycle::MutableCreationExtras ComposeUiTest::Models::DefaultViewModelCreationExtras() {
        lifecycle::MutableCreationExtras extras;
        extras.Set(lifecycle::SavedStateRegistryOwnerKey, static_cast<lifecycle::SavedStateRegistryOwner*>(this));
        extras.Set(lifecycle::ViewModelStoreOwnerKey, static_cast<lifecycle::ViewModelStoreOwner*>(this));
        return extras;
    }

    bool ComposeUiTest::Pump() {
        auto& d = rt::Dispatcher::Main();
        d.RunPending();
        // The Recomposer waits for a frame of the test clock: state changes recompose in the next
        // frame (after its frame callbacks), which WaitForIdle runs with autoAdvance; layout still
        // happens now.
        const bool recomposed = m_InFrame && rt::Composition::RecomposeAll();
        // Outside a frame, Snapshot.sendApplyNotifications: layout that read a changed state
        // (written in placement, say) is redone now; recomposition still waits for a frame.
        const bool applied = !m_InFrame && rt::Observation::ApplyChanges();
        m_Owner.MeasureAndLayout(m_Options.windowSize);
        d.RunPending();
        return recomposed || (applied && rt::Observation::HasPendingChanges());
    }

    void ComposeUiTest::RunFrame() {
        CheckUiThread();
        auto& d = rt::Dispatcher::Main();
        const auto step = MainTestClock::frameDelayMillis - m_Clock.m_Millis % MainTestClock::frameDelayMillis;
        d.AdvanceTimeBy(std::chrono::milliseconds(step));
        m_Clock.m_Millis += step;
        m_FrameNanos = m_Clock.m_Millis * 1'000'000;
        d.RunFrame(m_FrameNanos);
        struct InFrame {
            bool& flag;
            explicit InFrame(bool& f) : flag(f) { flag = true; }
            ~InFrame() { flag = false; }
        } inFrame(m_InFrame);
        Pump();
        // The frame draws too (Choreographer's draw traversal), into no target: draw-time
        // reads and their side effects (a veil, a layer block) happen as on a device.
        m_Owner.Draw(ui::DrawTarget{});
    }

    void ComposeUiTest::CheckUiThread() const {
        CheckSnapshotAccess();
        if (std::this_thread::get_id() != m_UiThread) throw std::logic_error("ComposeUiTest must be driven on its UI thread");
    }
    bool ComposeUiTest::HasPendingWork() const {
        CheckUiThread();
        auto& d = rt::Dispatcher::Main();
        const auto timer = d.NextTimer();
        return rt::Observation::HasPendingChanges() || m_Composition->HasInvalidScopes() || rt::Composition::AnyHasInvalidScopes() || m_Owner.NeedsMeasureOrLayout() ||
            d.HasFrameWaiters() || (timer && *timer <= d.Now());
    }
    void ComposeUiTest::RegisterIdlingResource(IdlingResource& resource) {
        CheckUiThread();
        if (std::ranges::find(m_IdlingResources, &resource) == m_IdlingResources.end()) m_IdlingResources.push_back(&resource);
    }
    void ComposeUiTest::UnregisterIdlingResource(IdlingResource& resource) {
        CheckUiThread();
        std::erase(m_IdlingResources, &resource);
    }
    void ComposeUiTest::WaitForIdle() {
        CheckUiThread();
        using Clock = std::chrono::steady_clock;
        constexpr int kMaxFrames = 60'000 / int(MainTestClock::frameDelayMillis);
        std::optional<Clock::time_point> deadline;
        for (int frames = 0;;) {
            for (int i = 0; i < 100 && Pump(); ++i) {}
            ThrowSnapshotFailure();
            if (m_Clock.autoAdvance && (rt::Dispatcher::Main().HasFrameWaiters() || m_Composition->HasInvalidScopes() || rt::Composition::AnyHasInvalidScopes() || rt::Observation::HasPendingChanges())) {
                if (++frames > kMaxFrames)
                    throw ComposeNotIdleException("WaitForIdle: frames were still wanted after a minute of the clock (an endless animation?)");
                RunFrame();
                continue;
            }
            std::vector<IdlingResource*> busy;
            for (auto* resource : m_IdlingResources) if (!resource->IsIdleNow()) busy.push_back(resource);
            if (busy.empty()) return;
            if (!deadline) deadline = Clock::now() + std::chrono::milliseconds(m_Options.idlingResourceTimeoutMillis);
            if (Clock::now() >= *deadline) {
                std::string message = "WaitForIdle: " + std::to_string(busy.size()) + " idling resource(s) still busy";
                for (auto* resource : busy) if (auto detail = resource->GetDiagnosticMessageIfBusy(); !detail.empty())
                    message += "\n" + detail;
                throw ComposeNotIdleException(message);
            }
            std::this_thread::sleep_until(std::min(*deadline, Clock::now() + std::chrono::milliseconds(10)));
        }
    }
    rt::Task<> ComposeUiTest::AwaitIdle() {
        co_await rt::Yield();
        WaitForIdle();
    }
    void ComposeUiTest::WaitUntil(const kiln::Function<bool()>& condition, std::int64_t timeoutMillis, const std::string& description) {
        CheckUiThread();
        using Clock = std::chrono::steady_clock;
        const auto end = Clock::now() + std::chrono::milliseconds(timeoutMillis);
        for (;;) {
            Pump();
            const bool done = condition();
            ThrowSnapshotFailure();
            if (done) break;
            if (Clock::now() >= end)
                throw ComposeTimeoutException(std::format("WaitUntil: the condition{} still failed after {} ms", description.empty() ? "" : " (" + description + ")", timeoutMillis));
            if (m_Clock.autoAdvance) RunFrame();
            std::this_thread::sleep_until(std::min(end, Clock::now() + std::chrono::milliseconds(10)));
        }
    }
    void ComposeUiTest::WaitUntilNodeCount(SemanticsMatcher matcher, int count, std::int64_t timeoutMillis, bool unmerged) {
        if (count < 0) throw std::invalid_argument("WaitUntilNodeCount: count cannot be negative");
        WaitUntil([&] { return All(Snapshot(unmerged), matcher).size() == std::size_t(count); }, timeoutMillis,
                  std::format("exactly {} nodes match ({})", count, matcher.Description()));
    }
    void ComposeUiTest::WaitUntilAtLeastOneExists(SemanticsMatcher matcher, std::int64_t timeoutMillis, bool unmerged) {
        WaitUntil([&] { return !All(Snapshot(unmerged), matcher).empty(); }, timeoutMillis,
                  std::format("at least one node matches ({})", matcher.Description()));
    }

    const ui::SemanticsNode& ComposeUiTest::Snapshot(bool unmerged) {
        if (m_SuppressImplicitWait) {
            auto& cache = m_CachedSnapshots[unmerged ? 1 : 0];
            if (!cache) cache = std::make_unique<ui::SemanticsNode>(m_Owner.BuildSemanticsTree(false, !unmerged, true));
            return *cache;
        }
        // Kept until the test ends: refs taken from a snapshot stay valid while assertions run.
        m_Snapshots.push_back(std::make_unique<ui::SemanticsNode>(m_Owner.BuildSemanticsTree(false, !unmerged, true)));
        if (m_Snapshots.size() > 64) m_Snapshots.erase(m_Snapshots.begin());
        return *m_Snapshots.back();
    }

    std::string ComposeUiTest::PrintTree(bool unmerged) {
        WaitForIdleImplicitly();
        return PrintToString(Snapshot(unmerged));
    }

    namespace {
        SemanticsNodeInteraction::Selector Matching(SemanticsMatcher m) {
            std::string d = m.Description();
            return { d, [m](const ui::SemanticsNode& root) { return All(root, m); } };
        }
    }

    SemanticsNodeInteraction ComposeUiTest::OnNode(SemanticsMatcher m, bool unmerged) {
        CheckSnapshotAccess();
        return { *this, Matching(std::move(m)), unmerged };
    }
    SemanticsNodeInteractionCollection ComposeUiTest::OnAllNodes(SemanticsMatcher m, bool unmerged) {
        CheckSnapshotAccess();
        return { *this, Matching(std::move(m)), unmerged };
    }
    SemanticsNodeInteraction ComposeUiTest::OnNodeWithText(std::string text, bool substring, bool ignoreCase, bool unmerged) {
        return OnNode(HasText(std::move(text), substring, ignoreCase), unmerged);
    }
    SemanticsNodeInteractionCollection ComposeUiTest::OnAllNodesWithText(std::string text, bool substring, bool ignoreCase, bool unmerged) {
        return OnAllNodes(HasText(std::move(text), substring, ignoreCase), unmerged);
    }
    SemanticsNodeInteraction ComposeUiTest::OnNodeWithContentDescription(std::string label, bool substring, bool ignoreCase, bool unmerged) {
        return OnNode(HasContentDescription(std::move(label), substring, ignoreCase), unmerged);
    }
    SemanticsNodeInteractionCollection ComposeUiTest::OnAllNodesWithContentDescription(std::string label, bool substring, bool ignoreCase, bool unmerged) {
        return OnAllNodes(HasContentDescription(std::move(label), substring, ignoreCase), unmerged);
    }
    SemanticsNodeInteraction ComposeUiTest::OnNodeWithTag(std::string tag, bool unmerged) { return OnNode(HasTestTag(std::move(tag)), unmerged); }
    SemanticsNodeInteractionCollection ComposeUiTest::OnAllNodesWithTag(std::string tag, bool unmerged) { return OnAllNodes(HasTestTag(std::move(tag)), unmerged); }
    SemanticsNodeInteraction ComposeUiTest::OnRoot(bool unmerged) { return OnNode(test::IsRoot(), unmerged); }

    // --- the clock ---------------------------------------------------------------------------------

    void MainTestClock::AdvanceTimeByFrame() { m_Test.RunFrame(); }
    void MainTestClock::AdvanceTimeBy(std::int64_t ms, bool ignoreFrameDuration) {
        m_Test.CheckUiThread();
        if (ms <= 0) return;
        if (!ignoreFrameDuration && ms % frameDelayMillis) ms += frameDelayMillis - ms % frameDelayMillis;
        for (auto step = frameDelayMillis - m_Millis % frameDelayMillis; ms >= step; step = frameDelayMillis) {
            m_Test.RunFrame();
            ms -= step;
        }
        if (ms) {
            rt::Dispatcher::Main().AdvanceTimeBy(std::chrono::milliseconds(ms));
            m_Millis += ms;
            m_Test.Pump();
        }
    }
    void MainTestClock::AdvanceTimeUntil(const kiln::Function<bool()>& condition, std::int64_t timeoutMillis) {
        m_Test.CheckUiThread();
        const std::int64_t end = m_Millis + timeoutMillis;
        while (!condition()) {
            m_Test.ThrowSnapshotFailure();
            if (m_Millis >= end) throw ComposeTimeoutException(std::format("AdvanceTimeUntil: the condition still failed after {} ms", timeoutMillis));
            m_Test.RunFrame();
        }
        m_Test.ThrowSnapshotFailure();
    }

    // --- interactions ----------------------------------------------------------------------------

    std::vector<NodeRef> SemanticsNodeInteraction::Fetch() const {
        m_Test->WaitForIdleImplicitly();
        return m_Selector->select(m_Test->Snapshot(m_Unmerged));
    }

    NodeRef SemanticsNodeInteraction::FetchOne(const std::string& error) const {
        std::vector<NodeRef> nodes = Fetch();
        if (nodes.size() == 1) return nodes.front();
        std::string msg = (error.empty() ? std::string("Failed to fetch the node.") : error) + "\n";
        if (nodes.empty()) msg += "Reason: Expected exactly '1' node but could not find any node that satisfies: (" + m_Selector->description + ")\n";
        else msg += std::format("Reason: Expected exactly '1' node but found '{}' nodes that satisfy: ({})\n", nodes.size(), m_Selector->description) + Describe(nodes);
        throw AssertionError(msg);
    }

    ui::SemanticsNode SemanticsNodeInteraction::FetchSemanticsNode(const std::string& error) const { return *FetchOne(error).node; }

    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertExists(const std::string& error) {
        FetchOne(error.empty() ? "Failed: assertExists." : error);
        return *this;
    }
    void SemanticsNodeInteraction::AssertDoesNotExist() {
        std::vector<NodeRef> nodes = Fetch();
        if (!nodes.empty())
            throw AssertionError(std::format("Failed: assertDoesNotExist.\nReason: Did not expect any node but found '{}' nodes that satisfy: ({})\n", nodes.size(), m_Selector->description) + Describe(nodes));
    }

    bool SemanticsNodeInteraction::IsDisplayed() const {
        std::vector<NodeRef> nodes = Fetch();
        if (nodes.empty()) return false;
        if (nodes.size() > 1) throw AssertionError(std::format("Failed to perform isDisplayed check: Expected at most 1 node but found {} nodes that satisfy ({})", nodes.size(), m_Selector->description));
        const ui::SemanticsNode& n = *nodes.front().node;
        if (n.layout && !n.layout->IsPlaced() && n.id != -1) return false;
        for (const auto* a : nodes.front().ancestors)
            if (a->layout && a->id != -1 && !a->layout->IsPlaced()) return false;
        const ui::IntSize w = m_Test->m_Options.windowSize;
        const ui::Rect& b = n.boundsInRoot;   // clipped by its ancestors
        const float l = std::max(b.left, 0.f), t = std::max(b.top, 0.f), r = std::min(b.right, float(w.width)), bt = std::min(b.bottom, float(w.height));
        return r - l > 0 && bt - t > 0;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertIsDisplayed() {
        if (!IsDisplayed()) {
            std::string msg = "Assert failed: The component is not displayed!\n";
            std::vector<NodeRef> nodes = Fetch();
            if (nodes.empty()) msg += "Reason: no node satisfies (" + m_Selector->description + ")\n";
            else msg += Describe(nodes);
            throw AssertionError(msg);
        }
        return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::AssertIsNotDisplayed() {
        if (IsDisplayed()) throw AssertionError("Assert failed: The component is displayed!\n" + Describe(Fetch()));
        return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::Assert(const SemanticsMatcher& matcher, const std::string& prefix) {
        NodeRef n = FetchOne("Failed to assert the following: (" + matcher.Description() + ")");
        if (!matcher.Matches(n)) {
            std::string msg = (prefix.empty() ? "" : prefix + "\n") + "Failed to assert the following: (" + matcher.Description() + ")\nSemantics of the node:\n";
            Print(*n.node, 0, 0, msg);
            msg += "Selector used: (" + m_Selector->description + ")\n";
            throw AssertionError(msg);
        }
        return *this;
    }

    // --- actions ---------------------------------------------------------------------------------

    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformClick() {
        // performClickImpl: a touch click at the node's centre.
        return PerformTouchInput([](TouchInjectionScope& s) { s.Click(); });
    }

    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformSemanticsAction(const std::string& name, const kiln::Function<bool(const ui::SemanticsConfiguration&)>& invoke) {
        const ui::SemanticsNode n = FetchSemanticsNode("Failed to perform " + name + ".");
        if (!invoke(n.config)) {
            std::string msg = "Failed to perform " + name + ": the node has no such action, or it returned false.\nSemantics of the node:\n";
            Print(n, 0, 0, msg);
            throw AssertionError(msg);
        }
        m_Test->WaitForIdleImplicitly();
        return *this;
    }

    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformScrollTo() {
        // scrollToNode: the closest scrollable ancestor scrolls by the least that shows the node
        // whole (or fills its viewport with it), until nothing more is needed.
        for (int attempt = 0; attempt < 100; ++attempt) {
            NodeRef ref = FetchOne("Action performScrollTo() failed.");
            const ui::SemanticsNode* scrollable = nullptr;
            for (std::size_t i = ref.ancestors.size(); i-- > 0;)
                if (ref.ancestors[i]->config.scrollBy) { scrollable = ref.ancestors[i]; break; }
            if (!scrollable) throw AssertionError("Action performScrollTo() failed: the node has no scrollable ancestor (ScrollBy)");
            const ui::Rect v = scrollable->boundsInRoot, t = ref.node->unclippedBoundsInRoot;
            auto minimum = [](float start, float end, float vStart, float vEnd) {
                const float a = start - vStart, b = end - vEnd;
                // An oversized node already covering the viewport needs no scroll, just
                // as a smaller node that's fully inside needs none.
                if ((a <= 0 && b >= 0) || (b <= 0 && a >= 0)) return 0.f;
                return std::abs(a) < std::abs(b) ? a : b;
            };
            float dx = minimum(t.left, t.right, v.left, v.right), dy = minimum(t.top, t.bottom, v.top, v.bottom);
            if (scrollable->config.horizontalScrollAxisRange && scrollable->config.horizontalScrollAxisRange->reverseScrolling) dx = -dx;
            if (scrollable->config.verticalScrollAxisRange && scrollable->config.verticalScrollAxisRange->reverseScrolling) dy = -dy;
            if (std::abs(dx) < 0.5f && std::abs(dy) < 0.5f) return *this;
            if (!m_Test->m_Clock.autoAdvance)
                throw AssertionError("Action performScrollTo() cannot scroll the node into view because mainClock.autoAdvance is false");
            scrollable->config.scrollBy(dx, dy);
            m_Test->WaitForIdleImplicitly();
        }
        throw AssertionError("Action performScrollTo() failed: the node did not come into view");
    }

    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformScrollToIndex(int index) {
        return PerformSemanticsAction("performScrollToIndex", [index](const ui::SemanticsConfiguration& c) { return c.scrollToIndex && c.scrollToIndex(index); });
    }

    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformScrollToKey(const rt::Key& key) {
        return PerformSemanticsAction("performScrollToKey", [&](const ui::SemanticsConfiguration& c) {
            if (!c.indexForKey || !c.scrollToIndex) return false;
            const int index = c.indexForKey(key);
            if (index < 0) throw std::invalid_argument("performScrollToKey: the key was not found");
            return c.scrollToIndex(index);
        });
    }

    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformScrollToNode(SemanticsMatcher matcher) {
        const auto query = OnDescendants().Filter(matcher);
        auto scrollToMatch = [&] {
            if (query.FetchSemanticsNodes().empty()) return false;
            query.OnFirst().PerformScrollTo();
            return true;
        };
        if (scrollToMatch()) return *this;

        auto position = [](const auto& axis) { return axis ? axis->value() : 0.f; };
        auto atEnd = [&](const auto& axis) { return !axis || position(axis) >= axis->maxValue(); };
        const auto error = "No node matching " + matcher.Description() + " in the scrollable container";
        auto node = FetchSemanticsNode("Failed to performScrollToNode.");
        if (!node.config.scrollToIndex || !node.config.scrollBy) throw AssertionError(error);
        if (position(node.config.horizontalScrollAxisRange) != 0 || position(node.config.verticalScrollAxisRange) != 0) {
            PerformScrollToIndex(0);
            if (scrollToMatch()) return *this;
        }
        for (;;) {
            node = FetchSemanticsNode("Failed to performScrollToNode.");
            const auto& x = node.config.horizontalScrollAxisRange;
            const auto& y = node.config.verticalScrollAxisRange;
            if (atEnd(x) && atEnd(y)) throw AssertionError(error);
            const auto before = ui::Offset{position(x), position(y)};
            const auto viewport = node.unclippedBoundsInRoot;
            if (!m_Test->m_Clock.autoAdvance || !node.config.scrollBy ||
                !node.config.scrollBy(x ? viewport.Width() : 0, y ? viewport.Height() : 0))
                throw AssertionError("performScrollToNode could not scroll to " + matcher.Description());
            m_Test->WaitForIdleImplicitly();
            if (scrollToMatch()) return *this;
            const auto after = FetchSemanticsNode().config;
            if (ui::Offset{position(after.horizontalScrollAxisRange), position(after.verticalScrollAxisRange)} == before)
                throw AssertionError(error + " (scrolling made no progress)");
        }
    }

    namespace {
        // getNodeAndFocus: an editable node, focused first.
        void Focus(SemanticsNodeInteraction& n, bool requireEditable) {
            const ui::SemanticsNode node = n.FetchSemanticsNode("Failed to perform text input.");
            if (requireEditable && !node.config.editableText) {
                std::string msg = "Failed to perform text input: the node is not editable.\nSemantics of the node:\n";
                Print(node, 0, 0, msg);
                throw AssertionError(msg);
            }
            if (node.config.focused != true && node.config.requestFocus) n.RequestFocus();
        }
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::RequestFocus() {
        return PerformSemanticsAction("requestFocus", [](const ui::SemanticsConfiguration& c) { return c.requestFocus && c.requestFocus(); });
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformTextInput(const std::string& text) {
        Focus(*this, true);
        return PerformSemanticsAction("performTextInput", [&text](const ui::SemanticsConfiguration& c) { return c.insertTextAtCursor && c.insertTextAtCursor(text); });
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformTextReplacement(const std::string& text) {
        Focus(*this, true);
        return PerformSemanticsAction("performTextReplacement", [&text](const ui::SemanticsConfiguration& c) { return c.setText && c.setText(text); });
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformTextInputSelection(int start, int end) {
        Focus(*this, false);
        return PerformSemanticsAction("performTextInputSelection", [=](const ui::SemanticsConfiguration& c) { return c.setSelection && c.setSelection(start, end, true); });
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformImeAction() {
        Assert(HasPerformImeAction(), "Failed to perform IME action.");
        Focus(*this, false);
        return PerformSemanticsAction("performImeAction", [](const ui::SemanticsConfiguration& c) { return c.onImeAction && c.onImeAction(); });
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformCustomAccessibilityActionWithLabel(const std::string& label) {
        return PerformCustomAccessibilityActionWithLabelMatching([&](const std::string& actual) { return actual == label; }, label);
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformCustomAccessibilityActionWithLabelMatching(
        const kiln::Function<bool(const std::string&)>& matches, const std::string& description) {
        const ui::SemanticsNode node = FetchSemanticsNode("Failed to find custom accessibility actions.");
        const ui::CustomAccessibilityAction* action = nullptr;
        int count = 0;
        for (const auto& candidate : node.config.customActions) if (matches(candidate.label)) {
            action = &candidate;
            ++count;
        }
        if (count != 1 || !action->action) {
            std::string msg = std::format("Expected exactly one callable custom accessibility action matching [{}], found {}.\n", description, count);
            Print(node, 0, 0, msg);
            throw AssertionError(msg);
        }
        action->action();
        m_Test->WaitForIdleImplicitly();
        return *this;
    }

    // --- selectors ---------------------------------------------------------------------------------

    namespace {
        // A selector relative to the one node another selector finds.
        SemanticsNodeInteraction::Selector Relative(std::shared_ptr<SemanticsNodeInteraction::Selector> base, std::string what,
                                                    kiln::Function<std::vector<NodeRef>(const NodeRef&)> step) {
            std::string d = "(" + base->description + ")." + what;
            return { d, [base, step](const ui::SemanticsNode& root) {
                        std::vector<NodeRef> from = base->select(root);
                        if (from.size() != 1) return std::vector<NodeRef>{};
                        return step(from.front());
                    } };
        }
        std::vector<NodeRef> Children(const NodeRef& n) {
            std::vector<NodeRef> out;
            auto path = n.ancestors;
            path.push_back(n.node);
            for (const auto& c : n.node->children) out.push_back({ &c, path });
            return out;
        }
    }
    SemanticsNodeInteractionCollection SemanticsNodeInteraction::OnChildren() const {
        return { *m_Test, Relative(m_Selector, "children", Children), m_Unmerged };
    }
    SemanticsNodeInteractionCollection SemanticsNodeInteraction::OnDescendants() const {
        return { *m_Test, Relative(m_Selector, "descendants", [](const NodeRef& n) {
                    std::vector<NodeRef> out;
                    auto path = n.ancestors;
                    path.push_back(n.node);
                    for (const auto& child : n.node->children) Walk(child, path, [&](const NodeRef& r) { out.push_back(r); });
                    return out;
                }), m_Unmerged };
    }
    SemanticsNodeInteraction SemanticsNodeInteraction::OnChild() const {
        return { *m_Test, Relative(m_Selector, "child", Children), m_Unmerged };
    }
    SemanticsNodeInteraction SemanticsNodeInteraction::OnChildAt(int index) const {
        return { *m_Test, Relative(m_Selector, std::format("child[{}]", index), [index](const NodeRef& n) {
                    auto c = Children(n);
                    return index >= 0 && std::size_t(index) < c.size() ? std::vector<NodeRef>{ c[std::size_t(index)] } : std::vector<NodeRef>{};
                }), m_Unmerged };
    }
    SemanticsNodeInteraction SemanticsNodeInteraction::OnParent() const {
        return { *m_Test, Relative(m_Selector, "parent", [](const NodeRef& n) {
                    if (n.ancestors.empty()) return std::vector<NodeRef>{};
                    return std::vector<NodeRef>{ { n.ancestors.back(), { n.ancestors.begin(), n.ancestors.end() - 1 } } };
                }), m_Unmerged };
    }
    SemanticsNodeInteractionCollection SemanticsNodeInteraction::OnSiblings() const {
        return { *m_Test, Relative(m_Selector, "siblings", [](const NodeRef& n) {
                    std::vector<NodeRef> out;
                    if (n.ancestors.empty()) return out;
                    for (const auto& c : n.ancestors.back()->children) if (&c != n.node) out.push_back({ &c, n.ancestors });
                    return out;
                }), m_Unmerged };
    }
    SemanticsNodeInteraction SemanticsNodeInteraction::OnSibling() const {
        return OnSiblings().FilterToOne({ "any", [](const NodeRef&) { return true; } });
    }
    SemanticsNodeInteractionCollection SemanticsNodeInteraction::OnAncestors() const {
        return { *m_Test, Relative(m_Selector, "ancestors", [](const NodeRef& n) {
                    std::vector<NodeRef> out;
                    for (std::size_t i = n.ancestors.size(); i-- > 0;)
                        out.push_back({ n.ancestors[i], { n.ancestors.begin(), n.ancestors.begin() + std::ptrdiff_t(i) } });
                    return out;
                }), m_Unmerged };
    }

    std::string SemanticsNodeInteraction::PrintToString(int maxDepth) const {
        std::vector<NodeRef> nodes = Fetch();
        std::string out;
        for (const NodeRef& n : nodes) Print(*n.node, 0, maxDepth, out);
        return out.empty() ? "Nodes found: none\n" : out;
    }

    // --- collections ---------------------------------------------------------------------------

    std::vector<NodeRef> SemanticsNodeInteractionCollection::Fetch() const {
        m_Test->WaitForIdleImplicitly();
        return m_Selector->select(m_Test->Snapshot(m_Unmerged));
    }
    std::vector<ui::SemanticsNode> SemanticsNodeInteractionCollection::FetchSemanticsNodes() const {
        std::vector<ui::SemanticsNode> out;
        for (const NodeRef& n : Fetch()) out.push_back(*n.node);
        return out;
    }
    SemanticsNodeInteraction SemanticsNodeInteractionCollection::operator[](int index) const {
        auto base = m_Selector;
        return { *m_Test, { std::format("({})[{}]", base->description, index), [base, index](const ui::SemanticsNode& root) {
                               auto all = base->select(root);
                               return index >= 0 && std::size_t(index) < all.size() ? std::vector<NodeRef>{ all[std::size_t(index)] } : std::vector<NodeRef>{};
                           } }, m_Unmerged };
    }
    SemanticsNodeInteraction SemanticsNodeInteractionCollection::OnLast() const {
        auto base = m_Selector;
        return { *m_Test, { "(" + base->description + ").last", [base](const ui::SemanticsNode& root) {
                               auto all = base->select(root);
                               return all.empty() ? std::vector<NodeRef>{} : std::vector<NodeRef>{ all.back() };
                           } }, m_Unmerged };
    }
    SemanticsNodeInteractionCollection& SemanticsNodeInteractionCollection::AssertCountEquals(int expected) {
        std::vector<NodeRef> nodes = Fetch();
        if (int(nodes.size()) != expected)
            throw AssertionError(std::format("Failed to assert count of nodes.\nReason: Expected '{}' nodes but found '{}' nodes that satisfy: ({})\n", expected, nodes.size(), m_Selector->description) + Describe(nodes));
        return *this;
    }
    SemanticsNodeInteractionCollection& SemanticsNodeInteractionCollection::AssertAny(const SemanticsMatcher& m) {
        std::vector<NodeRef> nodes = Fetch();
        if (nodes.empty() || std::none_of(nodes.begin(), nodes.end(), [&](const NodeRef& n) { return m.Matches(n); }))
            throw AssertionError("Failed to assertAny(" + m.Description() + ")\n" + Describe(nodes));
        return *this;
    }
    SemanticsNodeInteractionCollection& SemanticsNodeInteractionCollection::AssertAll(const SemanticsMatcher& m) {
        std::vector<NodeRef> nodes = Fetch();
        std::vector<NodeRef> violations;
        for (const NodeRef& n : nodes) if (!m.Matches(n)) violations.push_back(n);
        if (!violations.empty()) throw AssertionError("Failed to assertAll(" + m.Description() + ")\nFound nodes that do not match:\n" + Describe(violations));
        return *this;
    }
    SemanticsNodeInteractionCollection SemanticsNodeInteractionCollection::Filter(SemanticsMatcher m) const {
        auto base = m_Selector;
        return { *m_Test, { "(" + base->description + ").filter(" + m.Description() + ")", [base, m](const ui::SemanticsNode& root) {
                               std::vector<NodeRef> out;
                               for (const NodeRef& n : base->select(root)) if (m.Matches(n)) out.push_back(n);
                               return out;
                           } }, m_Unmerged };
    }
    SemanticsNodeInteraction SemanticsNodeInteractionCollection::FilterToOne(SemanticsMatcher m) const {
        auto base = m_Selector;
        return { *m_Test, { "(" + base->description + ").filterToOne(" + m.Description() + ")", [base, m](const ui::SemanticsNode& root) {
                               std::vector<NodeRef> out;
                               for (const NodeRef& n : base->select(root)) if (m.Matches(n)) out.push_back(n);
                               return out;
                           } }, m_Unmerged };
    }

    std::string PrintToString(const ui::SemanticsNode& node, int maxDepth) {
        std::string out;
        Print(node, 0, maxDepth, out);
        return out;
    }

}
