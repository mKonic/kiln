#pragma once

#include <kiln/runtime/State.h>
#include <kiln/ui/Geometry.h>

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// What is known of the inspected app. The main thread's.
namespace devtools {

    // A scope or node of the app's composition.
    struct Part {
        int depth = 0;
        std::string id;
        bool own = false;       // called by the app's own code
        std::string name;       // what the code calls
        std::string place;      // file:line as people read it
        std::string path;
        int line = 0;
        std::uint32_t runs = 0;
        std::optional<kiln::ui::Rect> bounds;   // dp
        std::string text;
        int parent = -1;
    };
    using Tree = std::vector<Part>;

    struct Frame {
        std::uint64_t number = 0;
        double at = 0;   // ms
        std::array<float, 6> phases{};   // see kPhases
        float wait = 0;  // for the display, besides
        int runs = 0;    // how many scopes were composed
        float Total() const { float t = 0; for (const float p : phases) t += p; return t; }
    };
    inline constexpr std::array kPhases{ "Animations", "Composition", "Layout", "Drawing", "Submitting", "Prefetching" };

    struct LogLine {
        char level = 'I';
        std::string tag, message;
    };

    enum class View { Inspector, Performance, Logs };

    struct Model {
        kiln::rt::State<std::string> app{ "" };   // empty: not running
        kiln::rt::State<std::shared_ptr<const Tree>> tree{ std::make_shared<const Tree>() };
        kiln::rt::State<std::string> selected{ "" };
        kiln::rt::State<bool> picking{ false };
        std::deque<Frame> frames;                 // follows framesChanged
        kiln::rt::State<int> framesChanged{ 0 };
        std::deque<LogLine> log;                  // follows logChanged
        kiln::rt::State<int> logChanged{ 0 };
        std::uint64_t logDropped = 0;             // lines no longer in log

        void Select(const std::string& id);
        void Pick(bool on);
        void Open(const Part& part);
        void Show(View view);
    };
    Model& TheModel();

    void Listen();   // reads what the kiln program writes, on a thread of its own
}
