#pragma once

#include "kiln/ui/Geometry.h"
#include "kiln/ui/IndirectPointer.h"
#include "kiln/ui/Pointer.h"
#include <kiln/Function.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace kiln::test {
    namespace detail { class InputDispatcher; }

    // Injection coordinates are relative to the visible bounds of the selected node, in px.
    // Keyboard events still go to the focused component. Input held at the end of a block
    // stays held until released by a later block on the same test window.
    class InjectionScope {
    public:
        static constexpr std::int64_t eventPeriodMillis = 16;
        void AdvanceEventTime(std::int64_t millis = eventPeriodMillis);
        ui::IntSize VisibleSize() const;
        const ui::ViewConfiguration& ViewConfiguration() const;
        float Density() const;
        float FontScale() const;
        float Width() const { return float(VisibleSize().width); }
        float Height() const { return float(VisibleSize().height); }
        float Left() const { return 0; }
        float Top() const { return 0; }
        float Right() const { return Width() > 0 ? Width() - 1 : 0; }
        float Bottom() const { return Height() > 0 ? Height() - 1 : 0; }
        float CenterX() const { return Width() / 2; }
        float CenterY() const { return Height() / 2; }
        ui::Offset TopLeft() const { return { Left(), Top() }; }
        ui::Offset TopCenter() const { return { CenterX(), Top() }; }
        ui::Offset TopRight() const { return { Right(), Top() }; }
        ui::Offset CenterLeft() const { return { Left(), CenterY() }; }
        ui::Offset Center() const { return { CenterX(), CenterY() }; }
        ui::Offset CenterRight() const { return { Right(), CenterY() }; }
        ui::Offset BottomLeft() const { return { Left(), Bottom() }; }
        ui::Offset BottomCenter() const { return { CenterX(), Bottom() }; }
        ui::Offset BottomRight() const { return { Right(), Bottom() }; }
        ui::Offset PercentOffset(float x = 0, float y = 0) const { return { x * Width(), y * Height() }; }

        InjectionScope(const InjectionScope&) = delete;
        InjectionScope& operator=(const InjectionScope&) = delete;

    protected:
        explicit InjectionScope(detail::InputDispatcher& dispatcher, std::optional<ui::IntSize> inputDevice = std::nullopt)
            : m_Dispatcher(dispatcher), m_InputDevice(inputDevice) {}
        detail::InputDispatcher& m_Dispatcher;
        const std::optional<ui::IntSize> m_InputDevice;
    };

    class KeyInjectionScope : public InjectionScope {
    public:
        // Keys use Android KEYCODE_* values (see also ui::keys). Printable character lookup
        // uses a deterministic US keyboard; use PerformTextInput for locale-independent text.
        void KeyDown(int key);
        void KeyUp(int key);
        bool IsKeyDown(int key) const;
        bool IsCapsLockOn() const;
        bool IsNumLockOn() const;
        bool IsScrollLockOn() const;
        bool IsCtrlDown() const;
        bool IsAltDown() const;
        bool IsMetaDown() const;
        bool IsShiftDown() const;
        bool IsFnDown() const;
        void PressKey(int key, std::int64_t pressDurationMillis = 50);
        void WithKeyDown(int key, const kiln::Function<void(KeyInjectionScope&)>& block);
        void WithKeysDown(const std::vector<int>& keys, const kiln::Function<void(KeyInjectionScope&)>& block);
        void WithKeyToggled(int key, const kiln::Function<void(KeyInjectionScope&)>& block);
        void WithKeysToggled(const std::vector<int>& keys, const kiln::Function<void(KeyInjectionScope&)>& block);

    private:
        friend class SemanticsNodeInteraction;
        friend class MultiModalInjectionScope;
        using InjectionScope::InjectionScope;
    };

    enum class MouseButton : std::uint32_t {
        Primary = ui::PointerButtons::Primary, Secondary = ui::PointerButtons::Secondary,
        Tertiary = ui::PointerButtons::Tertiary, Back = ui::PointerButtons::Back, Forward = ui::PointerButtons::Forward,
    };
    using TrackpadButton = MouseButton; // the same platform button bits
    enum class ScrollWheel { Horizontal = 0, Vertical = 1 };

    // Mouse and trackpad share the cursor, hover and button machinery.
    class CursorInjectionScope : public InjectionScope {
    public:
        ui::Offset CurrentPosition() const;
        void UpdatePointerTo(ui::Offset position);
        void UpdatePointerBy(ui::Offset delta) { UpdatePointerTo(CurrentPosition() + delta); }
        void MoveTo(ui::Offset position, std::int64_t delayMillis = eventPeriodMillis);
        void MoveBy(ui::Offset delta, std::int64_t delayMillis = eventPeriodMillis) { MoveTo(CurrentPosition() + delta, delayMillis); }
        void Press(MouseButton button = MouseButton::Primary);
        void Release(MouseButton button = MouseButton::Primary);
        void Cancel(std::int64_t delayMillis = eventPeriodMillis);
        void Enter(std::optional<ui::Offset> position = std::nullopt, std::int64_t delayMillis = eventPeriodMillis);
        void Exit(std::optional<ui::Offset> position = std::nullopt, std::int64_t delayMillis = eventPeriodMillis);

        void Click(std::optional<ui::Offset> position = std::nullopt, MouseButton button = MouseButton::Primary);
        void RightClick(std::optional<ui::Offset> position = std::nullopt) { Click(position, MouseButton::Secondary); }
        void DoubleClick(std::optional<ui::Offset> position = std::nullopt, MouseButton button = MouseButton::Primary);
        void TripleClick(std::optional<ui::Offset> position = std::nullopt, MouseButton button = MouseButton::Primary);
        void LongClick(std::optional<ui::Offset> position = std::nullopt, MouseButton button = MouseButton::Primary);
        void AnimateMoveTo(ui::Offset position, std::int64_t durationMillis = 300);
        void AnimateMoveBy(ui::Offset delta, std::int64_t durationMillis = 300) { AnimateMoveTo(CurrentPosition() + delta, durationMillis); }
        void AnimateMoveAlong(const kiln::Function<ui::Offset(std::int64_t)>& curve, std::int64_t durationMillis = 300);
        void DragAndDrop(ui::Offset start, ui::Offset end, MouseButton button = MouseButton::Primary, std::int64_t durationMillis = 300);

    protected:
        CursorInjectionScope(detail::InputDispatcher& dispatcher, bool trackpad) : InjectionScope(dispatcher), m_Trackpad(trackpad) {}
        const bool m_Trackpad;
    };

    class MouseInjectionScope : public CursorInjectionScope {
    public:
        void Scroll(float delta, ScrollWheel wheel = ScrollWheel::Vertical);
        void Scroll(ui::Offset delta);
        void SmoothScroll(float amount, std::int64_t durationMillis = 300, ScrollWheel wheel = ScrollWheel::Vertical);

    private:
        friend class SemanticsNodeInteraction;
        friend class MultiModalInjectionScope;
        explicit MouseInjectionScope(detail::InputDispatcher& dispatcher) : CursorInjectionScope(dispatcher, false) {}
    };

    using InputCurve = kiln::Function<ui::Offset(std::int64_t)>;

    class TrackpadInjectionScope : public CursorInjectionScope {
    public:
        void PanStart();
        void PanMoveBy(ui::Offset delta, std::int64_t delayMillis = eventPeriodMillis);
        void PanEnd(std::int64_t delayMillis = eventPeriodMillis);
        void Pan(ui::Offset delta);
        void Pan(const InputCurve& curve, std::int64_t durationMillis = 200, const std::vector<std::int64_t>& keyTimes = {});
        void PanWithVelocity(ui::Offset offset, float endVelocity, std::optional<std::int64_t> durationMillis = std::nullopt);
        void ScaleStart();
        void ScaleChangeBy(float scaleFactor, std::int64_t delayMillis = eventPeriodMillis);
        void ScaleEnd(std::int64_t delayMillis = eventPeriodMillis);
        void Scale(float scaleFactor);

    private:
        friend class SemanticsNodeInteraction;
        friend class MultiModalInjectionScope;
        explicit TrackpadInjectionScope(detail::InputDispatcher& dispatcher) : CursorInjectionScope(dispatcher, true) {}
    };

    struct SwipeInfo {
        ui::Offset start, end;
        float endVelocity = 0; // px/s
    };

    // The same contact gestures work with touch panels and indirect pointers. The latter
    // use device coordinates and deliver events to focus rather than hit testing a window.
    class ContactInjectionScope : public InjectionScope {
    public:
        std::optional<ui::Offset> CurrentPosition(int pointerId = 0) const;
        void Down(int pointerId, ui::Offset position);
        void Down(ui::Offset position) { Down(0, position); }
        void MoveTo(int pointerId, ui::Offset position, std::int64_t delayMillis = eventPeriodMillis);
        void MoveTo(ui::Offset position, std::int64_t delayMillis = eventPeriodMillis) { MoveTo(0, position, delayMillis); }
        void MoveBy(int pointerId, ui::Offset delta, std::int64_t delayMillis = eventPeriodMillis);
        void MoveBy(ui::Offset delta, std::int64_t delayMillis = eventPeriodMillis) { MoveBy(0, delta, delayMillis); }
        void UpdatePointerTo(int pointerId, ui::Offset position);
        void UpdatePointerTo(ui::Offset position) { UpdatePointerTo(0, position); }
        void UpdatePointerBy(int pointerId, ui::Offset delta);
        void UpdatePointerBy(ui::Offset delta) { UpdatePointerBy(0, delta); }
        void Move(std::int64_t delayMillis = eventPeriodMillis);
        // Times are relative to the new event, in [-delayMillis, 0). Coordinates are
        // local to this node, with one vector per active pointer in increasing id order.
        void MoveWithHistoryMultiPointer(const std::vector<std::int64_t>& relativeTimes,
                                         const std::vector<std::vector<ui::Offset>>& coordinates,
                                         std::int64_t delayMillis = eventPeriodMillis);
        void MoveWithHistory(const std::vector<std::int64_t>& relativeTimes, const std::vector<ui::Offset>& coordinates,
                             std::int64_t delayMillis = eventPeriodMillis);
        void Up(int pointerId = 0);
        void Cancel(std::int64_t delayMillis = eventPeriodMillis);

        void Click(std::optional<ui::Offset> position = std::nullopt);
        // durationMillis 0: the long-press timeout plus 100 ms.
        void LongClick(std::optional<ui::Offset> position = std::nullopt, std::int64_t durationMillis = 0);
        void DoubleClick(std::optional<ui::Offset> position = std::nullopt, std::optional<std::int64_t> delayMillis = std::nullopt);
        void Swipe(ui::Offset start, ui::Offset end, std::int64_t durationMillis = 200);
        void Swipe(InputCurve curve, std::int64_t durationMillis = 200, const std::vector<std::int64_t>& keyTimes = {});
        void MultiTouchSwipe(const std::vector<InputCurve>& curves, std::int64_t durationMillis = 200,
                             const std::vector<std::int64_t>& keyTimes = {});
        void SwipeWithVelocity(ui::Offset start, ui::Offset end, float endVelocity,
                               std::optional<std::int64_t> durationMillis = std::nullopt);
        void MultiTouchSwipeWithVelocity(const std::vector<SwipeInfo>& swipes,
                                         std::optional<std::int64_t> durationMillis = std::nullopt,
                                         const std::vector<std::int64_t>& keyTimes = {});
        void Pinch(ui::Offset start0, ui::Offset end0, ui::Offset start1, ui::Offset end1, std::int64_t durationMillis = 400);
        void SwipeUp();
        void SwipeDown();
        void SwipeLeft();
        void SwipeRight();

    protected:
        ContactInjectionScope(detail::InputDispatcher& dispatcher, std::optional<ui::IntSize> device = std::nullopt,
                              ui::IndirectPointerEventPrimaryDirectionalMotionAxis axis = {});
        const ui::IndirectPointerEventPrimaryDirectionalMotionAxis m_Axis;

    private:
        bool IsIndirect() const { return m_InputDevice.has_value(); }
        void ValidatePosition(ui::Offset position) const;
    };

    class TouchInjectionScope : public ContactInjectionScope {
    private:
        friend class SemanticsNodeInteraction;
        friend class MultiModalInjectionScope;
        explicit TouchInjectionScope(detail::InputDispatcher& dispatcher) : ContactInjectionScope(dispatcher) {}
    };

    class IndirectPointerInjectionScope : public ContactInjectionScope {
    public:
        ui::IntSize InputDeviceSize() const { return VisibleSize(); }
        ui::IndirectPointerEventPrimaryDirectionalMotionAxis IndirectPointerEventPrimaryDirectionalMotionAxis() const { return m_Axis; }

    private:
        friend class ComposeUiTest;
        friend class MultiModalInjectionScope;
        IndirectPointerInjectionScope(detail::InputDispatcher& dispatcher,
                                      ui::IndirectPointerEventPrimaryDirectionalMotionAxis axis, ui::IntSize size)
            : ContactInjectionScope(dispatcher, size, axis) {}
    };

    class RotaryInjectionScope : public InjectionScope {
    public:
        void RotateToScrollHorizontally(float horizontalScrollPixels);
        void RotateToScrollVertically(float verticalScrollPixels);

    private:
        friend class SemanticsNodeInteraction;
        friend class MultiModalInjectionScope;
        using InjectionScope::InjectionScope;
    };

    class MultiModalInjectionScope : public InjectionScope {
    public:
        void Touch(const kiln::Function<void(TouchInjectionScope&)>& block) { TouchInjectionScope scope(m_Dispatcher); block(scope); }
        void IndirectPointer(ui::IndirectPointerEventPrimaryDirectionalMotionAxis axis, ui::IntSize deviceSize,
                             const kiln::Function<void(IndirectPointerInjectionScope&)>& block) {
            IndirectPointerInjectionScope scope(m_Dispatcher, axis, deviceSize);
            block(scope);
        }
        void Key(const kiln::Function<void(KeyInjectionScope&)>& block) { KeyInjectionScope scope(m_Dispatcher); block(scope); }
        void Mouse(const kiln::Function<void(MouseInjectionScope&)>& block) { MouseInjectionScope scope(m_Dispatcher); block(scope); }
        void Trackpad(const kiln::Function<void(TrackpadInjectionScope&)>& block) { TrackpadInjectionScope scope(m_Dispatcher); block(scope); }
        void Rotary(const kiln::Function<void(RotaryInjectionScope&)>& block) { RotaryInjectionScope scope(m_Dispatcher); block(scope); }

    private:
        friend class SemanticsNodeInteraction;
        using InjectionScope::InjectionScope;
    };
}
