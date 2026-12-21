#pragma once

namespace kiln {
    class App;
}
namespace kiln::ui {
    struct DrawTarget;
    struct RawPointerEvent;
}

// Where the debug connection (the kiln_connect library, linked into debug apps only) learns of
// the app it serves.
namespace kiln::debug {
    struct AppHooks {
        void (*created)(App& app);
        void (*destroyed)(App& app);
        void (*frame)(App& app);                                     // a frame has ended
        void (*draw)(App& app, const ui::DrawTarget& target);        // over the main window's content
        bool (*pointer)(App& app, const ui::RawPointerEvent& event); // true: the app does not get it
    };
    const AppHooks* Hooks();        // null in a release build
    void SetHooks(const AppHooks* hooks);
}
