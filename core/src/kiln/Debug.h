#pragma once

namespace kiln {
    class App;
}

// Where the debug connection (the kiln_connect library, linked into debug apps only) learns of
// the app it serves.
namespace kiln::debug {
    struct AppHooks {
        void (*created)(App& app);
        void (*destroyed)(App& app);
    };
    const AppHooks* Hooks();        // null in a release build
    void SetHooks(const AppHooks* hooks);
}
