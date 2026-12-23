#include "kiln/test/ComposeUiTest.h"
#include "kiln/ui/Trackpad.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <exception>
#include <limits>
#include <type_traits>
#include <utility>
#include <variant>

namespace kiln::test {
    namespace {
        using Event = ui::PointerEventType;
        constexpr int AltLeft = 57, AltRight = 58, ShiftLeft = 59, ShiftRight = 60,
                      CtrlLeft = 113, CtrlRight = 114, CapsLock = 115, ScrollLock = 116,
                      MetaLeft = 117, MetaRight = 118, FunctionKey = 119, NumLock = 143;
        constexpr std::uint32_t CapsMask = 0x100000, NumMask = 0x200000, ScrollMask = 0x400000;

        // canBeSentWithoutFocus: the keys that can move focus into the content, and modifiers.
        bool SentWithoutFocus(int key) {
            using namespace ui::keys;
            switch (key) {
                case Tab: case DpadUp: case DpadDown: case DpadLeft: case DpadRight: case PageUp: case PageDown:
                case NavigateNext: case NavigatePrevious: case ShiftLeft: case ShiftRight: case CtrlLeft: case CtrlRight:
                case AltLeft: case AltRight: case MetaLeft: case MetaRight: case FunctionKey: case CapsLock: case NumLock: case ScrollLock:
                    return true;
                default: return false;
            }
        }
        void RequireDuration(std::int64_t millis) {
            if (millis < 0) throw std::invalid_argument("Input delays must be non-negative");
        }
        std::int64_t DoubleTapDelay(const ui::ViewConfiguration& config) {
            return (config.doubleTapMinTimeMillis + config.doubleTapTimeoutMillis) / 2;
        }
        template <class F>
        void Sample(std::int64_t duration, F step) {
            const auto steps = std::max<std::int64_t>(1, std::llround(double(duration) / InjectionScope::eventPeriodMillis));
            std::int64_t previous = 0;
            for (std::int64_t i = 1; i <= steps; ++i) {
                const double fraction = double(i) / double(steps);
                const auto t = i == steps ? duration : std::llround(double(duration) * fraction);
                step(t, t - previous, float(fraction));
                previous = t;
            }
        }
        template <class F>
        void SamplePath(std::int64_t duration, const std::vector<std::int64_t>& keyTimes, F step) {
            std::int64_t start = 0;
            auto segment = [&](std::int64_t end) {
                if (end > start) Sample(end - start, [&](auto t, auto delay, float) { step(start + t, delay); });
                start = end;
            };
            for (auto key : keyTimes) segment(key);
            segment(duration);
        }
        void ValidatePath(std::int64_t duration, const std::vector<std::int64_t>& keyTimes) {
            if (duration <= 0 || !std::ranges::is_sorted(keyTimes) ||
                (!keyTimes.empty() && (keyTimes.front() < 0 || keyTimes.back() > duration)))
                throw std::invalid_argument("A gesture needs a positive duration and sorted key times within it");
        }
        // LegacyVelocityPathFinder: kiln uses Compose's quadratic least-squares velocity
        // tracker rather than Android's native tracker. Fit the last 100 ms of movement.
        constexpr auto VelocityHorizon = std::int64_t{100};
        constexpr auto MinimumVelocityDuration = (5 * InjectionScope::eventPeriodMillis + 1) / 2;
        double VelocityTravelTime(const SwipeInfo& swipe) {
            const double distance = (swipe.end - swipe.start).GetDistance();
            if (!std::isfinite(distance) || !std::isfinite(swipe.endVelocity) || swipe.endVelocity < 0 ||
                (distance == 0 && swipe.endVelocity != 0))
                throw std::invalid_argument("Invalid swipe endpoints or end velocity");
            return swipe.endVelocity == 0 ? std::numeric_limits<double>::infinity() : 2000 * distance / swipe.endVelocity;
        }
        std::int64_t DefaultVelocityDuration(const SwipeInfo& swipe) {
            const double travel = VelocityTravelTime(swipe);
            if (travel > VelocityHorizon) return 200;
            if (travel < MinimumVelocityDuration) throw std::invalid_argument("Too little distance for the requested swipe velocity");
            return std::int64_t(travel);
        }
        InputCurve VelocityCurve(const SwipeInfo& swipe, std::int64_t duration) {
            const double travel = VelocityTravelTime(swipe);
            if (duration < MinimumVelocityDuration || travel < std::min(duration, VelocityHorizon))
                throw std::invalid_argument("Cannot fit the requested velocity in the swipe's distance and duration");
            const double d = std::min(double(duration), travel);
            // The component velocities share a direction, so fit one normalized quadratic.
            const double b = std::isfinite(travel) ? 2 / travel : 0;
            const double a = (b * d - 1) / (d * d);
            return [=](std::int64_t t) {
                const double dt = double(t - duration);
                if (dt <= -d) return swipe.start;
                if (t == duration) return swipe.end;
                return swipe.start + (swipe.end - swipe.start) * float(a * dt * dt + b * dt + 1);
            };
        }
        std::uint32_t PrintableKey(int key, std::uint32_t meta) {
            if (meta & (ui::kMetaCtrl | ui::kMetaAlt | ui::kMetaMeta)) return 0;
            const bool shift = (meta & ui::kMetaShift) != 0;
            if (key >= 29 && key <= 54) return ((meta & CapsMask) != 0) != shift ? 'A' + key - 29 : 'a' + key - 29;
            if (key >= 7 && key <= 16) return (shift ? ")!@#$%^&*(" : "0123456789")[key - 7];
            if (key >= 144 && key <= 153) return (meta & NumMask) ? '0' + key - 144 : 0;
            if (key == 55) return shift ? '<' : ',';
            if (key == 56) return shift ? '>' : '.';
            if (key >= 68 && key <= 76) return (shift ? "~_+{}|:\"?" : "`-=[]\\;'/")[key - 68];
            switch (key) {
                case ui::keys::Space: return ' ';
                case ui::keys::Enter: case ui::keys::NumpadEnter: return '\n';
                case ui::keys::Tab: return '\t';
                default: return 0;
            }
        }
    }

    namespace detail {
        // One batch per perform*Input block, with InputDispatcherState kept by the test window.
        class InputDispatcher {
        public:
            InputDispatcher(ComposeUiTest& test, ui::Rect visibleBounds, ui::Density density)
                : test(test), state(test.m_Input), bounds(visibleBounds), density(density), time(test.MainClock().CurrentTime()) {}

            bool IsKeyDown(int key) const { return std::ranges::find(state.keysDown, key) != state.keysDown.end(); }
            std::uint32_t MetaState() const {
                auto bit = [this](int key, std::uint32_t mask) { return IsKeyDown(key) ? mask : 0; };
                return (state.capsLock ? CapsMask : 0) | (state.numLock ? NumMask : 0) | (state.scrollLock ? ScrollMask : 0) |
                    bit(AltLeft, ui::kMetaAlt | 0x10) | bit(AltRight, ui::kMetaAlt | 0x20) |
                    bit(ShiftLeft, ui::kMetaShift | 0x40) | bit(ShiftRight, ui::kMetaShift | 0x80) |
                    bit(CtrlLeft, ui::kMetaCtrl | 0x2000) | bit(CtrlRight, ui::kMetaCtrl | 0x4000) |
                    bit(MetaLeft, ui::kMetaMeta | 0x20000) | bit(MetaRight, ui::kMetaMeta | 0x40000) | bit(FunctionKey, 0x8);
            }
            void ChangeLock(int key) {
                int* lock = key == CapsLock ? &state.capsLock : key == NumLock ? &state.numLock : key == ScrollLock ? &state.scrollLock : nullptr;
                if (lock) *lock = (*lock + 1) % 4; // Android keeps the lock on through the second down, off on its up.
            }
            void Advance(std::int64_t millis) {
                RequireDuration(millis);
                if (millis > std::numeric_limits<std::int64_t>::max() - time - 500)
                    throw std::invalid_argument("Input delay overflows the event clock");
                const auto end = time + millis;
                if (state.repeatKey) {
                    // Explicit advances of the main clock outside input do not inject key repeats.
                    if (state.repeatAt < time) state.repeatAt = time;
                    while (state.repeatAt <= end) {
                        time = state.repeatAt;
                        SendKey(*state.repeatKey, ui::KeyEventType::KeyDown, ++state.repeatCount);
                        state.repeatAt += 50;
                    }
                }
                time = end;
            }
            void SendKey(int key, ui::KeyEventType type, int repeat = 0) {
                const auto meta = MetaState();
                events.emplace_back(ui::KeyEvent{key, type, meta, PrintableKey(key, meta), repeat, time, false, true});
            }
            bool Inside(ui::Offset p) const {
                auto size = test.Owner().WindowSize();
                return ui::Rect{0, 0, float(size.width), float(size.height)}.Contains(p);
            }
            ui::Offset ToRoot(ui::Offset p) const { return p + ui::Offset{bounds.left, bounds.top}; }
            ui::Offset ToLocal(ui::Offset p) const { return p - ui::Offset{bounds.left, bounds.top}; }

            void SendCursor(Event type, ui::Offset scroll = {}, bool cancel = false, ui::Offset pan = {}, float scale = 1) {
                ui::RawPointerEvent event;
                event.type = type;
                event.uptimeMillis = time;
                event.buttons = state.buttons;
                event.metaState = MetaState();
                event.cancel = cancel;
                event.fromCursorDevice = true;
                if (type == Event::PanStart || type == Event::PanMove || type == Event::PanEnd)
                    event.classification = ui::TrackpadGestureTracker::TwoFingerSwipe;
                if (type == Event::ScaleStart || type == Event::ScaleChange || type == Event::ScaleEnd)
                    event.classification = ui::TrackpadGestureTracker::Pinch;
                const bool down = state.buttons != 0 && type != Event::Enter && type != Event::Exit;
                event.pointers.push_back({0, state.cursor, down, ui::PointerType::Mouse, scroll, pan, scale});
                events.emplace_back(std::move(event));
            }
            void Hover(bool enter) {
                state.cursorEntered = enter;
                SendCursor(enter ? Event::Enter : Event::Exit);
            }
            bool CursorGesture() const { return state.buttons || state.panning || state.scaling; }
            void UseCursor(bool trackpad) {
                if (!state.touches.positions.empty()) CancelContacts(false);
                if (state.trackpadCursor != trackpad && CursorGesture()) CancelCursor();
                state.trackpadCursor = trackpad;
            }
            void MoveCursor(ui::Offset root, bool trackpad) {
                UseCursor(trackpad);
                state.cursor = root;
                const bool inside = Inside(root);
                if (inside && !CursorGesture() && !state.cursorEntered) Hover(true);
                if (!inside && state.cursorEntered) Hover(false);
                if (inside || state.buttons) SendCursor(Event::Move);
            }
            void CancelCursor() {
                state.buttons = 0;
                state.panning = state.scaling = state.cursorEntered = false;
                SendCursor(Event::Unknown, {}, true);
            }
            void BeginTrackpadGesture() {
                UseCursor(true);
                if (state.buttons) {
                    state.buttons = 0;
                    SendCursor(Event::Release);
                    if (Inside(state.cursor)) Hover(true);
                }
                if (state.cursorEntered) Hover(false);
            }
            void EndTrackpadGesture(Event type) {
                if (Inside(state.cursor)) {
                    SendCursor(type);
                    Hover(true);
                }
            }
            ComposeUiTest::InputState::Contacts& Contacts(bool indirect) {
                return indirect ? state.indirect : state.touches;
            }
            void SendContacts(bool indirect, Event type, std::optional<int> changed = std::nullopt, bool cancel = false,
                              const std::vector<std::int64_t>& relativeTimes = {},
                              const std::vector<std::vector<ui::Offset>>& coordinates = {}) {
                auto& c = Contacts(indirect);
                auto history = [&](std::size_t pointer) {
                    std::vector<ui::HistoricalChange> samples;
                    samples.reserve(relativeTimes.size());
                    for (std::size_t i = 0; i < relativeTimes.size(); ++i) {
                        const auto p = indirect ? coordinates[pointer][i] : ToRoot(coordinates[pointer][i]);
                        samples.push_back({time + relativeTimes[i], p, {}, 1, p});
                    }
                    return samples;
                };
                if (indirect) {
                    using A = ui::RawIndirectPointerEvent::Action;
                    ui::RawIndirectPointerEvent event;
                    event.axis = state.indirectAxis;
                    event.uptimeMillis = time;
                    event.action = cancel ? A::Cancel : A::Move;
                    if (type == Event::Press) event.action = c.positions.size() == 1 ? A::Down : A::PointerDown;
                    if (type == Event::Release) event.action = c.positions.size() == 1 ? A::Up : A::PointerUp;
                    for (const auto& [id, p] : c.positions) {
                        if (id == changed) event.actionIndex = int(event.pointers.size());
                        event.pointers.push_back({id, p, 1, history(event.pointers.size())});
                    }
                    events.emplace_back(std::move(event));
                } else {
                    ui::RawPointerEvent event;
                    event.type = type;
                    event.uptimeMillis = time;
                    event.cancel = cancel;
                    for (const auto& [id, p] : c.positions) {
                        ui::RawPointer raw{id, p, !cancel && (type != Event::Release || changed != id), ui::PointerType::Touch, {}};
                        raw.historical = history(event.pointers.size());
                        event.pointers.push_back(std::move(raw));
                    }
                    events.emplace_back(std::move(event));
                }
                c.updatePending = false;
            }
            void CancelContacts(bool indirect) {
                SendContacts(indirect, Event::Unknown, std::nullopt, true);
                Contacts(indirect).positions.clear();
            }
            void SendRotary(float horizontal, float vertical) {
                events.emplace_back(ui::RotaryScrollEvent{vertical, horizontal, time, 0});
            }
            void Flush() {
                auto batch = std::exchange(events, {});
                for (const auto& event : batch) std::visit([this](const auto& e) {
                    test.MainClock().AdvanceTimeBy(e.uptimeMillis - test.MainClock().CurrentTime(), true);
                    using T = std::decay_t<decltype(e)>;
                    if constexpr (std::is_same_v<T, ui::KeyEvent>) (void)(test.Owner().DispatchInterceptedSoftKeyboardEvent(e) || test.Owner().DispatchKeyEvent(e));
                    else if constexpr (std::is_same_v<T, ui::RotaryScrollEvent>) test.Owner().DispatchRotaryEvent(e);
                    else if constexpr (std::is_same_v<T, ui::RawIndirectPointerEvent>) {
                        ui::IndirectPointerEvent indirect;
                        if (state.indirectAdapter.Convert(e, indirect)) test.Owner().DispatchIndirectPointerEvent(indirect);
                        else if (e.action == ui::RawIndirectPointerEvent::Action::Cancel) test.Owner().DispatchIndirectPointerCancel();
                    } else test.Owner().ProcessPointer(e);
                }, event);
                if (!batch.empty()) test.Pump();
            }
            template <class Scope>
            void Run(Scope& scope, const kiln::Function<void(Scope&)>& block) {
                std::exception_ptr failure;
                try { block(scope); } catch (...) { failure = std::current_exception(); }
                Flush();
                if (failure) std::rethrow_exception(failure);
                test.WaitForIdleImplicitly();
            }

            ComposeUiTest& test;
            ComposeUiTest::InputState& state;
            const ui::Rect bounds;
            const ui::Density density;
            std::int64_t time;

        private:
            std::vector<std::variant<ui::RawPointerEvent, ui::KeyEvent, ui::RotaryScrollEvent, ui::RawIndirectPointerEvent>> events;
        };
    }

    void InjectionScope::AdvanceEventTime(std::int64_t millis) { m_Dispatcher.Advance(millis); }
    ui::IntSize InjectionScope::VisibleSize() const {
        if (m_InputDevice) return *m_InputDevice;
        return {int(std::lround(m_Dispatcher.bounds.Width())), int(std::lround(m_Dispatcher.bounds.Height()))};
    }
    const ui::ViewConfiguration& InjectionScope::ViewConfiguration() const { return m_Dispatcher.test.Owner().Config(); }
    float InjectionScope::Density() const { return m_Dispatcher.density.density; }
    float InjectionScope::FontScale() const { return m_Dispatcher.density.fontScale; }

    // KeyInjectionScope.kt: changes to key state flush the queue so chords can mix with other inputs.
    void KeyInjectionScope::KeyDown(int key) {
        if (IsKeyDown(key)) throw std::invalid_argument("KeyDown: key is already down");
        if (!SentWithoutFocus(key) && !m_Dispatcher.test.Owner().FocusedRect())
            throw AssertionError("Cannot send key down event for " + std::to_string(key) +
                                 ", because nothing is focused. Key events go to the focused node, not to the node that "
                                 "PerformKeyInput is called on. Request focus first, for example with RequestFocus()");
        auto& state = m_Dispatcher.state;
        state.keysDown.push_back(key);
        state.repeatKey = key;
        state.repeatAt = m_Dispatcher.time + 500;
        state.repeatCount = 0;
        m_Dispatcher.ChangeLock(key);
        m_Dispatcher.SendKey(key, ui::KeyEventType::KeyDown);
        m_Dispatcher.Flush();
    }
    void KeyInjectionScope::KeyUp(int key) {
        if (!IsKeyDown(key)) throw std::invalid_argument("KeyUp: key is not down");
        auto& state = m_Dispatcher.state;
        std::erase(state.keysDown, key);
        if (state.repeatKey == key) state.repeatKey.reset();
        m_Dispatcher.ChangeLock(key);
        m_Dispatcher.SendKey(key, ui::KeyEventType::KeyUp);
        m_Dispatcher.Flush();
    }
    bool KeyInjectionScope::IsKeyDown(int key) const { return m_Dispatcher.IsKeyDown(key); }
    bool KeyInjectionScope::IsCapsLockOn() const { return m_Dispatcher.state.capsLock != 0; }
    bool KeyInjectionScope::IsNumLockOn() const { return m_Dispatcher.state.numLock != 0; }
    bool KeyInjectionScope::IsScrollLockOn() const { return m_Dispatcher.state.scrollLock != 0; }
    bool KeyInjectionScope::IsCtrlDown() const { return IsKeyDown(CtrlLeft) || IsKeyDown(CtrlRight); }
    bool KeyInjectionScope::IsAltDown() const { return IsKeyDown(AltLeft) || IsKeyDown(AltRight); }
    bool KeyInjectionScope::IsMetaDown() const { return IsKeyDown(MetaLeft) || IsKeyDown(MetaRight); }
    bool KeyInjectionScope::IsShiftDown() const { return IsKeyDown(ShiftLeft) || IsKeyDown(ShiftRight); }
    bool KeyInjectionScope::IsFnDown() const { return IsKeyDown(FunctionKey); }
    void KeyInjectionScope::PressKey(int key, std::int64_t duration) {
        RequireDuration(duration);
        KeyDown(key);
        AdvanceEventTime(duration);
        KeyUp(key);
    }
    void KeyInjectionScope::WithKeyDown(int key, const kiln::Function<void(KeyInjectionScope&)>& block) { WithKeysDown({key}, block); }
    void KeyInjectionScope::WithKeysDown(const std::vector<int>& keys, const kiln::Function<void(KeyInjectionScope&)>& block) {
        for (std::size_t i = 0; i < keys.size(); ++i)
            if (IsKeyDown(keys[i]) || std::find(keys.begin(), keys.begin() + i, keys[i]) != keys.begin() + i)
                throw std::invalid_argument("WithKeysDown: keys must be distinct and not already down");
        for (int key : keys) KeyDown(key);
        auto release = [&] { for (int key : keys) KeyUp(key); };
        try { block(*this); } catch (...) { release(); throw; }
        release();
    }
    void KeyInjectionScope::WithKeyToggled(int key, const kiln::Function<void(KeyInjectionScope&)>& block) { WithKeysToggled({key}, block); }
    void KeyInjectionScope::WithKeysToggled(const std::vector<int>& keys, const kiln::Function<void(KeyInjectionScope&)>& block) {
        auto press = [&] {
            for (std::size_t i = 0; i < keys.size(); ++i) {
                if (i) AdvanceEventTime(50);
                PressKey(keys[i]);
            }
        };
        press();
        try { block(*this); } catch (...) { press(); throw; }
        press();
    }

    ui::Offset CursorInjectionScope::CurrentPosition() const { return m_Dispatcher.ToLocal(m_Dispatcher.state.cursor); }
    void CursorInjectionScope::UpdatePointerTo(ui::Offset p) { m_Dispatcher.state.cursor = m_Dispatcher.ToRoot(p); }
    void CursorInjectionScope::MoveTo(ui::Offset p, std::int64_t delay) {
        AdvanceEventTime(delay);
        m_Dispatcher.MoveCursor(m_Dispatcher.ToRoot(p), m_Trackpad);
    }
    void CursorInjectionScope::Press(MouseButton button) {
        auto& d = m_Dispatcher;
        auto& s = d.state;
        const auto bit = std::uint32_t(button);
        if ((s.trackpadCursor == m_Trackpad && (s.buttons & bit)) || !std::has_single_bit(bit))
            throw std::invalid_argument("Press: expected a single button that is not down");
        if ((!s.buttons || s.trackpadCursor != m_Trackpad) && !d.Inside(s.cursor))
            throw std::invalid_argument("Press: cursor is outside the root");
        d.UseCursor(m_Trackpad);
        if (s.panning || s.scaling) d.CancelCursor();
        const bool first = !s.buttons;
        s.buttons |= bit;
        if (s.cursorEntered) d.Hover(false);
        d.SendCursor(first ? Event::Press : Event::Move);
    }
    void CursorInjectionScope::Release(MouseButton button) {
        auto& d = m_Dispatcher;
        auto& s = d.state;
        const auto bit = std::uint32_t(button);
        if (s.trackpadCursor != m_Trackpad || !(s.buttons & bit) || !std::has_single_bit(bit))
            throw std::invalid_argument("Release: cursor button is not down");
        s.buttons &= ~bit;
        d.SendCursor(s.buttons ? Event::Move : Event::Release);
        if (!s.buttons && d.Inside(s.cursor)) { d.Hover(true); d.SendCursor(Event::Move); }
    }
    void CursorInjectionScope::Cancel(std::int64_t delay) {
        if (m_Dispatcher.state.trackpadCursor != m_Trackpad || !m_Dispatcher.CursorGesture())
            throw std::invalid_argument("Cancel: no active cursor gesture on this device");
        AdvanceEventTime(delay);
        m_Dispatcher.CancelCursor();
    }
    void CursorInjectionScope::Enter(std::optional<ui::Offset> p, std::int64_t delay) {
        auto& d = m_Dispatcher;
        const auto root = p ? d.ToRoot(*p) : d.state.cursor;
        if (d.state.cursorEntered || d.CursorGesture() || !d.Inside(root))
            throw std::invalid_argument("Enter: cannot start cursor hover here");
        AdvanceEventTime(delay);
        d.UseCursor(m_Trackpad);
        d.state.cursor = root;
        d.Hover(true);
    }
    void CursorInjectionScope::Exit(std::optional<ui::Offset> p, std::int64_t delay) {
        if (!m_Dispatcher.state.cursorEntered || m_Dispatcher.state.trackpadCursor != m_Trackpad)
            throw std::invalid_argument("Exit: cursor is not hovering on this device");
        AdvanceEventTime(delay);
        if (p) UpdatePointerTo(*p);
        m_Dispatcher.Hover(false);
    }
    void MouseInjectionScope::Scroll(float delta, ScrollWheel wheel) {
        Scroll(wheel == ScrollWheel::Vertical ? ui::Offset{0, delta} : ui::Offset{delta, 0});
    }
    void MouseInjectionScope::Scroll(ui::Offset delta) {
        auto& d = m_Dispatcher;
        d.MoveCursor(d.state.cursor, false);
        // The Android dispatcher inverts the vertical axis going into MotionEvent; the owner
        // bridge inverts both axes coming out, so horizontal wheel input ends up negated.
        if (d.Inside(d.state.cursor)) d.SendCursor(Event::Scroll, {-delta.x, delta.y});
    }
    void CursorInjectionScope::Click(std::optional<ui::Offset> p, MouseButton button) {
        if (!p || p->Specified()) UpdatePointerTo(p.value_or(Center()));
        Press(button);
        if (!m_Trackpad) AdvanceEventTime(60);
        Release(button);
    }
    void CursorInjectionScope::DoubleClick(std::optional<ui::Offset> p, MouseButton button) {
        Click(p, button);
        AdvanceEventTime(DoubleTapDelay(ViewConfiguration()));
        Click(p, button);
    }
    void CursorInjectionScope::TripleClick(std::optional<ui::Offset> p, MouseButton button) {
        DoubleClick(p, button);
        AdvanceEventTime(DoubleTapDelay(ViewConfiguration()));
        Click(p, button);
    }
    void CursorInjectionScope::LongClick(std::optional<ui::Offset> p, MouseButton button) {
        if (!p || p->Specified()) UpdatePointerTo(p.value_or(Center()));
        Press(button);
        AdvanceEventTime(ViewConfiguration().longPressTimeoutMillis + 100);
        Release(button);
    }
    void CursorInjectionScope::AnimateMoveTo(ui::Offset end, std::int64_t duration) {
        const auto start = CurrentPosition();
        AnimateMoveAlong([=](auto t) { return start + (end - start) * (float(t) / float(duration)); }, duration);
    }
    void CursorInjectionScope::AnimateMoveAlong(const kiln::Function<ui::Offset(std::int64_t)>& curve, std::int64_t duration) {
        if (duration <= 0) throw std::invalid_argument("AnimateMoveAlong: duration must be positive");
        const auto start = curve(0);
        if (start != CurrentPosition()) MoveTo(start, 0);
        Sample(duration, [&](auto t, auto delay, float) { MoveTo(curve(t), delay); });
    }
    void CursorInjectionScope::DragAndDrop(ui::Offset start, ui::Offset end, MouseButton button, std::int64_t duration) {
        if (duration <= 0) throw std::invalid_argument("DragAndDrop: duration must be positive");
        UpdatePointerTo(start);
        Press(button);
        AnimateMoveTo(end, duration);
        Release(button);
    }
    void MouseInjectionScope::SmoothScroll(float amount, std::int64_t duration, ScrollWheel wheel) {
        RequireDuration(duration);
        float previous = 0;
        Sample(duration, [&](auto, auto delay, float fraction) {
            AdvanceEventTime(delay);
            const float value = amount * fraction;
            Scroll(value - previous, wheel);
            previous = value;
        });
    }

    void TrackpadInjectionScope::PanStart() {
        auto& d = m_Dispatcher;
        if (d.state.panning || d.state.scaling) throw std::invalid_argument("PanStart: a trackpad gesture is already in progress");
        d.BeginTrackpadGesture();
        d.state.panning = true;
        if (d.Inside(d.state.cursor)) d.SendCursor(Event::PanStart);
    }
    void TrackpadInjectionScope::PanMoveBy(ui::Offset delta, std::int64_t delay) {
        auto& d = m_Dispatcher;
        if (!d.state.panning) throw std::invalid_argument("PanMoveBy: no pan is in progress");
        AdvanceEventTime(delay);
        if (d.Inside(d.state.cursor)) d.SendCursor(Event::PanMove, {}, false, delta);
    }
    void TrackpadInjectionScope::PanEnd(std::int64_t delay) {
        auto& d = m_Dispatcher;
        if (!d.state.panning) throw std::invalid_argument("PanEnd: no pan is in progress");
        AdvanceEventTime(delay);
        d.state.panning = false;
        d.EndTrackpadGesture(Event::PanEnd);
    }
    void TrackpadInjectionScope::Pan(ui::Offset delta) {
        PanStart();
        PanMoveBy(delta);
        PanEnd();
    }
    void TrackpadInjectionScope::Pan(const InputCurve& curve, std::int64_t duration, const std::vector<std::int64_t>& keyTimes) {
        ValidatePath(duration, keyTimes);
        PanStart();
        ui::Offset previous;
        SamplePath(duration, keyTimes, [&](auto t, auto delay) {
            const auto value = curve(t);
            PanMoveBy(value - previous, delay);
            previous = value;
        });
        PanEnd(0);
    }
    void TrackpadInjectionScope::PanWithVelocity(ui::Offset offset, float velocity, std::optional<std::int64_t> duration) {
        const SwipeInfo swipe{{}, offset, velocity};
        const auto length = duration ? *duration : DefaultVelocityDuration(swipe);
        Pan(VelocityCurve(swipe, length), length);
    }
    void TrackpadInjectionScope::ScaleStart() {
        auto& d = m_Dispatcher;
        if (d.state.panning || d.state.scaling) throw std::invalid_argument("ScaleStart: a trackpad gesture is already in progress");
        d.BeginTrackpadGesture();
        d.state.scaling = true;
        if (d.Inside(d.state.cursor)) d.SendCursor(Event::ScaleStart);
    }
    void TrackpadInjectionScope::ScaleChangeBy(float factor, std::int64_t delay) {
        auto& d = m_Dispatcher;
        if (!d.state.scaling) throw std::invalid_argument("ScaleChangeBy: no scale gesture is in progress");
        if (!(factor > 0) || !std::isfinite(factor)) throw std::invalid_argument("ScaleChangeBy: scale must be positive and finite");
        AdvanceEventTime(delay);
        if (d.Inside(d.state.cursor)) d.SendCursor(Event::ScaleChange, {}, false, {}, factor);
    }
    void TrackpadInjectionScope::ScaleEnd(std::int64_t delay) {
        auto& d = m_Dispatcher;
        if (!d.state.scaling) throw std::invalid_argument("ScaleEnd: no scale gesture is in progress");
        AdvanceEventTime(delay);
        d.state.scaling = false;
        d.EndTrackpadGesture(Event::ScaleEnd);
    }
    void TrackpadInjectionScope::Scale(float factor) {
        if (!(factor > 0) || !std::isfinite(factor)) throw std::invalid_argument("Scale: scale must be positive and finite");
        ScaleStart();
        ScaleChangeBy(factor);
        ScaleEnd();
    }

    ContactInjectionScope::ContactInjectionScope(detail::InputDispatcher& dispatcher, std::optional<ui::IntSize> device,
                                                 ui::IndirectPointerEventPrimaryDirectionalMotionAxis axis)
        : InjectionScope(dispatcher, device), m_Axis(axis) {
        if (device && (device->width < 0 || device->height < 0)) throw std::invalid_argument("Negative indirect input device size");
    }
    void ContactInjectionScope::ValidatePosition(ui::Offset p) const {
        if (!IsIndirect()) return;
        constexpr float rounding = .01f;
        if (!(p.x >= -rounding && p.x <= Width() + rounding && p.y >= -rounding && p.y <= Height() + rounding))
            throw std::invalid_argument("Position is outside the indirect pointer device bounds");
    }
    std::optional<ui::Offset> ContactInjectionScope::CurrentPosition(int id) const {
        const auto& positions = m_Dispatcher.Contacts(IsIndirect()).positions;
        const auto it = positions.find(id);
        if (it == positions.end()) return std::nullopt;
        return IsIndirect() ? it->second : m_Dispatcher.ToLocal(it->second);
    }
    void ContactInjectionScope::Down(int id, ui::Offset p) {
        ValidatePosition(p);
        auto& d = m_Dispatcher;
        const bool indirect = IsIndirect();
        auto& contacts = d.Contacts(indirect);
        if (contacts.positions.contains(id)) throw std::invalid_argument("Down: pointer is already down");
        if (!d.Contacts(!indirect).positions.empty()) d.CancelContacts(!indirect);
        if (indirect) {
            if (contacts.positions.empty()) d.state.indirectAxis = m_Axis;
        } else {
            if (d.CursorGesture()) d.CancelCursor();
            else if (d.state.cursorEntered) d.Hover(false);
        }
        if (contacts.updatePending) d.SendContacts(indirect, Event::Move);
        contacts.positions.emplace(id, indirect ? p : d.ToRoot(p));
        d.SendContacts(indirect, Event::Press, id);
    }
    void ContactInjectionScope::UpdatePointerTo(int id, ui::Offset p) {
        ValidatePosition(p);
        auto& d = m_Dispatcher;
        auto& contacts = d.Contacts(IsIndirect());
        auto it = contacts.positions.find(id);
        if (it == contacts.positions.end()) throw std::invalid_argument("UpdatePointerTo: pointer is not down");
        it->second = IsIndirect() ? p : d.ToRoot(p);
        contacts.updatePending = true;
    }
    void ContactInjectionScope::UpdatePointerBy(int id, ui::Offset delta) {
        UpdatePointerTo(id, CurrentPosition(id).value_or(ui::Offset{}) + delta);
    }
    void ContactInjectionScope::MoveTo(int id, ui::Offset p, std::int64_t delay) {
        RequireDuration(delay);
        UpdatePointerTo(id, p);
        Move(delay);
    }
    void ContactInjectionScope::MoveBy(int id, ui::Offset p, std::int64_t delay) {
        RequireDuration(delay);
        UpdatePointerBy(id, p);
        Move(delay);
    }
    void ContactInjectionScope::Move(std::int64_t delay) {
        if (m_Dispatcher.Contacts(IsIndirect()).positions.empty()) throw std::invalid_argument("Move: no pointers are down");
        AdvanceEventTime(delay);
        m_Dispatcher.SendContacts(IsIndirect(), Event::Move);
    }
    void ContactInjectionScope::MoveWithHistory(const std::vector<std::int64_t>& times, const std::vector<ui::Offset>& coordinates,
                                              std::int64_t delay) {
        MoveWithHistoryMultiPointer(times, {coordinates}, delay);
    }
    void ContactInjectionScope::MoveWithHistoryMultiPointer(const std::vector<std::int64_t>& times,
                                                          const std::vector<std::vector<ui::Offset>>& coordinates,
                                                          std::int64_t delay) {
        auto& d = m_Dispatcher;
        RequireDuration(delay);
        const auto count = d.Contacts(IsIndirect()).positions.size();
        if (count == 0 || coordinates.size() != count ||
            !std::ranges::all_of(coordinates, [&](const auto& row) { return row.size() == times.size(); }))
            throw std::invalid_argument("History must have one coordinate per pointer for each time sample");
        if (!std::ranges::is_sorted(times) || (!times.empty() && (times.front() < -delay || times.back() >= 0)))
            throw std::invalid_argument("Historical times must be sorted and in [-delay, 0)");
        if (IsIndirect()) for (const auto& row : coordinates) for (auto p : row) ValidatePosition(p);
        AdvanceEventTime(delay);
        d.SendContacts(IsIndirect(), Event::Move, std::nullopt, false, times, coordinates);
    }
    void ContactInjectionScope::Up(int id) {
        auto& d = m_Dispatcher;
        auto& positions = d.Contacts(IsIndirect()).positions;
        if (!positions.contains(id)) throw std::invalid_argument("Up: pointer is not down");
        d.SendContacts(IsIndirect(), Event::Release, id);
        positions.erase(id);
    }
    void ContactInjectionScope::Cancel(std::int64_t delay) {
        if (m_Dispatcher.Contacts(IsIndirect()).positions.empty()) throw std::invalid_argument("Cancel: no pointers are down");
        AdvanceEventTime(delay);
        m_Dispatcher.CancelContacts(IsIndirect());
    }
    void ContactInjectionScope::Click(std::optional<ui::Offset> p) {
        Down(p.value_or(Center()));
        Move();
        Up();
    }
    void ContactInjectionScope::LongClick(std::optional<ui::Offset> p, std::int64_t duration) {
        if (duration == 0) duration = ViewConfiguration().longPressTimeoutMillis + 100;
        if (duration < ViewConfiguration().longPressTimeoutMillis) throw std::invalid_argument("LongClick: duration is below the long-press timeout");
        const auto position = p.value_or(Center());
        Swipe(position, position, duration);
    }
    void ContactInjectionScope::DoubleClick(std::optional<ui::Offset> p, std::optional<std::int64_t> delay) {
        const auto& config = ViewConfiguration();
        const auto between = delay.value_or(DoubleTapDelay(config));
        if (between < config.doubleTapMinTimeMillis || between >= config.doubleTapTimeoutMillis)
            throw std::invalid_argument("DoubleClick: delay is outside the double-tap window");
        Click(p);
        AdvanceEventTime(between);
        Click(p);
    }
    void ContactInjectionScope::Swipe(ui::Offset start, ui::Offset end, std::int64_t duration) {
        Swipe([=](auto t) { return t == duration ? end : start + (end - start) * (float(t) / float(duration)); }, duration);
    }
    void ContactInjectionScope::Swipe(InputCurve curve, std::int64_t duration, const std::vector<std::int64_t>& keyTimes) {
        MultiTouchSwipe({std::move(curve)}, duration, keyTimes);
    }
    void ContactInjectionScope::MultiTouchSwipe(const std::vector<InputCurve>& curves, std::int64_t duration,
                                              const std::vector<std::int64_t>& keyTimes) {
        ValidatePath(duration, keyTimes);
        if (curves.empty()) return;
        for (std::size_t id = 0; id < curves.size(); ++id)
            if (CurrentPosition(int(id))) throw std::invalid_argument("MultiTouchSwipe: a gesture pointer is already down");
        for (std::size_t id = 0; id < curves.size(); ++id) Down(int(id), curves[id](0));
        SamplePath(duration, keyTimes, [&](auto t, auto delay) {
            for (std::size_t id = 0; id < curves.size(); ++id) UpdatePointerTo(int(id), curves[id](t));
            Move(delay);
        });
        for (std::size_t id = 0; id < curves.size(); ++id) Up(int(id));
    }
    void ContactInjectionScope::SwipeWithVelocity(ui::Offset start, ui::Offset end, float velocity,
                                                std::optional<std::int64_t> duration) {
        MultiTouchSwipeWithVelocity({{start, end, velocity}}, duration);
    }
    void ContactInjectionScope::MultiTouchSwipeWithVelocity(const std::vector<SwipeInfo>& swipes,
                                                          std::optional<std::int64_t> duration,
                                                          const std::vector<std::int64_t>& keyTimes) {
        if (swipes.empty()) throw std::invalid_argument("MultiTouchSwipeWithVelocity: no swipes given");
        std::int64_t length = duration.value_or(0);
        if (!duration) for (auto& swipe : swipes) length = std::max(length, DefaultVelocityDuration(swipe));
        std::vector<InputCurve> curves;
        curves.reserve(swipes.size());
        for (auto& swipe : swipes) curves.push_back(VelocityCurve(swipe, length));
        MultiTouchSwipe(curves, length, keyTimes);
    }
    void ContactInjectionScope::Pinch(ui::Offset start0, ui::Offset end0, ui::Offset start1, ui::Offset end1, std::int64_t duration) {
        auto between = [duration](ui::Offset start, ui::Offset end) -> InputCurve {
            return [=](auto t) { return t == duration ? end : start + (end - start) * (float(t) / float(duration)); };
        };
        MultiTouchSwipe({between(start0, end0), between(start1, end1)}, duration);
    }
    void ContactInjectionScope::SwipeUp() { Swipe(BottomCenter(), TopCenter()); }
    void ContactInjectionScope::SwipeDown() { Swipe(TopCenter(), BottomCenter()); }
    void ContactInjectionScope::SwipeLeft() { Swipe(CenterRight(), CenterLeft()); }
    void ContactInjectionScope::SwipeRight() { Swipe(CenterLeft(), CenterRight()); }

    void RotaryInjectionScope::RotateToScrollHorizontally(float pixels) { m_Dispatcher.SendRotary(pixels, 0); }
    void RotaryInjectionScope::RotateToScrollVertically(float pixels) { m_Dispatcher.SendRotary(0, pixels); }

    template <class Scope>
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformInput(const kiln::Function<void(Scope&)>& block, const char* error) {
        const auto node = FetchSemanticsNode(error);
        auto& owner = m_Test->Owner();
        const auto* layout = node.id == -1 ? &owner.WindowRoot() : owner.FindBySemanticsId(node.id);
        detail::InputDispatcher dispatcher(*m_Test, node.boundsInRoot, layout ? layout->NodeDensity() : owner.GetDensity());
        Scope scope(dispatcher);
        dispatcher.Run(scope, block);
        return *this;
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformTouchInput(const kiln::Function<void(TouchInjectionScope&)>& block) {
        return PerformInput(block, "Failed to inject touch input.");
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformKeyInput(const kiln::Function<void(KeyInjectionScope&)>& block) {
        return PerformInput(block, "Failed to inject key input.");
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformMouseInput(const kiln::Function<void(MouseInjectionScope&)>& block) {
        return PerformInput(block, "Failed to inject mouse input.");
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformTrackpadInput(const kiln::Function<void(TrackpadInjectionScope&)>& block) {
        return PerformInput(block, "Failed to inject trackpad input.");
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformRotaryScrollInput(const kiln::Function<void(RotaryInjectionScope&)>& block) {
        return PerformInput(block, "Failed to inject rotary input.");
    }
    SemanticsNodeInteraction& SemanticsNodeInteraction::PerformMultiModalInput(const kiln::Function<void(MultiModalInjectionScope&)>& block) {
        return PerformInput(block, "Failed to inject multimodal input.");
    }
    void ComposeUiTest::SendIndirectPointerInput(ui::IndirectPointerEventPrimaryDirectionalMotionAxis axis, ui::IntSize size,
                                                 const kiln::Function<void(IndirectPointerInjectionScope&)>& block) {
        WaitForIdleImplicitly();
        if (!m_Owner.ActiveFocus() || !m_Owner.IsWindowFocused()) throw AssertionError("No focused nodes within a focused window!");
        detail::InputDispatcher dispatcher(*this, {}, m_Owner.GetDensity());
        IndirectPointerInjectionScope scope(dispatcher, axis, size);
        dispatcher.Run(scope, block);
    }

    bool SemanticsNodeInteraction::PerformKeyPress(const ui::KeyEvent& event) {
        FetchSemanticsNode("Failed to send key " + std::to_string(event.keyCode) + ".");
        const bool handled = m_Test->Owner().DispatchInterceptedSoftKeyboardEvent(event) || m_Test->Owner().DispatchKeyEvent(event);
        m_Test->WaitForIdleImplicitly();
        return handled;
    }
}
