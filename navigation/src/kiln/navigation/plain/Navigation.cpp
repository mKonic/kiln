#include "kiln/navigation/plain/Navigation.h"

#include "kiln/runtime/Composition.h"

namespace kiln::navigation::plain {

    namespace {
        const NavValue* Find(const NavBackStackEntry& e, const std::string& name) {
            const auto& args = e.Arguments();
            if (!args) return nullptr;
            const auto it = args->find(name);
            return it == args->end() || std::holds_alternative<std::monostate>(it->second) ? nullptr : &it->second;
        }
        // Any of the argument types as T, else `fallback`.
        template<typename T>
        T Number(const NavBackStackEntry& e, const std::string& name, T fallback) {
            const NavValue* v = Find(e, name);
            if (!v) return fallback;
            return std::visit([&](const auto& x) -> T {
                if constexpr (std::is_arithmetic_v<std::remove_cvref_t<decltype(x)>>) return T(x);
                else return fallback;
            }, *v);
        }
        std::vector<NamedNavArgument> Arguments(const std::vector<Argument>& from) {
            std::vector<NamedNavArgument> out;
            for (const Argument& a : from) {
                NavArgument to{ a.type, a.nullable, std::nullopt };
                if (a.defaultValue) to.defaultValue = ParseNavValue(a.type, *a.defaultValue);
                else if (a.nullable) to.defaultValue = NavValue{};
                out.push_back({ a.name, std::move(to) });
            }
            return out;
        }
        std::vector<NavDeepLink> DeepLinks(const std::vector<std::string>& patterns) {
            std::vector<NavDeepLink> out;
            for (const auto& p : patterns) out.push_back(NavDeepLink(p));
            return out;
        }
        NavEnter Enter(const std::optional<EnterTransition>& t) {
            return t ? NavEnter([t = *t](NavTransitionScope&) { return std::optional(t); }) : NavEnter();
        }
        NavExit Exit(const std::optional<ExitTransition>& t) {
            return t ? NavExit([t = *t](NavTransitionScope&) { return std::optional(t); }) : NavExit();
        }
        std::string RouteText(const EntryPtr& e) { return e && e->Destination() ? e->Destination()->Route().value_or("") : ""; }
        Change ChangeOf(const NavTransitionScope& s, ui::SwipeEdge edge = ui::SwipeEdge::None) { return { RouteText(s.initialState), RouteText(s.targetState), edge }; }
        // Out: NavEnter or NavExit, and the gesture's ones.
        template<typename Out, typename Choose> Out Chosen(const Choose& f) {
            return f ? Out([f](NavTransitionScope& s) { return f(ChangeOf(s)); }) : Out();
        }
        template<typename Out, typename Choose> Out ByGesture(const Choose& f) {
            return f ? Out([f](NavTransitionScope& s, ui::SwipeEdge edge) { return f(ChangeOf(s, edge)); }) : Out();
        }
        NavSizeTransform Size(const std::optional<foundation::SizeTransform>& t) {
            return t ? NavSizeTransform([t = *t](NavTransitionScope&) { return std::optional(t); }) : NavSizeTransform();
        }
        std::vector<NavDeepLink> Links(const DestinationOptions& o) {
            auto out = DeepLinks(o.deepLinks);
            for (const DeepLink& l : o.links) out.push_back(NavDeepLink(l.uri, l.action, l.mimeType));
            return out;
        }
        ComposableOptions Options(const DestinationOptions& o) {
            ComposableOptions out{ .arguments = Arguments(o.arguments), .deepLinks = Links(o), .transitions = {} };
            out.transitions.enterTransition = Enter(o.enter);
            out.transitions.exitTransition = Exit(o.exit);
            out.transitions.popEnterTransition = Enter(o.popEnter ? o.popEnter : o.enter);
            out.transitions.popExitTransition = Exit(o.popExit ? o.popExit : o.exit);
            if (o.chooseEnter) out.transitions.enterTransition = Chosen<NavEnter>(o.chooseEnter);
            if (o.chooseExit) out.transitions.exitTransition = Chosen<NavExit>(o.chooseExit);
            if (o.choosePopEnter || (o.chooseEnter && !o.popEnter)) out.transitions.popEnterTransition = Chosen<NavEnter>(o.choosePopEnter ? o.choosePopEnter : o.chooseEnter);
            if (o.choosePopExit || (o.chooseExit && !o.popExit)) out.transitions.popExitTransition = Chosen<NavExit>(o.choosePopExit ? o.choosePopExit : o.chooseExit);
            out.transitions.predictivePopEnterTransition = ByGesture<NavPredictiveEnter>(o.gestureEnter);
            out.transitions.predictivePopExitTransition = ByGesture<NavPredictiveExit>(o.gestureExit);
            out.transitions.sizeTransform = Size(o.sizeTransform);
            return out;
        }
        // The screen's content with its Entry, which lives as long as the screen: content inside
        // it may run again on its own.
        kiln::Function<void(const NavBackStackEntry&)> Content(kiln::Function<void(const Entry&)> content) {
            return [content = std::move(content)](const NavBackStackEntry& e) {
                auto& entry = rt::Composition::Current()->Remember<std::shared_ptr<Entry>>(
                    [&] { return std::make_shared<Entry>(const_cast<NavBackStackEntry&>(e)); }, rt::Keys(reinterpret_cast<std::uintptr_t>(&e)));
                content(*entry);
            };
        }
        std::optional<std::string> RouteOf(const EntryPtr& e) {
            if (!e || !e->Destination()) return std::nullopt;
            return e->Destination()->Route();
        }
    }

    std::string Entry::Route() const { return m_Entry.Destination()->Route().value_or(std::string()); }
    bool Entry::Has(const std::string& name) const { return Find(m_Entry, name) != nullptr; }
    std::string Entry::GetText(const std::string& name, const std::string& fallback) const {
        const NavValue* v = Find(m_Entry, name);
        const auto* s = v ? std::get_if<std::string>(v) : nullptr;
        return s ? *s : fallback;
    }
    std::int64_t Entry::GetLong(const std::string& name, std::int64_t fallback) const { return Number(m_Entry, name, fallback); }
    float Entry::GetFloat(const std::string& name, float fallback) const { return Number(m_Entry, name, fallback); }
    bool Entry::GetBool(const std::string& name, bool fallback) const { return Number(m_Entry, name, fallback); }
    std::optional<std::string> Entry::Result(const std::string& name) const {
        const auto& v = m_Entry.SavedStateHandle()->GetStateFlow(name, {}).Get();
        const auto* s = std::get_if<std::string>(&v.v);
        return s ? std::optional(*s) : std::nullopt;
    }
    void Entry::ClearResult(const std::string& name) { m_Entry.SavedStateHandle()->Set(name, {}); }

    void Graph::Composable(const std::string& route, kiln::Function<void(const Entry&)> content, const DestinationOptions& options) {
        m_Builder.Composable(route, Content(std::move(content)), Options(options));
    }
    void Graph::Dialog(const std::string& route, kiln::Function<void(const Entry&)> content, const DestinationOptions& options,
                       foundation::DialogProperties properties) {
        m_Builder.Dialog(route, Content(std::move(content)),
                         { .arguments = Arguments(options.arguments), .deepLinks = Links(options), .dialogProperties = properties });
    }
    void Graph::Navigation(const std::string& route, const std::string& startDestination, kiln::Function<void(Graph&)> destinations,
                           const DestinationOptions& options) {
        m_Builder.Navigation(startDestination, route, [&](NavGraphBuilder& b) { Graph g(b); destinations(g); }, Options(options));
    }

    void Controller::Navigate(const std::string& route, const NavigateOptions& options) {
        NavOptions o;
        o.launchSingleTop = options.launchSingleTop;
        o.restoreState = options.restoreState;
        o.popUpToRoute = options.popUpTo;
        o.popUpToInclusive = options.popUpToInclusive;
        o.popUpToSaveState = options.popUpToSaveState;
        m_C.Navigate(route, o);
    }
    bool Controller::PopBackStack() { return m_C.PopBackStack(); }
    bool Controller::PopBackStackTo(const std::string& route, bool inclusive, bool saveState) { return m_C.PopBackStack(route, inclusive, saveState); }
    bool Controller::NavigateUp() { return m_C.NavigateUp(); }
    bool Controller::ClearBackStack(const std::string& route) { return m_C.ClearBackStack(route); }
    bool Controller::HandleDeepLink(const std::string& uri) { return m_C.HandleDeepLink(NavDeepLinkRequest::FromUri(NavUri(uri))); }
    bool Controller::HandleLink(const DeepLink& link) {
        NavDeepLinkRequest r;
        if (link.uri) r.uri = NavUri(*link.uri);
        r.action = link.action;
        r.mimeType = link.mimeType;
        return m_C.HandleDeepLink(r);
    }
    std::optional<std::string> Controller::CurrentRoute() const { return RouteOf(m_C.CurrentBackStackEntryObserved()); }
    std::optional<std::string> Controller::PreviousRoute() const {
        m_C.CurrentBackStackEntryObserved();
        return RouteOf(m_C.PreviousBackStackEntry());
    }
    bool Controller::IsIn(const std::string& route) const {
        const EntryPtr e = m_C.CurrentBackStackEntryObserved();
        for (const NavDestination* d = e ? e->Destination() : nullptr; d; d = d->Parent())
            if (d->Route() == route) return true;
        return false;
    }
    int Controller::BackStackSize() const {
        int n = 0;
        for (const auto& e : m_C.CurrentBackStack())
            if (!dynamic_cast<const NavGraph*>(e->Destination())) ++n;
        return n;
    }
    void Controller::SetResult(const std::string& name, const std::string& value) {
        if (const auto e = m_C.PreviousBackStackEntry()) e->SavedStateHandle()->Set(name, value);
    }

    Controller& RememberController(rt::Key key) {
        NavHostController& c = RememberNavController(key);
        return *rt::Composition::Current()->Remember<std::shared_ptr<Controller>>([&] { return std::make_shared<Controller>(c); }, {}, key);
    }

    void Host(Controller& controller, const std::string& startDestination, kiln::Function<void(Graph&)> destinations, const Modifier& modifier,
              const HostOptions& options, rt::Key key) {
        NavHostOptions o;
        o.contentAlignment = options.contentAlignment;
        if (options.enter) o.enterTransition = Enter(options.enter);
        if (options.exit) o.exitTransition = Exit(options.exit);
        o.popEnterTransition = Enter(options.popEnter);
        o.popExitTransition = Exit(options.popExit);
        if (options.chooseEnter) o.enterTransition = Chosen<NavEnter>(options.chooseEnter);
        if (options.chooseExit) o.exitTransition = Chosen<NavExit>(options.chooseExit);
        if (options.choosePopEnter) o.popEnterTransition = Chosen<NavEnter>(options.choosePopEnter);
        if (options.choosePopExit) o.popExitTransition = Chosen<NavExit>(options.choosePopExit);
        if (options.gestureEnter) o.predictivePopEnterTransition = ByGesture<NavPredictiveEnter>(options.gestureEnter);
        if (options.gestureExit) o.predictivePopExitTransition = ByGesture<NavPredictiveExit>(options.gestureExit);
        o.sizeTransform = Size(options.sizeTransform);
        NavHost(controller.Get(), startDestination, [destinations = std::move(destinations)](NavGraphBuilder& b) { Graph g(b); destinations(g); },
                modifier, o, options.route, key);
    }

}
