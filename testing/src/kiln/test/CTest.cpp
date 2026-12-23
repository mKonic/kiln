// kiln_test.h: ComposeUiTest from C and Rust.
#include "kiln/capi/CApiSupport.h"
#include "kiln/net/Http.h"
#include "kiln/test/Check.h"
#include "kiln/test/ComposeUiTest.h"
#include "kiln/test/InputInjection.h"
#include "kiln/test/SilentPlayers.h"
#include "kiln/ui/AppDirectories.h"
#include "kiln/work/Work.h"

#include <kiln/kiln_test.h>

#include <algorithm>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace {
    using namespace kiln;
    using test::SemanticsMatcher;

    // Answers for the addresses it knows; the rest as without a connection.
    class Answers final : public net::HttpEngine {
    public:
        void Add(std::string address, int status, std::string body) {
            std::lock_guard lock(m_Mutex);
            m_Answers.insert(m_Answers.begin(), { std::move(address), status, std::move(body) });
        }
        net::HttpResponse Execute(const net::HttpRequest& request, net::HttpCall& call) override {
            std::lock_guard lock(m_Mutex);
            for (const Answer& a : m_Answers) {
                const bool all = a.address.ends_with('*');
                if (all ? !request.url.starts_with(a.address.substr(0, a.address.size() - 1)) : request.url != a.address) continue;
                if (a.status == 0) break;
                net::HttpResponse r;
                r.status = a.status;
                r.url = request.url;
                r.headers.Set("Content-Length", std::to_string(a.body.size()));
                if (call.bodySink && r.Ok()) call.bodySink(a.status, std::int64_t(a.body.size()), std::span(reinterpret_cast<const std::uint8_t*>(a.body.data()), a.body.size()));
                else if (request.responseFile.empty()) r.body = a.body;
                else if (std::ofstream out(request.responseFile, std::ios::binary); !out.write(a.body.data(), std::streamsize(a.body.size())))
                    throw net::HttpError(net::HttpError::Kind::Io, "cannot write " + request.responseFile);
                if (call.progressSink) call.progressSink(std::int64_t(a.body.size()), std::int64_t(a.body.size()));
                return r;
            }
            throw net::HttpError(net::HttpError::Kind::UnknownHost, "the test has no answer for " + request.url);
        }

    private:
        struct Answer { std::string address; int status; std::string body; };
        std::mutex m_Mutex;
        std::vector<Answer> m_Answers;
    };
}

struct kiln_test_node {
    kiln_test* t;
    SemanticsMatcher what;
    bool unmerged;
    int index = -1;   // -1: the only one
};

struct kiln_test {
    std::unique_ptr<test::ComposeUiTest> ui;
    std::deque<kiln_test_node> nodes;
    kiln::Function<void(const std::string&)> onFailure;
    std::shared_ptr<net::HttpEngine> realWeb;
    std::shared_ptr<Answers> answers;
    test::SilentPlayers sounds;
    std::string lent;
    // Not the app's own files, nor those of the test before.
    struct Folder {
        static std::string Temporary() {
#if defined(__ANDROID__)
            const char* own = std::getenv("TMPDIR");
            return own && *own ? own : "/data/local/tmp";
#else
            return std::filesystem::temp_directory_path().string();
#endif
        }
        std::string path = Temporary() + "/kiln-test-XXXXXX";
        Folder() {
            if (!::mkdtemp(path.data())) throw std::runtime_error("cannot make a folder for the test in " + path);
            ui::SetAppDirectories(path + "/files", path + "/cache", path + "/no_backup");
        }
        ~Folder() {
            // The next test starts without this one's work.
            work::CancelAllWork();
            work::SetWorkHost({});
            ui::SetAppDirectories("", "", "");
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } folder;

    kiln_test_node* Node(SemanticsMatcher what, bool unmerged, int index = -1) { return &nodes.emplace_back(kiln_test_node{ this, std::move(what), unmerged, index }); }

    void Fail(const std::string& message) {
        if (onFailure) return onFailure(message);
        ++test::Failures();
        std::printf("  FAIL %s\n", message.c_str());
    }
    // Runs it; what it throws is the failure.
    template<typename F> bool Try(F&& f) {
        try {
            f();
            return true;
        } catch (const std::exception& e) {
            Fail(e.what());
        }
        return false;
    }
};

namespace {
    test::SemanticsNodeInteraction Only(kiln_test_node* n) {
        test::ComposeUiTest& ui = *n->t->ui;
        return n->index < 0 ? ui.OnNode(n->what, n->unmerged) : ui.OnAllNodes(n->what, n->unmerged)[n->index];
    }
    template<typename F> bool Act(kiln_test_node* n, F&& f) {
        return n->t->Try([&] { f(Only(n)); });
    }
    std::vector<ui::SemanticsNode> Found(kiln_test_node* n) {
        std::vector<ui::SemanticsNode> all;
        n->t->Try([&] { all = n->t->ui->OnAllNodes(n->what, n->unmerged).FetchSemanticsNodes(); });
        if (n->index < 0) return all;
        if (std::size_t(n->index) >= all.size()) return {};
        return { all[std::size_t(n->index)] };
    }
    template<typename F> bool Is(kiln_test_node* n, F&& f) {
        const auto found = Found(n);
        return found.size() == 1 && f(found.front().config);
    }
    constexpr int kImeActionNone = 1;   // EditorInfo.IME_ACTION_NONE; UNSPECIFIED is 0

    std::string Text(const char* s) { return s ? s : ""; }
}

KILN_API void kiln_test_options_init_sized(kiln_test_options* out, size_t size) {
    kiln_test_options o{};
    o.window = { 412, 915 };
    o.density = 1;
    o.font_scale = 1;
    capi::FillOptions(out, size, o);
}

KILN_API kiln_test* kiln_test_open(const kiln_test_options* options) {
    const auto o = capi::ReadOptions(options, kiln_test_options_init);
    test::ComposeUiTestOptions to;
    to.windowSize = { int(std::lround(o.window.width * o.density)), int(std::lround(o.window.height * o.density)) };
    to.density = o.density;
    to.fontScale = o.font_scale;
    auto* t = new kiln_test;
    t->ui = std::make_unique<test::ComposeUiTest>(std::move(to));
    return t;
}
KILN_API void kiln_test_close(kiln_test* t) {
    if (!t) return;
    t->Try([&] { t->ui.reset(); });
    if (t->answers) net::SetHttpEngine(t->realWeb);
    delete t;
}
KILN_API void kiln_test_set_content(kiln_test* t, kiln_fn content) {
    t->Try([&] { t->ui->SetContent(capi::Fn(content)); });
}
KILN_API void kiln_test_set_on_failure(kiln_test* t, kiln_fn_text f) {
    auto owned = capi::Own(f);
    t->onFailure = {};
    if (owned) t->onFailure = [owned](const std::string& message) { owned->f.call(owned->f.user, message.c_str()); };
}
KILN_API const char* kiln_test_tree(kiln_test* t) {
    t->Try([&] { t->lent = t->ui->PrintTree(); });
    return t->lent.c_str();
}

KILN_API void kiln_test_answer(kiln_test* t, const char* address, int32_t status, const void* body, size_t size) {
    if (!t->answers) {
        t->realWeb = net::GetHttpEngine();
        t->answers = std::make_shared<Answers>();
        net::SetHttpEngine(t->answers);
    }
    t->answers->Add(Text(address), status, std::string(static_cast<const char*>(body), body ? size : 0));
}

KILN_API void kiln_test_permission(kiln_test* t, const char* permission, bool granted) {
    t->Try([&] { t->ui->AnswerPermission(Text(permission), granted); });
}
KILN_API void kiln_test_picks(kiln_test* t, const char* const* uris, size_t count) {
    std::vector<std::string> all;
    for (size_t i = 0; i < count; ++i) all.push_back(Text(uris[i]));
    t->ui->AnswerPickers(std::move(all));
}
KILN_API void kiln_test_sound(kiln_test* t, const char* address, int64_t durationMs) { t->sounds.Add(Text(address), durationMs); }

KILN_API void kiln_test_set_clock_stopped(kiln_test* t, bool stopped) { t->ui->MainClock().autoAdvance = !stopped; }
KILN_API bool kiln_test_advance(kiln_test* t, int64_t ms) {
    return t->Try([&] { t->ui->MainClock().AdvanceTimeBy(ms); });
}
KILN_API bool kiln_test_wait_until(kiln_test* t, kiln_fn_to_bool condition, int64_t timeoutMs) {
    auto owned = capi::Own(condition);
    return owned && t->Try([&] { t->ui->WaitUntil([&] { return owned->f.call(owned->f.user); }, timeoutMs); });
}

KILN_API kiln_test_node* kiln_test_text(kiln_test* t, const char* text) { return t->Node(test::HasText(Text(text)), false); }
KILN_API kiln_test_node* kiln_test_text_part(kiln_test* t, const char* part) { return t->Node(test::HasText(Text(part), true), false); }
KILN_API kiln_test_node* kiln_test_content_description(kiln_test* t, const char* description) {
    return t->Node(test::HasContentDescription(Text(description)), false);
}
KILN_API kiln_test_node* kiln_test_tag(kiln_test* t, const char* tag) { return t->Node(test::HasTestTag(Text(tag)), true); }
KILN_API kiln_test_node* kiln_test_node_at(kiln_test_node* n, int32_t index) { return n->t->Node(n->what, n->unmerged, std::max(index, 0)); }
KILN_API kiln_test_node* kiln_test_node_inside(kiln_test_node* n, kiln_test_node* outer) {
    return n->t->Node(n->what && test::HasAnyAncestor(outer->what), n->unmerged || outer->unmerged);
}

KILN_API int32_t kiln_test_node_count(kiln_test_node* n) { return int32_t(Found(n).size()); }
KILN_API bool kiln_test_node_exists(kiln_test_node* n) { return !Found(n).empty(); }
KILN_API bool kiln_test_node_is_shown(kiln_test_node* n) {
    if (Found(n).size() != 1) return false;
    bool shown = false;
    return Act(n, [&](auto node) { shown = node.IsDisplayed(); }) && shown;
}
KILN_API bool kiln_test_node_is_enabled(kiln_test_node* n) { return Is(n, [](const auto& c) { return !c.disabled; }); }
KILN_API bool kiln_test_node_is_on(kiln_test_node* n) { return Is(n, [](const auto& c) { return c.toggleableState == 1; }); }
KILN_API bool kiln_test_node_is_selected(kiln_test_node* n) { return Is(n, [](const auto& c) { return c.selected == true; }); }
KILN_API bool kiln_test_node_is_focused(kiln_test_node* n) { return Is(n, [](const auto& c) { return c.focused == true; }); }
KILN_API const char* kiln_test_node_content(kiln_test_node* n) {
    const auto found = Found(n);
    if (found.size() != 1) return nullptr;
    const auto& c = found.front().config;
    std::string& out = n->t->lent;
    out.clear();
    if (c.editableText) return (out = *c.editableText).c_str();
    for (const auto& text : c.text) out += (out.empty() ? "" : ", ") + text;
    return out.c_str();
}
KILN_API kiln_rect kiln_test_node_bounds(kiln_test_node* n) {
    const auto found = Found(n);
    if (found.size() != 1) return {};
    const auto& b = found.front().unclippedBoundsInRoot;
    const float d = n->t->ui->Density();
    return { b.left / d, b.top / d, b.right / d, b.bottom / d };
}

KILN_API bool kiln_test_node_click(kiln_test_node* n) { return Act(n, [](auto node) { node.PerformClick(); }); }
KILN_API bool kiln_test_node_long_click(kiln_test_node* n) {
    return Act(n, [](auto node) { node.PerformTouchInput([](test::TouchInjectionScope& s) { s.LongClick(); }); });
}
KILN_API bool kiln_test_node_swipe(kiln_test_node* n, float dx, float dy) {
    const float d = n->t->ui->Density();
    return Act(n, [&](auto node) {
        node.PerformTouchInput([&](test::TouchInjectionScope& s) {
            // From the side it comes from, for room, but on the node.
            const ui::Offset by{ dx * d, dy * d };
            const auto from = [](float size, float way) { return std::clamp((size - way) / 2, std::min(1.f, size / 2), std::max(size - 1, size / 2)); };
            const ui::Offset start{ from(float(s.Width()), by.x), from(float(s.Height()), by.y) };
            s.Swipe(start, { start.x + by.x, start.y + by.y });
        });
    });
}
KILN_API bool kiln_test_node_scroll_to(kiln_test_node* n) { return Act(n, [](auto node) { node.PerformScrollTo(); }); }
KILN_API bool kiln_test_node_scroll_to_index(kiln_test_node* n, int32_t index) { return Act(n, [&](auto node) { node.PerformScrollToIndex(index); }); }
KILN_API bool kiln_test_node_type(kiln_test_node* n, const char* text) { return Act(n, [&](auto node) { node.PerformTextInput(Text(text)); }); }
KILN_API bool kiln_test_node_set_text(kiln_test_node* n, const char* text) { return Act(n, [&](auto node) { node.PerformTextReplacement(Text(text)); }); }
KILN_API bool kiln_test_node_submit(kiln_test_node* n) {
    return Act(n, [&](auto node) {
        // As Compose does, a field that names no action never tells its on_keyboard_action.
        const auto& action = node.FetchSemanticsNode().config.imeAction;
        if (action && *action <= kImeActionNone) throw test::AssertionError("submit: the text field names no action for the keyboard's key (ime_action)");
        node.PerformImeAction();
    });
}
KILN_API bool kiln_test_node_press_key(kiln_test_node* n, int32_t keyCode, uint32_t metaState) {
    return Act(n, [&](auto node) {
        node.PerformKeyInput([&](test::KeyInjectionScope& s) {
            std::vector<int> held;   // KEYCODE_SHIFT_LEFT, _ALT_LEFT, _CTRL_LEFT, _META_LEFT
            for (const auto& [meta, key] : { std::pair{ ui::kMetaShift, 59 }, { ui::kMetaAlt, 57 }, { ui::kMetaCtrl, 113 }, { ui::kMetaMeta, 117 } })
                if (metaState & meta) held.push_back(key);
            if (held.empty()) s.PressKey(keyCode);
            else s.WithKeysDown(held, [&](test::KeyInjectionScope& with) { with.PressKey(keyCode); });
        });
    });
}
KILN_API bool kiln_test_node_rotate(kiln_test_node* n, float dx, float dy) {
    const float d = n->t->ui->Density();
    return Act(n, [&](auto node) {
        auto& owner = n->t->ui->Owner();
        if (!owner.ActiveFocus() || !owner.IsWindowFocused()) throw test::AssertionError("rotate: nothing has the focus");
        node.PerformRotaryScrollInput([&](test::RotaryInjectionScope& s) {
            if (dx != 0) s.RotateToScrollHorizontally(dx * d);
            if (dy != 0) s.RotateToScrollVertically(dy * d);
        });
    });
}
KILN_API bool kiln_test_node_drop(kiln_test_node* n, const char* mimeType, const char* text, const char* uri) {
    return Act(n, [&](auto node) {
        const ui::Rect at = node.FetchSemanticsNode().boundsInRoot;
        ui::DragAndDropEvent e;
        e.mimeTypes = { Text(mimeType) };
        e.positionInRoot = { (at.left + at.right) / 2, (at.top + at.bottom) / 2 };
        auto& target = n->t->ui->Owner().DragAndDrop();
        const auto send = [&](ui::DragAndDropEvent::Action action) { e.action = action; return target.OnDrag(e); };
        const bool wanted = send(ui::DragAndDropEvent::Action::Started);
        bool taken = false;
        if (wanted) {
            send(ui::DragAndDropEvent::Action::Entered);
            send(ui::DragAndDropEvent::Action::Location);
            ui::ClipItem item;
            if (text) item.text = text;
            if (uri) item.uri = uri;
            e.metadata = ui::ClipMetadata{ {}, e.mimeTypes };
            e.clip = ui::ClipEntry{ { std::move(item) }, *e.metadata };
            taken = send(ui::DragAndDropEvent::Action::Drop);
        }
        send(ui::DragAndDropEvent::Action::Ended);
        if (!taken) throw test::AssertionError("drop: nothing here takes " + Text(mimeType));
    });
}
KILN_API bool kiln_test_swipe_pad(kiln_test* t, kiln_touch_pad_axis axis, kiln_int_size pad, kiln_offset from, kiln_offset to) {
    return t->Try([&] {
        t->ui->SendIndirectPointerInput(ui::IndirectPointerEventPrimaryDirectionalMotionAxis(axis), { pad.width, pad.height }, [&](test::IndirectPointerInjectionScope& s) {
            s.Swipe({ from.x, from.y }, { to.x, to.y });
        });
    });
}
KILN_API bool kiln_test_node_wait(kiln_test_node* n, int64_t timeoutMs) {
    return n->t->Try([&] {
        n->t->ui->WaitUntil([&] { return !Found(n).empty(); }, timeoutMs, n->what.Description() + " is there");
    });
}
KILN_API bool kiln_test_node_wait_gone(kiln_test_node* n, int64_t timeoutMs) {
    return n->t->Try([&] {
        n->t->ui->WaitUntil([&] { return Found(n).empty(); }, timeoutMs, n->what.Description() + " is gone");
    });
}

KILN_API void kiln_test_add(const char* name, void (*run)(void)) { test::Cases().push_back({ name, run }); }
KILN_API bool kiln_test_check(bool good, const char* what, const char* file, int32_t line) {
    ++test::Checks();
    if (!good) {
        ++test::Failures();
        std::printf("  FAIL %s:%d: %s\n", file, line, what);
    }
    return good;
}
