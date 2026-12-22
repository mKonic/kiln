#include <kiln/connect/Inspect.h>

#include <kiln/App.h>
#include <kiln/Log.h>
#include <kiln/runtime/Composition.h>
#include <kiln/ui/Draw.h>
#include <kiln/ui/LayoutNode.h>

#include <charconv>
#include <chrono>
#include <cstdio>
#include <deque>
#include <format>
#include <mutex>
#include <unordered_map>
#include <unwind.h>

namespace kiln::connect {

    namespace {
        // The main thread's.
        std::string g_Selected, g_Picked;
        bool g_Picking = false, g_Swallowing = false;
        std::uint64_t g_LastRuns = 0;

        std::unordered_map<const rt::Scope*, std::vector<std::uintptr_t>> g_Calls;

        void NoteCalls(const rt::Scope& scope, const void* outer) {
            struct Walk { std::vector<std::uintptr_t> calls; std::uintptr_t outer; } walk{ {}, reinterpret_cast<std::uintptr_t>(outer) };
            _Unwind_Backtrace([](_Unwind_Context* context, void* data) {
                auto& w = *static_cast<Walk*>(data);
                if (_Unwind_GetCFA(context) > w.outer || w.calls.size() == 64) return _URC_END_OF_STACK;
                w.calls.push_back(_Unwind_GetIP(context));
                return _URC_NO_REASON;
            }, &walk);
            g_Calls[&scope] = std::move(walk.calls);
        }

        std::mutex g_Mutex;   // guards the kept lines
        struct Lines {
            std::deque<std::string> lines;
            std::uint64_t first = 0;
            void Add(std::string line, std::size_t most) {
                lines.push_back(std::move(line));
                if (lines.size() > most) { lines.pop_front(); ++first; }
            }
            std::string After(std::string_view since) const {
                std::uint64_t from = 0;
                std::from_chars(since.data(), since.data() + since.size(), from);
                std::string out;
                for (std::uint64_t i = std::max(from, first); i < first + lines.size(); ++i)
                    out += std::format("{}\t{}\n", i + 1, lines[i - first]);
                return out;
            }
        };
        Lines g_Frames, g_Log;

        std::string Id(const rt::Scope* scope) { return std::format("{:x}", reinterpret_cast<std::uintptr_t>(scope)); }

        // One line, without the characters that separate fields.
        std::string Plain(std::string_view text, std::size_t most) {
            std::string out;
            for (const char c : text) out += c == '\t' || c == '\n' || c == '\r' ? ' ' : c;
            if (out.size() > most) {
                std::size_t end = most;
                while (end > 0 && (out[end] & 0xC0) == 0x80) --end;   // not inside a character
                out.resize(end);
                out += "…";
            }
            return out;
        }

        const ui::LayoutNode* Placed(const rt::Composition::Inspected& i) {
            const auto* node = dynamic_cast<const ui::LayoutNode*>(i.node);
            return node && node->IsPlaced() && node->GetOwner() ? node : nullptr;
        }

        void Texts(const ui::SemanticsNode& node, std::unordered_map<const ui::LayoutNode*, std::string>& out) {
            std::string text;
            const auto add = [&](const std::string& s) { if (!s.empty()) text += (text.empty() ? "" : " ") + s; };
            for (const auto& t : node.config.text) add(t);
            if (node.config.editableText) add(*node.config.editableText);
            for (const auto& t : node.config.contentDescription) add(t);
            if (!text.empty()) out[node.layout] = Plain(text, 80);
            for (const auto& c : node.children) Texts(c, out);
        }

        // Where the scope or node with this id is: its node, or all of what it contains.
        std::optional<ui::Rect> BoundsOf(const std::string& id, const ui::Owner& owner) {
            std::optional<ui::Rect> bounds;
            int depth = -1;
            bool done = false;
            rt::Composition::Inspect([&](const rt::Composition::Inspected& i) {
                if (done) return;
                if (depth < 0) {
                    if (Id(i.scope) != id) return;
                    depth = i.depth;
                } else if (i.depth <= depth) {
                    done = true;
                    return;
                }
                const auto* node = Placed(i);
                if (!node || node->GetOwner() != &owner) return;
                const ui::Rect r = node->BoundsInRoot();
                bounds = bounds ? ui::Rect{ std::min(bounds->left, r.left), std::min(bounds->top, r.top), std::max(bounds->right, r.right), std::max(bounds->bottom, r.bottom) } : r;
                if (i.depth == depth) done = true;
            });
            return bounds;
        }
    }

    void Trace(bool on) {
        rt::Composition::SetTracer(on ? NoteCalls : nullptr);
        if (!on) g_Calls.clear();
    }

    std::string Tree(App& app) {
        rt::Composition::RecomposeAll();
        if (app.Width() && app.Height()) app.GetOwner().MeasureAndLayout({ int(app.Width()), int(app.Height()) });
        decltype(g_Calls) calls;   // without those of scopes that are gone
        std::unordered_map<const ui::LayoutNode*, std::string> texts;
        std::string out = std::format("{}\t{}\t{}\n", app.Width(), app.Height(), app.Density());
        std::vector<ui::Owner*> owners;
        rt::Composition::Inspect([&](const rt::Composition::Inspected& i) {
            const auto* node = Placed(i);
            if (node && std::find(owners.begin(), owners.end(), node->GetOwner()) == owners.end()) {
                owners.push_back(node->GetOwner());
                Texts(node->GetOwner()->BuildSemanticsTree(false, false, true), texts);
            }
        });
        rt::Composition::Inspect([&](const rt::Composition::Inspected& i) {
            out += std::format("{}\t{}\t{}{:x}\t{}\t", i.depth, Id(i.scope), i.key.explicitKey ? "=" : "", i.key.value, i.scope->Runs());
            const auto* node = Placed(i);
            if (node) {
                const ui::Rect r = node->BoundsInRoot();
                out += std::format("{:.1f}\t{:.1f}\t{:.1f}\t{:.1f}\t", r.left, r.top, r.right - r.left, r.bottom - r.top);
            } else {
                out += "\t\t\t\t";
            }
            std::string from;
            if (auto noted = g_Calls.extract(i.scope)) {
                for (const auto address : noted.mapped()) from += std::format("{}{:x}", from.empty() ? "" : " ", address);
                calls.insert(std::move(noted));
            }
            const auto text = node ? texts.find(node) : texts.end();
            out += std::string(i.type) + "\t" + from + "\t" + (text != texts.end() ? text->second : std::string()) + "\n";
        });
        g_Calls = std::move(calls);
        return out;
    }

    std::string Hashes(std::string_view paths) {
        std::string out;
        while (!paths.empty()) {
            const std::string path(paths.substr(0, paths.find('\n')));
            paths.remove_prefix(std::min(path.size() + 1, paths.size()));
            out += std::format("{:x} {:x}\n", std::uint64_t(std::hash<std::string_view>{}(path)), kiln_key_hash_text(path.c_str()));
        }
        return out;
    }

    void Select(App& app, std::string_view id) {
        g_Selected = id;
        app.RequestFrame();
    }

    void Pick(bool on) {
        g_Picking = on;
        g_Picked.clear();
    }
    std::string Picked() { return std::exchange(g_Picked, {}); }

    bool Pointer(App& app, const ui::RawPointerEvent& event) {
        const bool down = !event.cancel && std::any_of(event.pointers.begin(), event.pointers.end(), [](const auto& p) { return p.down; });
        if (g_Swallowing) {
            g_Swallowing = down;
            return true;
        }
        if (!g_Picking || !down) return false;
        g_Picking = false;
        g_Swallowing = true;
        const ui::Offset at = event.pointers.front().position;
        // The smallest node there; of equal ones the innermost.
        float smallest = std::numeric_limits<float>::max();
        rt::Composition::Inspect([&](const rt::Composition::Inspected& i) {
            const auto* node = Placed(i);
            if (!node || node->GetOwner() != &app.GetOwner()) return;
            const ui::Rect r = node->BoundsInRoot();
            const float area = (r.right - r.left) * (r.bottom - r.top);
            if (at.x < r.left || at.x >= r.right || at.y < r.top || at.y >= r.bottom || area > smallest) return;
            smallest = area;
            g_Picked = Id(i.scope);
        });
        Select(app, g_Picked);
        return true;
    }

    void DrawOver(App& app, const ui::DrawTarget& target) {
        if (g_Selected.empty()) return;
        const auto bounds = BoundsOf(g_Selected, app.GetOwner());
        if (!bounds) return;
        app.GetOwner().DrawWith(target, [&](ui::DrawScope& s) {
            const float w = bounds->right - bounds->left, h = bounds->bottom - bounds->top, line = std::max(1.0f, 2 * app.Density());
            const ui::Color fill(0x401A73E8), edge(0xFF1A73E8);
            s.DrawRect(fill, { bounds->left, bounds->top }, { w, h });
            s.DrawRect(edge, { bounds->left, bounds->top }, { w, line });
            s.DrawRect(edge, { bounds->left, bounds->bottom - line }, { w, line });
            s.DrawRect(edge, { bounds->left, bounds->top }, { line, h });
            s.DrawRect(edge, { bounds->right - line, bounds->top }, { line, h });
        });
    }

    void FrameEnded(App& app) {
        const auto& p = app.LastFramePhases();
        const std::uint64_t runs = rt::Composition::TotalRuns();
        const double now = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
        std::string line = std::format("{:.1f}\t{:.3f}\t{:.3f}\t{:.3f}\t{:.3f}\t{:.3f}\t{:.3f}\t{:.3f}\t{}", now, p.animate, p.compose, p.layout, p.draw, app.LastSubmitMs() - p.wait, p.prefetch, p.wait, runs - g_LastRuns);
        g_LastRuns = runs;
        std::lock_guard lock(g_Mutex);
        g_Frames.Add(std::move(line), 600);
    }
    std::string Frames(std::string_view since) {
        std::lock_guard lock(g_Mutex);
        return g_Frames.After(since);
    }

    void KeepLog() {
        log::SetSink([](log::Level level, std::string_view tag, std::string_view message) {
            const char letter = "??VDIWE"[std::size_t(level)];
            std::lock_guard lock(g_Mutex);   // whole lines from concurrent threads
            std::fprintf(stderr, "%c/%.*s: %.*s\n", letter, int(tag.size()), tag.data(), int(message.size()), message.data());
            g_Log.Add(std::format("{}\t{}\t{}", letter, Plain(tag, 200), Plain(message, 4000)), 5000);
        });
    }
    std::string Log(std::string_view since) {
        std::lock_guard lock(g_Mutex);
        return g_Log.After(since);
    }

}
