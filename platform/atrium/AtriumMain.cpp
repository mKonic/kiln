// kiln on Atrium OS: the app's window is one layer the system composites, which gets each frame as a GPU
// buffer. Touches, keys, the keyboard, the clipboard and haptics come and go through libatrium.
#include "../hostdev/HostText.h"
#include "AtriumSemantics.h"
#include "Scanout.h"

#include "kiln/App.h"
#include "kiln/Assets.h"
#include "kiln/ui/Back.h"
#include "kiln/ui/Configuration.h"

#include <hearth/vulkan/Native.h>

#include <atrium/app.h>
#include <atrium/audio.h>
#include <atrium/clipboard.h>
#include <atrium/keyboard.h>
#include <atrium/services.h>
#include <atrium/surface.h>

#include <linux/input-event-codes.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>

namespace kiln::hostdev { void InstallImageDecoder(); }

namespace {
    using namespace kiln;

    double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    std::u16string ToUtf16(std::string_view s) {
        std::u16string out;
        for (std::size_t i = 0; i < s.size();) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            const std::size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
            char32_t cp = n == 1 ? c : c & (0x7F >> n);
            for (std::size_t k = 1; k < n && i + k < s.size(); ++k) cp = cp << 6 | (static_cast<unsigned char>(s[i + k]) & 0x3F);
            if (cp >= 0x10000) {
                out += char16_t(0xD800 + ((cp - 0x10000) >> 10));
                out += char16_t(0xDC00 + ((cp - 0x10000) & 0x3FF));
            } else out += char16_t(cp);
            i += n;
        }
        return out;
    }

    std::string ToUtf8(std::u16string_view s) {
        std::string out;
        for (std::size_t i = 0; i < s.size(); ++i) {
            char32_t cp = s[i];
            if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size()) cp = 0x10000 + ((cp - 0xD800) << 10) + (s[++i] - 0xDC00);
            if (cp < 0x80) out += char(cp);
            else if (cp < 0x800) { out += char(0xC0 | cp >> 6); out += char(0x80 | (cp & 0x3F)); }
            else if (cp < 0x10000) { out += char(0xE0 | cp >> 12); out += char(0x80 | (cp >> 6 & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
            else { out += char(0xF0 | cp >> 18); out += char(0x80 | (cp >> 12 & 0x3F)); out += char(0x80 | (cp >> 6 & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
        }
        return out;
    }

    // Two buffers in turn: one the compositor has, one being drawn.
    class LayerTarget final : public FrameTarget {
    public:
        LayerTarget(AtSurface* surface, std::uint32_t layer) : m_Surface(surface), m_Layer(layer) {}

        std::vector<const char*> DeviceExtensions() const override {
            return { atrium::Scanout::kExtensions[0], atrium::Scanout::kExtensions[1], atrium::Scanout::kFenceExtension };
        }
        bool Resize(hearth::Device& device, std::uint32_t width, std::uint32_t height) override {
            Drop();
            m_Buffers = std::make_unique<atrium::Scanout>();
            m_Width = width;
            m_Height = height;
            m_Shown[0] = m_Shown[1] = 0;
            std::string error;
            if (m_Buffers->init(device, width, height, 2, &error)) return true;
            std::fprintf(stderr, "kiln: no buffers for the window: %s\n", error.c_str());
            return false;
        }
        void Record(hearth::Device& device, hearth::Texture& frame) override {
            m_Buffers->copy(hearth::vk::CurrentCommandBuffer(device), frame, m_Next, 0, 0, int(m_Width), int(m_Height));
        }
        void Submitted(hearth::Device&) override {
            m_Fence = m_Buffers->fence();
            m_Drawing = true;
            if (m_Fence < 0) Deliver();
        }

        // Whether a frame may be drawn now: the last one is with the compositor, and it is done with
        // the other buffer.
        bool Ready() const { return !m_Drawing && at_surface_presented(m_Surface) >= m_Shown[m_Next]; }
        int Fence() const { return m_Drawing ? m_Fence : -1; }
        // The GPU has finished the frame: to the compositor with it.
        void Deliver() {
            if (!m_Drawing) return;
            if (m_Fence >= 0) close(m_Fence);
            m_Fence = -1;
            m_Drawing = false;
            if (!at_layer_contents_dmabuf(m_Surface, m_Layer, m_Buffers->fd(m_Next), m_Width, m_Height, m_Buffers->pitch(), 0)) {
                std::fprintf(stderr, "kiln: the system does not take GPU buffers\n");
                std::exit(1);
            }
            m_Shown[m_Next] = at_surface_commit(m_Surface);
            if (!m_First) std::printf("kiln: first frame at %.0f ms\n", (Now() - m_Started) * 1000), std::fflush(stdout);
            m_First = true;
            m_Next ^= 1;
        }
        void Drop() {
            if (m_Fence >= 0) close(m_Fence);
            m_Fence = -1;
            m_Drawing = false;
        }

    private:
        AtSurface* m_Surface;
        std::uint32_t m_Layer;
        std::unique_ptr<atrium::Scanout> m_Buffers;
        std::uint32_t m_Width = 0, m_Height = 0;
        std::uint64_t m_Shown[2] = {};
        int m_Next = 0, m_Fence = -1;
        bool m_Drawing = false, m_First = false;
        double m_Started = Now();
    };

    class Host {
    public:
        int Run();

    private:
        void Touch(const AtEvent& e);
        void Key(const AtEvent& e);
        bool BackSwipe(const AtEvent& e);
        void ToApp(std::uint32_t finger, ui::PointerEventType type, bool cancel, double time);
        void Typed(const char* what);
        void Configure();
        void SetKeyboardHeight(float points);
        void ShowKeyboard(const ui::ImeOptions& options, const ui::TextInputSnapshot& text);
        void InstallHosts();

        AtScreen m_Screen{};
        std::unique_ptr<App> m_App;
        AtSurface* m_Compositor = nullptr;
        std::map<std::uint32_t, ui::Offset> m_Fingers;
        bool m_FrameRequested = true, m_KeyboardUp = false, m_Hidden = false, m_Shift = false, m_Ctrl = false;
        float m_KeyboardHeight = 0, m_KeyboardFrom = 0, m_KeyboardTo = 0;
        double m_KeyboardMoved = -1;
        ui::ImeOptions m_Ime;
        // A swipe from the left edge: watched from there until it goes across, then it is Back's.
        struct Back { bool watched = false, taken = false; std::uint32_t finger = 0; float x = 0, y = 0, lastX = 0, speed = 0; double time = 0; } m_Back;
        friend void RequestHostFrame(void*);
    };
    void RequestHostFrame(void* host) { static_cast<Host*>(host)->m_FrameRequested = true; }

    void Host::ToApp(std::uint32_t finger, ui::PointerEventType type, bool cancel, double time) {
        const bool up = type == ui::PointerEventType::Release;
        ui::RawPointerEvent ev;
        ev.uptimeMillis = std::int64_t(time * 1000);
        ev.type = type;
        ev.cancel = cancel;
        for (const auto& [id, position] : m_Fingers) {
            ui::RawPointer p;
            p.id = id;
            p.position = position;
            p.down = !(up && id == finger);
            ev.pointers.push_back(std::move(p));
        }
        // A cancel takes the whole gesture (the system's own began): no finger is left in it.
        if (cancel) m_Fingers.clear();
        else if (up) m_Fingers.erase(finger);
        m_App->ProcessPointer(ev);
    }

    // Back, where the screen has one: true while the touch is its own.
    bool Host::BackSwipe(const AtEvent& e) {
        constexpr float kEdge = 24, kSlop = 10, kFling = 300;   // points; points a second
        auto& dispatcher = ui::BackDispatcher::Main();
        const auto& t = e.touch;
        if (t.phase == AT_TOUCH_DOWN) {
            if (m_Back.taken) return true;
            m_Back = { .watched = m_Fingers.empty() && t.x < kEdge && dispatcher.HasEnabledCallbacks(), .finger = t.finger, .x = t.x, .y = t.y, .lastX = t.x, .time = t.time };
            return false;
        }
        if (!m_Back.watched || t.finger != m_Back.finger) return m_Back.taken;
        if (t.time > m_Back.time) m_Back.speed = 0.6f * (t.x - m_Back.lastX) / float(t.time - m_Back.time) + 0.4f * m_Back.speed;
        m_Back.lastX = t.x;
        m_Back.time = t.time;
        const float across = t.x - m_Back.x, along = std::abs(t.y - m_Back.y);
        const ui::BackEvent back{ t.x * m_Screen.scale, t.y * m_Screen.scale, std::clamp(across / m_Screen.width, 0.0f, 1.0f), ui::SwipeEdge::Left, std::int64_t(t.time * 1000) };
        if (!m_Back.taken) {
            if (across < kSlop && along < kSlop) return false;
            if (across <= along) return m_Back.watched = false;
            ToApp(t.finger, ui::PointerEventType::Release, true, t.time);
            if (!dispatcher.Started(back)) return m_Back.watched = false;
            m_Back.taken = true;
        }
        if (t.phase == AT_TOUCH_MOVE) dispatcher.Progressed(back);
        else {
            const bool go = t.phase == AT_TOUCH_UP && (m_Back.speed > kFling || (back.progress > 0.5f && m_Back.speed > -kFling));
            m_Back = {};
            if (go) dispatcher.Completed();
            else dispatcher.Cancelled();
        }
        return true;
    }

    void Host::Touch(const AtEvent& e) {
        if (BackSwipe(e)) return;
        if (e.touch.phase != AT_TOUCH_DOWN && !m_Fingers.contains(e.touch.finger)) return;
        m_Fingers[e.touch.finger] = { e.touch.local_x * m_Screen.scale, e.touch.local_y * m_Screen.scale };
        ToApp(e.touch.finger, e.touch.phase == AT_TOUCH_DOWN ? ui::PointerEventType::Press : e.touch.phase == AT_TOUCH_MOVE ? ui::PointerEventType::Move : ui::PointerEventType::Release,
              e.touch.phase == AT_TOUCH_CANCEL, e.touch.time);
    }

    void Host::Key(const AtEvent& e) {
        namespace k = ui::keys;
        int code = 0;
        switch (e.key.code) {
            case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: m_Shift = e.key.down; return;
            case KEY_LEFTCTRL: case KEY_RIGHTCTRL: m_Ctrl = e.key.down; return;
            case KEY_TAB: code = k::Tab; break;
            case KEY_ENTER: code = k::Enter; break;
            case KEY_KPENTER: code = k::NumpadEnter; break;
            case KEY_LEFT: code = k::DpadLeft; break;
            case KEY_RIGHT: code = k::DpadRight; break;
            case KEY_UP: code = k::DpadUp; break;
            case KEY_DOWN: code = k::DpadDown; break;
            case KEY_PAGEUP: code = k::PageUp; break;
            case KEY_PAGEDOWN: code = k::PageDown; break;
            case KEY_BACKSPACE: code = k::Del; break;
            case KEY_ESC: case KEY_BACK: code = k::Escape; break;
            // With Ctrl: a field's shortcuts (KEYCODE_A is 29, and the letters follow it).
            case KEY_A: code = 29; break;
            case KEY_C: code = 31; break;
            case KEY_V: code = 50; break;
            case KEY_X: code = 52; break;
            case KEY_Y: code = 53; break;
            case KEY_Z: code = 54; break;
            default: return;
        }
        if (code >= 29 && code <= 54 && !m_Ctrl) return;   // typed: it comes as text
        ui::KeyEvent ev;
        ev.keyCode = code;
        ev.type = e.key.down ? ui::KeyEventType::KeyDown : ui::KeyEventType::KeyUp;
        ev.metaState = (m_Shift ? ui::kMetaShift : 0) | (m_Ctrl ? ui::kMetaCtrl : 0);
        ev.uptimeMillis = std::int64_t(e.key.time * 1000);
        if (!m_App->ProcessKey(ev) && code == k::Escape && e.key.down) ui::BackDispatcher::Main().Completed();
    }

    // The keyboard: what it types is the platform's words for it (at_keyboard_show).
    void Host::Typed(const char* what) {
        const std::string_view w = what;
        if (w == "dismissed") {
            m_KeyboardUp = false;
            SetKeyboardHeight(0);
            m_App->GetOwner().ClearFocus();
            return;
        }
        if (w.starts_with("height ")) return SetKeyboardHeight(float(std::atof(what + 7)));
        ui::TextInputSession* s = m_App->GetOwner().ActiveTextInput();
        if (!s) return;
        if (w.starts_with("text ")) s->CommitText(ToUtf16(w.substr(5)), 1);
        else if (w == "delete") {
            if (const auto t = s->Snapshot(); t.selStart != t.selEnd) s->CommitText(u"", 1);
            else s->DeleteSurroundingTextInCodePoints(1, 0);
        } else if (w == "return") {
            if (!m_Ime.singleLine && (m_Ime.imeAction == ui::ImeAction::Default || m_Ime.imeAction == ui::ImeAction::None)) s->CommitText(u"\n", 1);
            else s->PerformImeAction(m_Ime.imeAction == ui::ImeAction::Default ? ui::ImeAction::Done : m_Ime.imeAction);
        }
    }

    void Host::ShowKeyboard(const ui::ImeOptions& options, const ui::TextInputSnapshot& text) {
        using T = ui::KeyboardType;
        m_Ime = options;
        AtKeyboardTraits traits{};
        traits.size = sizeof traits;
        switch (options.keyboardType) {
            case T::Number: case T::NumberPassword: case T::Phone: case T::NumberSigned: case T::NumberPasswordSigned: traits.type = AT_KEYBOARD_NUMBER_PAD; break;
            case T::Decimal: case T::DecimalSigned: case T::DecimalPassword: case T::DecimalPasswordSigned: traits.type = AT_KEYBOARD_DECIMAL_PAD; break;
            case T::Uri: traits.type = AT_KEYBOARD_URL; break;
            case T::Email: traits.type = AT_KEYBOARD_EMAIL; break;
            default: traits.type = AT_KEYBOARD_TEXT;
        }
        switch (options.imeAction) {
            case ui::ImeAction::Go: traits.return_key = AT_RETURN_GO; break;
            case ui::ImeAction::Search: traits.return_key = AT_RETURN_SEARCH; break;
            case ui::ImeAction::Next: traits.return_key = AT_RETURN_NEXT; break;
            case ui::ImeAction::Done: traits.return_key = AT_RETURN_DONE; break;
            case ui::ImeAction::Send: traits.return_key = AT_RETURN_SEND; break;
            default: traits.return_key = AT_RETURN_DEFAULT;
        }
        switch (options.capitalization) {
            case ui::Capitalization::None: traits.autocap = AT_CAPS_NONE; break;
            case ui::Capitalization::Characters: traits.autocap = AT_CAPS_ALL; break;
            case ui::Capitalization::Words: traits.autocap = AT_CAPS_WORDS; break;
            case ui::Capitalization::Sentences: traits.autocap = AT_CAPS_SENTENCES; break;
        }
        traits.no_autocorrect = !options.autoCorrect;
        traits.secure = ui::IsPasswordKeyboard(options.keyboardType);
        const std::string before = traits.secure ? "" : ToUtf8(std::u16string_view(text.text).substr(0, std::size_t(std::max(text.selStart, 0))));
        m_KeyboardUp = at_keyboard_show_traits(before.c_str(), &traits, [](void* self, const char* what) { static_cast<Host*>(self)->Typed(what); }, this);
        SetKeyboardHeight(m_KeyboardUp ? at_keyboard_height(traits.type) : 0);
    }

    // The keyboard slides in the system's process; the insets follow its curve here.
    void Host::SetKeyboardHeight(float points) {
        if (points == m_KeyboardTo) return;
        m_KeyboardFrom = m_KeyboardHeight;
        m_KeyboardTo = points;
        m_KeyboardMoved = Now();
        m_App->GetOwner().Insets().SetImeVisible(points > 0);
        m_FrameRequested = true;
    }

    void Host::Configure() {
        ui::Configuration c;
        c.densityDpi = int(std::lround(160 * m_Screen.scale));
        c.uiMode = ui::Configuration::kUiModeTypeNormal | (m_Screen.dark ? ui::Configuration::kUiModeNightYes : ui::Configuration::kUiModeNightNo);
        c.locales = { "en-US" };   // Atrium has no language setting yet
        c.screenWidthDp = int(m_Screen.width);
        c.screenHeightDp = int(m_Screen.height);
        c.smallestScreenWidthDp = std::min(c.screenWidthDp, c.screenHeightDp);
        c.orientation = c.screenWidthDp > c.screenHeightDp ? ui::Configuration::kOrientationLandscape : ui::Configuration::kOrientationPortrait;
        c.touchscreen = ui::Configuration::kTouchscreenFinger;
        m_App->SetConfiguration(std::move(c));
        char value[8] = {};
        m_App->Set24HourFormat(at_system_setting("time_24h", value, sizeof value) > 0 && std::string(value) != "false" && std::string(value) != "0");
    }

    void Host::InstallHosts() {
        ui::Owner& owner = m_App->GetOwner();
        owner.SetDialogHost({ .inWindow = true });
        ui::TextInputHost input;
        input.start = [this](const ui::ImeOptions& o, const ui::TextInputSnapshot& t) { ShowKeyboard(o, t); };
        input.stop = [this] {
            if (m_KeyboardUp) at_keyboard_hide();
            m_KeyboardUp = false;
            SetKeyboardHeight(0);
        };
        input.showKeyboard = [this] { if (auto* s = m_App->GetOwner().ActiveTextInput(); s && !m_KeyboardUp) ShowKeyboard(s->Options(), s->Snapshot()); };
        input.hideKeyboard = [this] {
            at_keyboard_hide();
            m_KeyboardUp = false;
            SetKeyboardHeight(0);
        };
        owner.SetTextInputHost(std::move(input));

        const auto paste = []() -> std::optional<std::string> {
            const long n = at_clipboard_get(nullptr, 0);
            if (n <= 0) return std::nullopt;
            std::string text(std::size_t(n) + 1, '\0');
            at_clipboard_get(text.data(), text.size());
            text.resize(std::size_t(n));
            return text;
        };
        ui::Owner::ClipboardHost clip;
        clip.setText = [](const std::string& s) { at_clipboard_set(s.c_str()); };
        clip.getText = paste;
        clip.hasText = [paste] { return paste().has_value(); };
        owner.SetClipboardHost(std::move(clip));

        // HapticFeedbackConstants to UIFeedbackGenerator's kinds.
        owner.SetHapticHost([](int constant) {
            at_haptic(constant == 0 ? AT_HAPTIC_IMPACT_MEDIUM : constant == 16 ? AT_HAPTIC_SUCCESS : constant == 17 ? AT_HAPTIC_ERROR
                      : constant == 4 || constant == 9 || constant >= 21 ? AT_HAPTIC_SELECTION : AT_HAPTIC_IMPACT_LIGHT);
        });

        owner.SetSystemBarsAppearanceHost([this](bool lightStatusBars, bool) {
            at_surface_set_status_style(m_Compositor, lightStatusBars ? AT_STATUS_DARK_CONTENT : AT_STATUS_LIGHT_CONTENT);
        });
        const AtInsets safe = at_surface_safe_area(m_Compositor);
        auto& insets = owner.Insets();
        const auto px = [this](float points) { return int(std::lround(points * m_Screen.scale)); };
        const ui::InsetsValue top{ px(safe.left), px(safe.top), px(safe.right), 0 }, bottom{ 0, 0, 0, px(safe.bottom) };
        for (const auto& [type, value] : { std::pair{ ui::InsetsType::StatusBars, top }, std::pair{ ui::InsetsType::NavigationBars, bottom } }) {
            insets.Set(type, value);
            insets.SetIgnoringVisibility(type, value);
            insets.SetVisible(type, true);
        }
        insets.SetHasInsets(true);
    }

    int Host::Run() {
        hostdev::InstallImageDecoder();
        const char* bundle = std::getenv("ATRIUM_BUNDLE");
        SetAssetReader([base = std::filesystem::path(bundle ? bundle : ".") / "assets"](std::string_view path) -> std::optional<std::vector<std::uint8_t>> {
            std::ifstream f(base / std::filesystem::path(path), std::ios::binary);
            if (!f) return std::nullopt;
            return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(f), {});
        });

        AtSurface* surface = at_surface_connect(at_app_id(), &m_Screen);
        if (!surface) { std::fprintf(stderr, "kiln: no compositor\n"); return 1; }
        m_Compositor = surface;
        const std::uint32_t layer = at_layer_create(surface, 0);
        at_layer_frame(surface, layer, { 0, 0, m_Screen.width, m_Screen.height });
        at_layer_touchable(surface, layer, true);

        LayerTarget target(surface, layer);
        atrium::SemanticsLayers names(surface, layer, m_Screen.scale);
        constexpr double kNames = 0.1;
        double named = 0;
        bool renamed = true;   // the picture changed since the names were read
        const float density = m_Screen.scale;
        auto text = hostdev::CreateHostText(density, 1.0f);
        m_App = std::make_unique<App>(HostServices{ text.get(), &RequestHostFrame, this });
        m_App->SetDensity(density, 1.0f);
        m_App->SetPipelineCachePath(std::string(at_app_directory(AT_DIR_CACHES)) + "/kiln-pipelines");
        static int wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        const auto poke = [] { eventfd_write(wake, 1); };
        m_App->Dispatcher().wake = poke;
        m_App->Dispatcher().SetRemoteWake(poke);
        InstallHosts();
        Configure();
        kiln_app handle{ m_App.get() };
        kiln_pool_begin();
        kiln_main(&handle);
        kiln_pool_end();
        if (!m_App->TargetCreated(target, std::uint32_t(std::lround(m_Screen.width * density)), std::uint32_t(std::lround(m_Screen.height * density)))) return 1;
        m_App->HandleLifecycleEvent(lifecycle::Event::OnStart);
        m_App->HandleLifecycleEvent(lifecycle::Event::OnResume);
        at_app_on_state([](void* self, const char* state) {
            Host& host = *static_cast<Host*>(self);
            App& app = *host.m_App;
            const std::string_view s = state;
            using lifecycle::Event;
            if (s == "background" && !host.m_Hidden) {
                host.m_Hidden = true;   // no frames until it is back: nobody sees them
                app.HandleLifecycleEvent(Event::OnPause);
                app.HandleLifecycleEvent(Event::OnStop);
                app.TrimMemory(20);
            } else if (s == "foreground" && host.m_Hidden) {
                host.m_Hidden = false;
                app.HandleLifecycleEvent(Event::OnStart);
                app.HandleLifecycleEvent(Event::OnResume);
                app.RequestFrame();
            } else if (s == "memory-warning") app.TrimMemory(40);
        }, this);

        const bool times = std::getenv("KILN_FRAME_TIMES") || std::filesystem::exists(std::string(at_app_directory(AT_DIR_CONTAINER)) + "/frame-times");
        std::vector<double> cpu;
        double lastFrame = 0;
        for (;;) {
            m_App->RunIdle();
            const bool wanted = !m_Hidden && (m_FrameRequested || m_App->FramePending());
            double wait = -1;
            if (wanted && target.Ready()) {
                // Nothing was shown last time, so nothing holds the next one back: a display's interval does.
                const double next = m_App->FrameUnchanged() ? lastFrame + 1.0 / 60 : 0;
                wait = std::max(0.0, next - Now());
            }
            if (wait != 0)
                if (auto timer = m_App->Dispatcher().NextTimer()) {
                    const double left = std::max(0.0, std::chrono::duration<double>(*timer - m_App->Dispatcher().Now()).count());
                    wait = wait < 0 ? left : std::min(wait, left);
                }
            if (wait != 0 && renamed) {
                const double left = std::max(0.0, named + kNames - Now());
                wait = wait < 0 ? left : std::min(wait, left);
            }
            pollfd fds[4] = { { at_surface_fd(surface), POLLIN, 0 }, { at_services_fd(), POLLIN, 0 }, { wake, POLLIN, 0 }, { target.Fence(), POLLIN, 0 } };
            poll(fds, 4, wait < 0 ? -1 : int(std::ceil(wait * 1000)));
            if (fds[2].revents) { eventfd_t n; eventfd_read(wake, &n); }
            if (fds[3].revents) target.Deliver();
            if (fds[1].revents) at_services_dispatch();
            AtEvent events[32];
            events[0].size = sizeof(AtEvent);
            const int n = at_surface_events(surface, events, 32, 0);
            if (n < 0) return 0;   // the system closed the window
            for (int i = 0; i < n; ++i) {
                if (events[i].kind == AT_EVENT_TOUCH) Touch(events[i]);
                else if (events[i].kind == AT_EVENT_KEY) Key(events[i]);
                else if (events[i].kind == AT_EVENT_ACCESSIBILITY) names.Act(m_App->GetOwner(), events[i].accessibility.layer, events[i].accessibility.action);
                else if (events[i].kind == AT_EVENT_APPEARANCE) m_Screen.dark = events[i].appearance.dark, Configure();
            }
            // The names follow a tenth of a second behind, as Android's: a scroll moves them all.
            if (const double t = Now(); renamed && t >= named + kNames) {
                named = t;
                renamed = false;
                if (names.Update(m_App->GetOwner())) at_surface_commit(surface);
            }
            if (m_Hidden || !(m_FrameRequested || m_App->FramePending()) || !target.Ready()) continue;
            const double now = Now();
            if (m_App->FrameUnchanged() && now < lastFrame + 1.0 / 60 - 0.0005) continue;
            lastFrame = now;
            m_FrameRequested = false;
            if (m_KeyboardMoved >= 0) {
                const float t = float(std::min(1.0, (now - m_KeyboardMoved) / 0.35)), eased = 1 - std::pow(1 - t, 4.0f);
                m_KeyboardHeight = m_KeyboardFrom + (m_KeyboardTo - m_KeyboardFrom) * eased;
                m_App->GetOwner().Insets().Set(ui::InsetsType::Ime, { 0, 0, 0, int(std::lround(m_KeyboardHeight * m_Screen.scale)) });
                if (t < 1) m_FrameRequested = true;
                else m_KeyboardMoved = -1;
            }
            m_App->Frame(now);
            if (!m_App->FrameUnchanged()) renamed = true;
            if (times) {
                cpu.push_back((Now() - now) * 1000);
                if (cpu.size() == 120) {
                    std::sort(cpu.begin(), cpu.end());
                    std::printf("kiln: 120 frames, CPU median %.2f ms, 95%% %.2f ms, longest %.2f ms\n", cpu[60], cpu[114], cpu[119]);
                    std::fflush(stdout);
                    cpu.clear();
                }
            }
        }
    }
}

int main() {
    // What tools/atrium-package was told to set; an app starts in its bundle.
    std::ifstream environment("environment");
    for (std::string line; std::getline(environment, line);)
        if (const auto eq = line.find('='); eq != line.npos) setenv(line.substr(0, eq).c_str(), line.c_str() + eq + 1, 1);
    Host host;
    return host.Run();
}
