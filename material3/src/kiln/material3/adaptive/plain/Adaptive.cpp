#include "kiln/material3/adaptive/plain/Adaptive.h"

#include "kiln/material3/DragHandle.h"
#include "kiln/material3/SheetState.h"
#include "kiln/material3/adaptive/navigation3/SceneStrategies.h"
#include "kiln/runtime/Composition.h"

#include <algorithm>
#include <cmath>

namespace kiln::material3::adaptive::plain {

    namespace n3 = kiln::navigation3;
    namespace m3n = material3::adaptive::navigation3;
    using ui::Dp;
    using Role = ThreePaneScaffoldRole;
    using Text = std::string;

    namespace {
        rt::Composition& Here() { return rt::Composition::Here(); }
        std::optional<ui::Color> Given(ui::Color c) { return c.Specified() ? std::optional(c) : std::nullopt; }
        std::optional<Dp> InDp(const std::optional<float>& v) { return v ? std::optional(Dp(*v)) : std::nullopt; }

        // The type the scaffold around was given, for its items.
        rt::Local<SuiteType> LocalSuiteType{ SuiteType::Auto };
        std::optional<NavigationSuiteType> TypeOf(SuiteType t) {
            switch (t) {
                case SuiteType::Auto: return std::nullopt;
                case SuiteType::ShortBar: return NavigationSuiteType::ShortNavigationBarCompact;
                case SuiteType::ShortBarMedium: return NavigationSuiteType::ShortNavigationBarMedium;
                case SuiteType::Rail: return NavigationSuiteType::WideNavigationRailCollapsed;
                case SuiteType::WideRail: return NavigationSuiteType::WideNavigationRailExpanded;
                case SuiteType::OldBar: return NavigationSuiteType::NavigationBar;
                case SuiteType::OldRail: return NavigationSuiteType::NavigationRail;
                case SuiteType::Drawer: return NavigationSuiteType::NavigationDrawer;
                case SuiteType::None: return NavigationSuiteType::None;
            }
            return std::nullopt;
        }
        SuiteType TypeOf(NavigationSuiteType t) {
            switch (t) {
                case NavigationSuiteType::ShortNavigationBarCompact: return SuiteType::ShortBar;
                case NavigationSuiteType::ShortNavigationBarMedium: return SuiteType::ShortBarMedium;
                case NavigationSuiteType::WideNavigationRailCollapsed: return SuiteType::Rail;
                case NavigationSuiteType::WideNavigationRailExpanded: return SuiteType::WideRail;
                case NavigationSuiteType::NavigationBar: return SuiteType::OldBar;
                case NavigationSuiteType::NavigationRail: return SuiteType::OldRail;
                case NavigationSuiteType::NavigationDrawer: return SuiteType::Drawer;
                case NavigationSuiteType::None: break;
            }
            return SuiteType::None;
        }
        void Paint(ui::Color& to, ui::Color from) { if (from.Specified()) to = from; }

        constexpr Role RoleOf(Pane p) { return p == Pane::Main ? Role::Primary : p == Pane::Side ? Role::Secondary : Role::Tertiary; }
        constexpr Pane PaneOf(Role r) { return r == Role::Primary ? Pane::Main : r == Role::Secondary ? Pane::Side : Pane::Extra; }
        BackNavigationBehavior BackOf(BackUntil u) {
            switch (u) {
                case BackUntil::Latest: return BackNavigationBehavior::PopLatest;
                case BackUntil::PaneChanges: return BackNavigationBehavior::PopUntilCurrentDestinationChange;
                case BackUntil::ContentChanges: return BackNavigationBehavior::PopUntilContentChange;
                case BackUntil::LayoutChanges: break;
            }
            return BackNavigationBehavior::PopUntilScaffoldValueChange;
        }
        PaneState StateOf(const PaneAdaptedValue& v) {
            switch (v.kind) {
                case PaneAdaptedValue::Kind::Expanded: return PaneState::Expanded;
                case PaneAdaptedValue::Kind::Reflowed: return PaneState::Reflowed;
                case PaneAdaptedValue::Kind::Levitated: return PaneState::Levitated;
                case PaneAdaptedValue::Kind::Hidden: break;
            }
            return PaneState::Hidden;
        }

        PaneScaffoldDirective DirectiveOf(const PanesOptions& o) {
            const WindowAdaptiveInfo info = CurrentWindowAdaptiveInfoV2();
            const HingePolicy hinges = o.avoid == HingeAvoidance::Always      ? HingePolicy::AlwaysAvoid
                                       : o.avoid == HingeAvoidance::Occluding ? HingePolicy::AvoidOccluding
                                       : o.avoid == HingeAvoidance::Never     ? HingePolicy::NeverAvoid
                                                                              : HingePolicy::AvoidSeparating;
            PaneScaffoldDirective d = o.twoOnMedium ? CalculatePaneScaffoldDirectiveWithTwoPanesOnMediumWidth(info, hinges) : CalculatePaneScaffoldDirective(info, hinges);
            // As far apart as the panes a window has room for.
            if (o.columns) { d.maxHorizontalPartitions = std::clamp(*o.columns, 1, 3); d.horizontalPartitionSpacerSize = Dp(d.maxHorizontalPartitions > 1 ? 24.0f : 0.0f); }
            if (o.rows) { d.maxVerticalPartitions = std::clamp(*o.rows, 1, 2); d.verticalPartitionSpacerSize = Dp(d.maxVerticalPartitions > 1 ? 24.0f : 0.0f); }
            if (o.columnGap) d.horizontalPartitionSpacerSize = Dp(*o.columnGap);
            if (o.rowGap) d.verticalPartitionSpacerSize = Dp(*o.rowGap);
            if (o.paneWidth) d.defaultPanePreferredWidth = Dp(*o.paneWidth);
            if (o.paneHeight) d.defaultPanePreferredHeight = Dp(*o.paneHeight);
            if (o.focusCurrent) d.shouldAutoFocusCurrentDestination = *o.focusCurrent;
            return d;
        }

        std::optional<DockedEdge> EdgeOf(Edge e) {
            switch (e) {
                case Edge::Top: return DockedEdge::Top;
                case Edge::Bottom: return DockedEdge::Bottom;
                case Edge::Start: return DockedEdge::Start;
                case Edge::End: return DockedEdge::End;
                case Edge::None: break;
            }
            return std::nullopt;
        }
        // `scrim` is kept from one call to the next: another one would be another way to adapt.
        AdaptStrategy StrategyOf(const std::optional<Adapt>& given, const AdaptStrategy& usual, const PaneScaffoldDirective& d, ScrimContent& scrim,
                                 kiln::Function<void()> back, rt::Key key) {
            if (!given) return usual;
            const Adapt& a = *given;
            if (a.kind == NoRoom::Hide) return AdaptStrategy::Hide();
            if (a.kind == NoRoom::Reflow) return AdaptStrategy::Reflow(RoleOf(a.under));
            if (a.scrim && !scrim)
                scrim = std::make_shared<const kiln::Function<void()>>(
                    [back = std::move(back), color = Given(a.scrimColor)] { LevitatedPaneScrim({}, back, color); });
            std::shared_ptr<DragToResizeState> resize;
            if (const auto edge = EdgeOf(a.at)) resize = RememberDragToResizeState(*edge, InDp(a.minSize), InDp(a.maxSize), key);
            const AdaptStrategy over = AdaptStrategy::Levitate(a.alignment, a.scrim ? scrim : nullptr, std::move(resize));
            return a.onlyIfSinglePane ? over.OnlyIfSinglePane(d) : over;
        }
        ThreePaneScaffoldAdaptStrategies StrategiesOf(const PanesOptions& o, bool list, const PaneScaffoldDirective& d, std::array<ScrimContent, 3>& scrims,
                                                      const kiln::Function<void()>& back) {
            const ThreePaneScaffoldAdaptStrategies usual = list ? ListDetailPaneScaffoldDefaults::adaptStrategies() : SupportingPaneScaffoldDefaults::adaptStrategies();
            return { StrategyOf(o.main, usual.primary, d, scrims[0], back, rt::Key("main")), StrategyOf(o.side, usual.secondary, d, scrims[1], back, rt::Key("side")),
                     StrategyOf(o.extra, usual.tertiary, d, scrims[2], back, rt::Key("extra")) };
        }
        std::vector<PaneExpansionAnchor> AnchorsOf(const std::vector<Anchor>& from) {
            std::vector<PaneExpansionAnchor> out;
            for (const Anchor& a : from)
                out.push_back(a.kind == AnchorKind::Part        ? PaneExpansionAnchor::Proportion(a.at)
                              : a.kind == AnchorKind::FromStart ? PaneExpansionAnchor::OffsetFromStart(Dp(a.at))
                                                                : PaneExpansionAnchor::OffsetFromEnd(Dp(a.at)));
            return out;
        }
        DragHandleContent HandleOf(bool usual, kiln::Function<void()> own) {
            if (!usual && !own) return {};
            return [own = std::move(own)](const ThreePaneScaffoldScope& scope, PaneExpansionState& split) {
                auto& source = Here().Remember<std::shared_ptr<foundation::MutableInteractionSource>>([] { return std::make_shared<foundation::MutableInteractionSource>(); });
                const Modifier m = scope.PaneExpansionDraggable({}, split, Dp(48), source);
                if (own) foundation::Box(m, ui::Alignment::Center(), false, own);
                else VerticalDragHandle(m, { .interactionSource = source });
            };
        }
        ThreePaneScaffoldHorizontalOrder OrderOf(PaneOrder o, bool list) {
            constexpr Role M = Role::Primary, S = Role::Secondary, E = Role::Tertiary;
            switch (o) {
                case PaneOrder::MainSideExtra: return { M, S, E };
                case PaneOrder::MainExtraSide: return { M, E, S };
                case PaneOrder::SideMainExtra: return { S, M, E };
                case PaneOrder::SideExtraMain: return { S, E, M };
                case PaneOrder::ExtraMainSide: return { E, M, S };
                case PaneOrder::ExtraSideMain: return { E, S, M };
                case PaneOrder::Usual: break;
            }
            return list ? ListDetailPaneScaffoldDefaults::PaneOrder : SupportingPaneScaffoldDefaults::PaneOrder;
        }
        PaneContent PaneOf(kiln::Function<void()> content, const std::optional<PaneLook>& look) {
            if (!content) return {};
            return [content = std::move(content), l = look.value_or(PaneLook{})](const ThreePaneScaffoldPaneScope& scope) {
                Modifier m;
                if (l.width) m = scope.PreferredWidth(std::move(m), Dp(*l.width));
                else if (l.widthPart) m = scope.PreferredWidth(std::move(m), *l.widthPart);
                if (l.height) m = scope.PreferredHeight(std::move(m), Dp(*l.height));
                else if (l.heightPart) m = scope.PreferredHeight(std::move(m), *l.heightPart);
                if (l.margin > 0) m = scope.PaneMarginsMod(std::move(m), foundation::PaddingValues{ Dp(l.margin), Dp(l.margin), Dp(l.margin), Dp(l.margin) });
                if (l.still) {
                    if (l.shape) m = foundation::Clip(std::move(m), l.shape);
                    foundation::Box(m, ui::Alignment::TopStart(), false, content);
                    return;
                }
                AnimatedPaneOptions o;
                o.enterTransition = l.enter;
                o.exitTransition = l.exit;
                o.boundsAnimationSpec = l.bounds;
                o.shape = l.shape;
                o.dragToResizeHandle = [](DragToResizeState& s) {
                    if (s.IsHorizontal()) VerticalDragHandle();
                    else BottomSheetDefaults::DragHandle();
                };
                AnimatedPane(scope, m, o, content);
            };
        }

        rt::Task<> Back(ThreePaneScaffoldNavigator<Text>* nav, BackNavigationBehavior until) { co_await nav->NavigateBack(until); }

        Panes& RememberPanes(const PanesOptions& o, bool list, rt::Key key) {
            auto& panes = *Here().Remember<std::shared_ptr<Panes>>([] { return std::make_shared<Panes>(); }, {}, key);
            const PaneScaffoldDirective d = DirectiveOf(o);
            const ThreePaneScaffoldAdaptStrategies strategies = StrategiesOf(o, list, d, panes.m_Scrims, [p = &panes] { p->GoBack(); });
            std::optional<std::vector<ThreePaneScaffoldDestinationItem<Text>>> start;
            if (!o.start.empty()) {
                start.emplace();
                for (const Destination& s : o.start) start->push_back({ RoleOf(s.pane), s.content });
            }
            panes.m_List = list;
            panes.m_Nav = list ? &RememberListDetailPaneScaffoldNavigator<Text>(d, strategies, o.historyAware, start, rt::AutoSaver<Text>(), key)
                               : &RememberSupportingPaneScaffoldNavigator<Text>(d, strategies, o.historyAware, start, rt::AutoSaver<Text>(), key);
            PaneExpansionStateOptions split;
            split.anchoringAnimationSpec = o.anchorSpec;
            split.flingBehavior = o.fling;
            split.consumeDragDelta = o.takeDrag;
            split.anchors = panes.m_Anchors = AnchorsOf(o.anchors);
            split.initialAnchoredIndex = o.startAnchor >= 0 && o.startAnchor < int(split.anchors.size()) ? o.startAnchor : -1;
            panes.m_Split = &RememberPaneExpansionState(panes.m_Nav->ScaffoldValue(), split, key);
            return panes;
        }
    }

    // --- The window -------------------------------------------------------------------------------

    Window CurrentWindow() {
        const WindowAdaptiveInfo info = CurrentWindowAdaptiveInfoV2();
        const WindowSizeClass& c = info.windowSizeClass;
        Window w;
        w.width = c.minWidthDp >= WindowSizeClass::WIDTH_DP_EXTRA_LARGE_LOWER_BOUND ? SizeClass::ExtraLarge
                  : c.minWidthDp >= WindowSizeClass::WIDTH_DP_LARGE_LOWER_BOUND     ? SizeClass::Large
                  : c.minWidthDp >= WindowSizeClass::WIDTH_DP_EXPANDED_LOWER_BOUND  ? SizeClass::Expanded
                  : c.minWidthDp >= WindowSizeClass::WIDTH_DP_MEDIUM_LOWER_BOUND    ? SizeClass::Medium
                                                                                    : SizeClass::Compact;
        w.height = c.minHeightDp >= WindowSizeClass::HEIGHT_DP_EXPANDED_LOWER_BOUND ? SizeClass::Expanded
                   : c.minHeightDp >= WindowSizeClass::HEIGHT_DP_MEDIUM_LOWER_BOUND ? SizeClass::Medium
                                                                                    : SizeClass::Compact;
        w.isTabletop = info.windowPosture.isTabletop;
        w.hinges = int(info.windowPosture.hingeList.size());
        return w;
    }
    void EachHinge(kiln::Function<void(const Hinge&)> hinge) {
        for (const HingeInfo& h : CurrentWindowAdaptiveInfo().windowPosture.hingeList)
            hinge(Hinge{ h.bounds, h.isVertical, !h.isFlat, h.isSeparating, h.isOccluding });
    }
    void WithHinge(const Hinge& h, kiln::Function<void()> content, rt::Key key) {
        FoldingFeature f;
        f.bounds = h.bounds;
        f.orientation = h.isVertical ? FoldingFeature::Orientation::Vertical : FoldingFeature::Orientation::Horizontal;
        f.state = h.isHalfOpen ? FoldingFeature::State::HalfOpened : FoldingFeature::State::Flat;
        f.occlusionType = h.isOccluding ? FoldingFeature::OcclusionType::Full : FoldingFeature::OcclusionType::None;
        f.isSeparating = h.isSeparating;
        Here().Provide(LocalFoldingFeatures, std::vector<FoldingFeature>{ f }, std::move(content), key);
    }

    // --- A navigation bar or rail -----------------------------------------------------------------

    SuiteType CurrentSuiteType() { return TypeOf(NavigationSuiteScaffoldDefaults::navigationSuiteType(CurrentWindowAdaptiveInfo())); }
    std::shared_ptr<SuiteState> RememberSuiteState(bool shown, rt::Key key) {
        const auto state = RememberNavigationSuiteScaffoldState(shown ? NavigationSuiteScaffoldValue::Visible : NavigationSuiteScaffoldValue::Hidden, key);
        return Here().Remember<std::shared_ptr<SuiteState>>([&] { return std::make_shared<SuiteState>(state); }, {}, key);
    }
    void SuiteScaffold(const Modifier& modifier, const SuiteOptions& options, std::shared_ptr<SuiteState> state, kiln::Function<void()> items,
                       kiln::Function<void()> action, kiln::Function<void()> content, rt::Key key) {
        Here().Child([=] {
            NavigationSuiteScaffoldOptions o;
            o.navigationSuiteType = TypeOf(options.type);
            if (options.suiteColor.Specified() || options.suiteContentColor.Specified()) {
                NavigationSuiteColors c = NavigationSuiteDefaults::colors();
                for (ui::Color* to : { &c.shortNavigationBarContainerColor, &c.wideNavigationRailColors.containerColor, &c.wideNavigationRailColors.modalContainerColor,
                                       &c.navigationBarContainerColor, &c.navigationRailContainerColor, &c.navigationDrawerContainerColor })
                    Paint(*to, options.suiteColor);
                for (ui::Color* to : { &c.shortNavigationBarContentColor, &c.wideNavigationRailColors.contentColor, &c.wideNavigationRailColors.modalContentColor,
                                       &c.navigationBarContentColor, &c.navigationRailContentColor, &c.navigationDrawerContentColor })
                    Paint(*to, options.suiteContentColor);
                o.navigationSuiteColors = c;
            }
            o.containerColor = Given(options.containerColor);
            o.contentColor = Given(options.contentColor);
            o.navigationItemVerticalArrangement = options.itemArrangement;
            o.primaryActionContent = action;
            o.primaryActionContentHorizontalAlignment = options.actionAlignment;
            if (state) o.state = state->m_S;
            NavigationSuiteScaffold([items, type = options.type] { if (items) Here().Provide(LocalSuiteType, type, items); }, modifier, o,
                                    [content] { if (content) content(); });
        }, key);
    }
    void SuiteItem(bool selected, const Modifier& modifier, const SuiteItemOptions& options, kiln::Function<void()> onClick, kiln::Function<void()> icon,
                   kiln::Function<void()> label, kiln::Function<void()> badge, rt::Key key) {
        Here().Child([=] {
            const SuiteType type = options.type == SuiteType::Auto ? Here().Read(LocalSuiteType) : options.type;
            NavigationSuiteItemOptions o;
            o.navigationSuiteType = TypeOf(type == SuiteType::Auto ? CurrentSuiteType() : type);
            o.enabled = options.enabled.value_or(true);
            o.badge = badge;
            o.interactionSource = options.interactionSource;
            const auto given = { options.selectedIconColor, options.selectedTextColor, options.indicatorColor, options.unselectedIconColor,
                                 options.unselectedTextColor, options.disabledIconColor, options.disabledTextColor };
            if (std::any_of(given.begin(), given.end(), [](ui::Color c) { return c.Specified(); })) {
                const NavigationBarItemColors c = NavigationSuiteDefaults::itemColors().navigationBarItemColors;
                NavigationItemColors to{ c.selectedIconColor, c.selectedTextColor, c.selectedTextColor, c.selectedIndicatorColor, c.unselectedIconColor,
                                         c.unselectedTextColor, c.disabledIconColor, c.disabledTextColor };
                Paint(to.selectedIconColor, options.selectedIconColor);
                Paint(to.selectedTextColorTopIconPosition, options.selectedTextColor);
                Paint(to.selectedTextColorStartIconPosition, options.selectedTextColor);
                Paint(to.selectedIndicatorColor, options.indicatorColor);
                Paint(to.unselectedIconColor, options.unselectedIconColor);
                Paint(to.unselectedTextColor, options.unselectedTextColor);
                Paint(to.disabledIconColor, options.disabledIconColor);
                Paint(to.disabledTextColor, options.disabledTextColor);
                o.colors = to;
            }
            NavigationSuiteItem(selected, [onClick] { if (onClick) onClick(); }, [icon] { if (icon) icon(); }, label, modifier, o);
        }, key);
    }

    // --- Panes ------------------------------------------------------------------------------------

    void Panes::Go(Pane pane, std::optional<std::string> content) { m_Job = rt::Launch(rt::Dispatcher::Main(), m_Nav->NavigateTo(RoleOf(pane), std::move(content))); }
    bool Panes::CanGoBack(BackUntil until) const { return m_Nav->CanNavigateBack(BackOf(until)); }
    bool Panes::GoBack(BackUntil until) {
        const bool can = CanGoBack(until);
        // With nothing to go back to it still leaves the current destination (navigateBack).
        m_Job = rt::Launch(rt::Dispatcher::Main(), Back(m_Nav, BackOf(until)));
        return can;
    }
    void Panes::SeekBack(float part, BackUntil until) {
        if (CanGoBack(until)) m_Job = rt::Launch(rt::Dispatcher::Main(), m_Nav->SeekBack(BackOf(until), std::clamp(part, 0.0f, 1.0f)));
    }
    Pane Panes::Current() const {
        const auto d = m_Nav->CurrentDestination();
        return d ? plain::PaneOf(d->pane) : m_List ? Pane::Side : Pane::Main;
    }
    std::optional<std::string> Panes::Content(Pane pane) const {
        (void)m_Nav->CurrentDestination();   // read: content runs again when it changes
        const auto& h = m_Nav->History();
        const auto it = std::find_if(h.rbegin(), h.rend(), [&](const auto& d) { return d.pane == RoleOf(pane); });
        return it == h.rend() ? std::nullopt : it->contentKey;
    }
    PaneState Panes::State(Pane pane) const { return StateOf(m_Nav->ScaffoldValue()[RoleOf(pane)]); }
    PaneState Panes::StateBefore(Pane pane, BackUntil until) const { return StateOf(m_Nav->PeekPreviousScaffoldValue(BackOf(until))[RoleOf(pane)]); }
    void Panes::MoveToAnchor(int index) {
        if (index >= 0 && index < int(m_Anchors.size())) m_Split->LaunchAnimateTo(m_Anchors[std::size_t(index)]);
    }
    int Panes::CurrentAnchor() const {
        const auto a = m_Split->CurrentAnchor();
        const auto it = a ? std::find(m_Anchors.begin(), m_Anchors.end(), *a) : m_Anchors.end();
        return it == m_Anchors.end() ? -1 : int(it - m_Anchors.begin());
    }
    Panes& RememberListPanes(const PanesOptions& options, rt::Key key) { return RememberPanes(options, true, key); }
    Panes& RememberSupportingPanes(const PanesOptions& options, rt::Key key) { return RememberPanes(options, false, key); }

    void PanesLayout(Panes& panes, const Modifier& modifier, const PanesLookOptions& options, kiln::Function<void()> main, kiln::Function<void()> side,
                     kiln::Function<void()> extra, kiln::Function<void()> handle, rt::Key key) {
        Here().Child([=, p = &panes] {
            ThreePaneScaffoldPredictiveBackHandler(*p->m_Nav, BackOf(options.backUntil));
            ThreePaneScaffoldOptions o;
            o.tertiaryPane = PaneOf(extra, options.extraLook);
            o.paneExpansionState = p->m_Split;
            o.paneExpansionDragHandle = HandleOf(options.dragHandle, handle);
            ThreePaneScaffold(foundation::FillMax(modifier, foundation::Axis::Both), p->m_Nav->ScaffoldDirective(), p->m_Nav->ScaffoldState(), OrderOf(options.order, p->m_List),
                              PaneOf([side] { if (side) side(); }, options.sideLook), PaneOf([main] { if (main) main(); }, options.mainLook), o);
        }, key);
    }

    // --- Screens over a back stack ----------------------------------------------------------------

    bool BackStack::Pop() {
        if (m_S->ToList().size() < 2) return false;
        m_S->RemoveLast();
        return true;
    }
    bool BackStack::PopTo(const std::string& key) {
        const auto i = m_S->LastIndexOf(key);
        if (i < 0) return false;
        m_S->Set(m_S->SubList(0, std::size_t(i) + 1));
        return true;
    }
    void BackStack::ReplaceTop(const std::string& key) {
        std::vector<Text> keys = m_S->ToList();
        keys.back() = key;
        m_S->Set(std::move(keys));
    }
    void BackStack::Set(const std::vector<std::string>& keys) { if (!keys.empty()) m_S->Set(keys); }
    std::string BackStack::Top() const { return m_S->ToList().back(); }
    BackStack& RememberBackStack(const std::vector<std::string>& start, rt::Key key) {
        auto& stack = *Here().Remember<std::shared_ptr<BackStack>>([] { return std::make_shared<BackStack>(); }, {}, key);
        stack.m_S = &n3::RememberNavBackStack<Text>(rt::AutoSaver<Text>(), start.empty() ? std::vector<Text>{ Text() } : start, key);
        return stack;
    }
    void OnResult(BackStack& stack, const std::string& name, kiln::Function<void(const std::string&)> result, rt::Key key) {
        n3::ResultEffect<Text>(name, std::move(result), stack.m_Results, key);
    }

    namespace {
        using ListScenes = m3n::ListDetailSceneStrategy<Text>;
        using SupportingScenes = m3n::SupportingPaneSceneStrategy<Text>;
        n3::SceneTransitionSpec SpecOf(EnterTransition enter, ExitTransition exit) {
            return [=](foundation::AnimatedContentTransitionScope&) { return foundation::TogetherWith(enter, exit); };
        }
        void Add(n3::NavMetadata& to, const n3::NavMetadata& more) { to = kiln::navigation3::operator+(std::move(to), more); }

        // The last screens in an arrangement of the app's.
        class TogetherScene final : public n3::Scene<Text> {
        public:
            TogetherScene(n3::NavEntries<Text> entries, n3::NavEntries<Text> previous, kiln::Function<void(Together&)> arrange)
                : m_Entries(std::move(entries)), m_Previous(std::move(previous)), m_Arrange(std::move(arrange)) {}
            std::string Key() const override { return "together:" + m_Entries.front().ContentKey(); }
            const n3::NavEntries<Text>& Entries() const override { return m_Entries; }
            const n3::NavEntries<Text>& PreviousEntries() const override { return m_Previous; }
            void Content() const override {
                // Kept while the arrangement shows: parts of it may run again on their own.
                auto& together = Here().Remember<std::shared_ptr<Together>>([&] { return std::make_shared<Together>(m_Entries); }, rt::Keys(static_cast<const void*>(this)));
                m_Arrange(*together);
            }
            bool Equals(const n3::Scene<Text>& other) const override {
                const auto& o = static_cast<const TogetherScene&>(other);
                return m_Entries == o.m_Entries && m_Previous == o.m_Previous;
            }
        private:
            n3::NavEntries<Text> m_Entries, m_Previous;
            kiln::Function<void(Together&)> m_Arrange;
        };
    }

    void Screen::Dialog(const foundation::DialogProperties& properties) { Add(m_Data, n3::DialogSceneStrategy<Text>::Dialog(properties)); }
    void Screen::ListPane(const std::string& group, kiln::Function<void()> placeholder) {
        Add(m_Data, ListScenes::ListPane(group, placeholder ? m3n::DetailPlaceholder([p = std::move(placeholder)](const ThreePaneScaffoldScope&) { p(); }) : m3n::DetailPlaceholder()));
    }
    void Screen::DetailPane(const std::string& group) { Add(m_Data, ListScenes::DetailPane(group)); }
    void Screen::MainPane(const std::string& group) { Add(m_Data, SupportingScenes::MainPane(group)); }
    void Screen::SupportingPane(const std::string& group) { Add(m_Data, SupportingScenes::SupportingPane(group)); }
    void Screen::ExtraPane(const std::string& group) {
        Add(m_Data, ListScenes::ExtraPane(group));
        Add(m_Data, SupportingScenes::ExtraPane(group));
    }
    void Screen::PaneSize(std::optional<float> width, std::optional<float> height) { Add(m_Data, ListScenes::PreferredPaneSize(InDp(width), InDp(height))); }
    void Screen::PanePart(std::optional<float> width, std::optional<float> height) { Add(m_Data, ListScenes::PreferredPaneSize(width.value_or(NAN), height.value_or(NAN))); }
    void Screen::PaneTransition(const EnterTransition& enter, const ExitTransition& exit) { Add(m_Data, ListScenes::PaneAnimation(enter, exit)); }
    void Screen::Transition(const EnterTransition& enter, const ExitTransition& exit) { Add(m_Data, n3::NavDisplayKeys::TransitionSpec(SpecOf(enter, exit))); }
    void Screen::PopTransition(const EnterTransition& enter, const ExitTransition& exit) { Add(m_Data, n3::NavDisplayKeys::PopTransitionSpec(SpecOf(enter, exit))); }
    void Screen::GestureTransition(const EnterTransition& enter, const ExitTransition& exit) {
        Add(m_Data, n3::NavDisplayKeys::PredictivePopTransitionSpecOf(
                        [=](foundation::AnimatedContentTransitionScope&, ui::SwipeEdge) { return std::optional(foundation::TogetherWith(enter, exit)); }));
    }

    void Display(BackStack& stack, kiln::Function<void(Screen&)> screen, const Modifier& modifier, const DisplayOptions& options, rt::Key key) {
        Here().Child([=, s = &stack] {
            auto& c = Here();
            const kiln::Function<void()> back = options.onBack ? options.onBack : kiln::Function<void()>([s] { s->Pop(); });
            n3::NavDisplayOptions<Text> o;
            o.contentAlignment = options.alignment;
            o.sizeTransform = options.sizeTransform;
            o.onBack = back;

            // The app's latest functions, for the decorator made once.
            auto& latest = c.Remember<std::shared_ptr<DisplayOptions>>([] { return std::make_shared<DisplayOptions>(); });
            *latest = options;
            auto& decorator = c.Remember<std::shared_ptr<n3::NavEntryDecorator<Text>>>([&] {
                return std::make_shared<n3::NavEntryDecorator<Text>>([l = latest](const std::string& id) { if (l->onRemoved) l->onRemoved(id); },
                                                                    [l = latest](const n3::NavEntry<Text>& e) {
                    if (!l->around) return e.Content();
                    const auto inner = std::make_shared<Inner>(e);
                    // Kept while it shows, as the content inside it may run again on its own.
                    auto& kept = Here().Remember<std::shared_ptr<std::shared_ptr<Inner>>>([] { return std::make_shared<std::shared_ptr<Inner>>(); });
                    *kept = inner;
                    l->around(*inner);
                });
            });
            o.entryDecorators = std::vector<n3::NavEntryDecorator<Text>>{ n3::RememberSaveableStateHolderNavEntryDecorator<Text>(), *decorator };

            // Dialogs first, then the app's own arrangement, panes, and one screen alone.
            o.sceneStrategies = { std::make_shared<n3::DialogSceneStrategy<Text>>() };
            if (options.together && options.arrange)
                o.sceneStrategies.push_back(n3::MakeSceneStrategy<Text>([l = latest](const n3::SceneStrategyScope<Text>&, const n3::NavEntries<Text>& all) -> n3::ScenePtr<Text> {
                    const int n = std::min(l->together(int(all.size()), all.back().Key()), int(all.size()));
                    if (n < 2) return nullptr;
                    const auto first = all.end() - n;
                    return std::make_shared<TogetherScene>(n3::NavEntries<Text>(first, all.end()), n3::NavEntries<Text>(all.begin(), first), l->arrange);
                }));
            if (options.listPanes || options.supportingPanes) {
                const PanesOptions panes = options.panes.value_or(PanesOptions{});
                const PaneScaffoldDirective d = DirectiveOf(panes);
                m3n::ThreePaneSceneStrategyOptions so;
                so.shouldHandleSinglePaneLayout = options.panesWhenSingle;
                so.paneExpansionDragHandle = HandleOf(options.dragHandle, {});
                if (!panes.anchors.empty()) {
                    PaneExpansionStateOptions split;
                    split.anchoringAnimationSpec = panes.anchorSpec;
                    split.flingBehavior = panes.fling;
                    split.consumeDragDelta = panes.takeDrag;
                    split.anchors = AnchorsOf(panes.anchors);
                    split.initialAnchoredIndex = panes.startAnchor >= 0 && panes.startAnchor < int(split.anchors.size()) ? panes.startAnchor : -1;
                    so.paneExpansionState = &RememberPaneExpansionState(PaneExpansionStateKey{}, split);
                }
                auto& scrims = *c.Remember<std::shared_ptr<std::array<ScrimContent, 3>>>([] { return std::make_shared<std::array<ScrimContent, 3>>(); });
                const auto strategies = [&](bool list) { return StrategiesOf(panes, list, d, scrims, [back] { back(); }); };
                if (options.listPanes)
                    o.sceneStrategies.push_back(m3n::RememberListDetailSceneStrategy<Text>(BackNavigationBehavior::PopUntilScaffoldValueChange, d, strategies(true), so, rt::Key("list")));
                if (options.supportingPanes)
                    o.sceneStrategies.push_back(m3n::RememberSupportingPaneSceneStrategy<Text>(BackNavigationBehavior::PopUntilCurrentDestinationChange, d, strategies(false), so,
                                                                                              rt::Key("supporting")));
            }
            o.sceneStrategies.push_back(std::make_shared<n3::SinglePaneSceneStrategy<Text>>());

            const auto usual = n3::detail::shared_axis::ForwardTransform(), usualBack = n3::detail::shared_axis::BackwardTransform();
            const EnterTransition enter = options.enter.value_or(usual.enter);
            const ExitTransition exit = options.exit.value_or(usual.exit);
            if (options.enter || options.exit) o.transitionSpec = SpecOf(enter, exit);
            // Going back is the way in again, once that was chosen.
            if (options.enter || options.exit || options.popEnter || options.popExit)
                o.popTransitionSpec = SpecOf(options.popEnter.value_or(options.enter ? enter : usualBack.enter), options.popExit.value_or(options.exit ? exit : usualBack.exit));
            if (options.gestureEnter || options.gestureExit)
                o.predictivePopTransitionSpec = [e = options.gestureEnter.value_or(enter), x = options.gestureExit.value_or(exit)](
                                                    foundation::AnimatedContentTransitionScope&, ui::SwipeEdge) { return foundation::TogetherWith(e, x); };

            const kiln::Function<n3::NavEntry<Text>(const Text&)> entry = [screen](const Text& k) {
                Screen made(k);
                screen(made);
                return n3::NavEntry<Text>(k, made.m_Id.value_or(k), std::move(made.m_Data), [content = std::move(made.m_Content)](const Text&) { if (content) content(); });
            };
            if (!options.sharedScreens) return n3::NavDisplay<Text>(*s->m_S, entry, modifier, o);
            foundation::SharedTransitionLayout(modifier, [s, entry, o](foundation::SharedTransitionScope& shared) {
                n3::NavDisplayOptions<Text> with = o;
                with.sharedTransitionScope = &shared;
                n3::NavDisplay<Text>(*s->m_S, entry, {}, with);
            });
        }, key);
    }

    // --- Links ------------------------------------------------------------------------------------

    std::optional<std::string> Link::Argument(const std::string& name) const {
        const auto it = m_Arguments.find(name);
        return it == m_Arguments.end() || it->second.empty() ? std::nullopt : std::optional(it->second.front());
    }
    std::vector<std::string> Link::Arguments(const std::string& name) const {
        const auto it = m_Arguments.find(name);
        return it == m_Arguments.end() ? std::vector<std::string>{} : it->second;
    }
    std::shared_ptr<Link> MatchLink(const std::string& uri, const std::vector<std::string>& patterns) {
        const n3::DeepLinkRequest request(uri);
        std::optional<n3::DeepLinkMatch<int>> best;
        for (int i = 0; i < int(patterns.size()); ++i) {
            auto m = n3::UriDeepLinkMatcher<int>(patterns[std::size_t(i)], [i](const n3::DeepLinkArguments&) { return std::optional(i); }).Match(request);
            if (m && (!best || *best < *m)) best = std::move(m);
        }
        return best ? std::make_shared<Link>(best->key, std::move(best->arguments)) : std::make_shared<Link>(-1, n3::DeepLinkArguments{});
    }

}
