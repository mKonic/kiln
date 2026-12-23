#pragma once

// Navigation as values and callbacks, for languages other than C++ (kiln_nav.h, kpp::nav,
// kiln::nav): the same controller, graph and host as NavController.h and NavHost.h, with an
// entry's arguments read by name and transitions given as values. C++ apps use those headers.

#include "kiln/LongLived.h"
#include "kiln/navigation/NavHost.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::navigation::plain {

    using foundation::EnterTransition;
    using foundation::ExitTransition;
    using ui::Modifier;

    // A destination on the back stack: what a screen reads its arguments from. Valid while the
    // screen shows.
    class Entry : public LongLived {
    public:
        explicit Entry(NavBackStackEntry& entry) : m_Entry(entry) {}
        Entry(const Entry&) = delete;
        // The destination's route, with its {placeholders}.
        std::string Route() const;
        bool Has(const std::string& name) const;
        // An argument; `fallback` when it is missing or null.
        std::string GetText(const std::string& name, const std::string& fallback = "") const;
        std::int64_t GetLong(const std::string& name, std::int64_t fallback = 0) const;
        float GetFloat(const std::string& name, float fallback = 0) const;
        bool GetBool(const std::string& name, bool fallback = false) const;
        // What a later screen left with Controller::SetResult; content that reads it runs again
        // when it changes. Saved with the back stack.
        std::optional<std::string> Result(const std::string& name) const;
        void ClearResult(const std::string& name);
    private:
        NavBackStackEntry& m_Entry;
    };

    // Which way the screens go.
    struct Change {
        std::string from, to;       // the destinations' routes
        ui::SwipeEdge edge = ui::SwipeEdge::None;   // the back gesture's
    };
    // A transition chosen for each change; none: the host's.
    using ChooseEnter = kiln::Function<std::optional<EnterTransition>(const Change&)>;
    using ChooseExit = kiln::Function<std::optional<ExitTransition>(const Change&)>;

    // Where links from outside lead to a destination: all that is given has to match.
    struct DeepLink {
        std::optional<std::string> uri;            // a pattern: "https://example.com/note/{id}"
        std::optional<std::string> action;         // Intent.ACTION_*
        std::optional<std::string> mimeType;       // "image/*"
    };

    struct NavigateOptions {
        bool launchSingleTop = false;            // not again when it is already on top
        bool restoreState = false;               // what popUpToSaveState saved for it
        std::optional<std::string> popUpTo;      // leaves the screens above this route first
        bool popUpToInclusive = false;           // and that one
        bool popUpToSaveState = false;
    };

    // An argument in a route's {placeholders}, unless it is a required text.
    struct Argument {
        std::string name;
        NavType type = NavType::String;
        bool nullable = false;
        std::optional<std::string> defaultValue;   // written as in a route: "3", "true"
    };

    struct DestinationOptions {
        std::vector<Argument> arguments;
        std::vector<std::string> deepLinks;        // URI patterns: "https://example.com/note/{id}"
        std::vector<DeepLink> links;               // the same by more than a URI
        // How it comes and goes, instead of the host's; the pop ones default to the others.
        std::optional<EnterTransition> enter, popEnter;
        std::optional<ExitTransition> exit, popExit;
        // The same by where from and where to, and while the back gesture is on its way.
        ChooseEnter chooseEnter, choosePopEnter, gestureEnter;
        ChooseExit chooseExit, choosePopExit, gestureExit;
        std::optional<foundation::SizeTransform> sizeTransform;    // how the space goes from one size to the other
    };

    // The destinations of a host, or of a graph inside it.
    class Graph {
    public:
        explicit Graph(NavGraphBuilder& builder) : m_Builder(builder) {}
        Graph(const Graph&) = delete;
        // A screen.
        void Composable(const std::string& route, kiln::Function<void(const Entry&)> content, const DestinationOptions& options = {});
        // A screen in a dialog over the one before.
        void Dialog(const std::string& route, kiln::Function<void(const Entry&)> content, const DestinationOptions& options = {},
                    foundation::DialogProperties properties = {});
        // Destinations that are one: navigating to `route` shows `startDestination`.
        void Navigation(const std::string& route, const std::string& startDestination, kiln::Function<void(Graph&)> destinations,
                        const DestinationOptions& options = {});
    private:
        NavGraphBuilder& m_Builder;
    };

    class Controller {
    public:
        explicit Controller(NavHostController& c) : m_C(c) {}
        Controller(const Controller&) = delete;
        void Navigate(const std::string& route, const NavigateOptions& options = {});
        // Back to the screen before; false when there is none.
        bool PopBackStack();
        // Back to `route`, and past it when inclusive.
        bool PopBackStackTo(const std::string& route, bool inclusive = false, bool saveState = false);
        bool NavigateUp();
        // Forgets what popUpToSaveState saved for `route`.
        bool ClearBackStack(const std::string& route);
        // Goes where a URI's deep link leads; false when none matches.
        bool HandleDeepLink(const std::string& uri);
        // The same for a link by action and MIME type too: what an app was opened with.
        bool HandleLink(const DeepLink& link);
        // The routes shown and before it; content that reads them runs again when they change.
        std::optional<std::string> CurrentRoute() const;
        std::optional<std::string> PreviousRoute() const;
        // Whether `route` is on the back stack's top, or a graph around it: for a navigation
        // bar's selected tab.
        bool IsIn(const std::string& route) const;
        int BackStackSize() const;
        // Leaves a value for the screen before this one (Entry::Result).
        void SetResult(const std::string& name, const std::string& value);
        NavHostController& Get() const { return m_C; }
    private:
        NavHostController& m_C;
    };

    // Kept across recreation, with its back stack.
    Controller& RememberController(rt::Key key = {});

    struct HostOptions {
        std::optional<std::string> route;          // the graph's own
        ui::Alignment contentAlignment = ui::Alignment::TopStart();
        std::optional<EnterTransition> enter, popEnter;   // unset: a cross fade; pop: the others
        std::optional<ExitTransition> exit, popExit;
        ChooseEnter chooseEnter, choosePopEnter, gestureEnter;
        ChooseExit chooseExit, choosePopExit, gestureExit;
        std::optional<foundation::SizeTransform> sizeTransform;
    };
    // Shows the current screen; the back gesture goes to the one before.
    void Host(Controller& controller, const std::string& startDestination, kiln::Function<void(Graph&)> destinations, const Modifier& modifier = {},
              const HostOptions& options = {}, rt::Key key = {});

}
