#pragma once

#include <string>
#include <string_view>

namespace kiln {
    class App;
}
namespace kiln::ui {
    struct DrawTarget;
    struct RawPointerEvent;
}

// What DevTools shows: the app's composition with its nodes' places, its frames' times and, on a
// desktop, its log. Answers are lines of fields with tabs between them.
namespace kiln::connect {
    // "w h density", then for each scope and node, parents first:
    // depth, id, key (hex; "=" before an explicit one), runs, x, y, w, h (empty: no node of its
    // own), type, the calls that lead to it from the scope around it (return addresses, innermost
    // first), text.
    std::string Tree(App& app);
    // For each path, a line with what call-site keys have for it: from C++, then from C and Rust.
    std::string Hashes(std::string_view paths);
    // Notes those calls from now on (not free: only while a tool looks).
    void Trace(bool on);
    // Outlines the scope or node with this id in the app; empty: none.
    void Select(App& app, std::string_view id);
    // The next touch chooses what it is on, instead of reaching the app.
    void Pick(bool on);
    std::string Picked();   // its id, once

    // Frames and log lines after number `since`, each line starting with its number.
    std::string Frames(std::string_view since);
    std::string Log(std::string_view since);
    void KeepLog();

    void FrameEnded(App& app);
    void DrawOver(App& app, const ui::DrawTarget& target);
    bool Pointer(App& app, const ui::RawPointerEvent& event);
}
