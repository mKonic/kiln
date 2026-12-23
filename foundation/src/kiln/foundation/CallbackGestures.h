#pragma once

// Gestures, drag and drop, semantics and predictive back as callbacks and values, for languages without coroutines: the
// C API, kiln++ and Rust are generated from these. They remember their callbacks, so the newest ones
// run without a gesture starting over; call them inside content. In C++ the pointerInput functions
// (Gestures.h) can do more.

#include <kiln/Function.h>

#include "kiln/foundation/Shapes.h"
#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/foundation/AnchoredDraggable.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Transformable.h"
#include "kiln/foundation/text/input/TextFieldBuffer.h"
#include "kiln/ui/Back.h"
#include "kiln/ui/Semantics.h"
#include "kiln/ui/VelocityTracker.h"

#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation {

    // detectTapGestures. Positions are px in the element.
    struct TapGestures {
        kiln::Function<void(Offset)> onPress;            // down
        kiln::Function<void(bool released)> onPressEnd;  // up (true), or the press became something else
        kiln::Function<void(Offset)> onTap;              // with onDoubleTap: once a second tap did not follow
        kiln::Function<void(Offset)> onDoubleTap;
        kiln::Function<void(Offset)> onLongPress;
    };
    Modifier DetectTaps(Modifier m, TapGestures gestures);

    // detectDragGestures: from the moment the finger has moved far enough to mean it.
    struct DragGestures {
        std::optional<Orientation> orientation;   // unset: any direction
        bool afterLongPress = false;              // only after a long press
        kiln::Function<void(Offset)> onDragStart;                       // where the finger is by then
        kiln::Function<void(Offset amount, Offset position)> onDrag;    // moved by, and is now at
        kiln::Function<void()> onDragEnd;
        kiln::Function<void()> onDragCancel;                            // someone else took it, or the system did
    };
    Modifier DetectDrags(Modifier m, DragGestures gestures);

    // detectTransformGestures: pan, zoom and turn with one or more fingers. panZoomLock: a gesture that
    // starts as a pan or zoom does not turn.
    struct TransformGesture {
        Offset centroid;            // the middle of the fingers, px
        Offset pan;                 // moved by, px
        float zoom = 1.f;           // times the size it had
        float rotation = 0.f;       // degrees turned
    };
    Modifier DetectTransforms(Modifier m, kiln::Function<void(const TransformGesture& change)> onGesture, bool panZoomLock = false);
    // rememberTransformableState, for the setting Transformable: `onTransformation` gets each change.
    TransformableState& RememberTransformable(kiln::Function<void(const TransformGesture& change)> onTransformation, rt::Key key = {});

    // How fast something moves, from where it was when: for a gesture of your own that ends in a fling.
    class VelocityMeter : public LongLived {
    public:
        VelocityMeter() = default;
        void AddPosition(std::int64_t uptimeMillis, Offset position) { m_T.AddPosition(uptimeMillis, position); }
        Offset PxPerSecond() const { return m_T.CalculateVelocity(); }
        void Reset() { m_T.Reset(); }        // before the next gesture
    private:
        ui::VelocityTracker m_T;
    };
    VelocityMeter& RememberVelocityMeter(rt::Key key = {});

    // Where a pointer was between two events: screens tell of a finger more often than frames are drawn.
    struct PointerMoment {
        std::int64_t uptimeMillis = 0;
        Offset position;            // px in the element
    };
    // One pointer (finger, mouse, pen) of an event.
    struct PointerSample {
        std::int64_t id = 0;
        ui::PointerType type = ui::PointerType::Touch;
        Offset position;            // px in the element
        Offset previousPosition;
        bool pressed = false;
        bool previousPressed = false;
        bool consumed = false;      // something else used it already
        float pressure = 1;
        std::int64_t uptimeMillis = 0;
        Offset scrollDelta;         // of a mouse wheel
        Offset windowPosition;      // px in the window: does not shift when the element moves
        std::int64_t previousUptimeMillis = 0;
        Offset panDelta;            // two fingers on a trackpad
        float zoom = 1;             // a pinch on a trackpad
        ui::IndirectPointerEventPrimaryDirectionalMotionAxis padAxis = ui::IndirectPointerEventPrimaryDirectionalMotionAxis::None;   // along which a touch pad beside the screen is long
        std::vector<PointerMoment> history;     // since the event before, the oldest first
    };
    // Every pointer event the element gets. `onEvent` returns whether it used the event: then nothing
    // else does.
    Modifier OnPointerEvents(Modifier m, kiln::Function<bool(ui::PointerEventType type, const std::vector<PointerSample>& pointers)> onEvent);

    // rememberScrollableState: something scrolled by hand; `consume` gets the distance and returns how
    // much of it was used. `consume` may change from one run to the next.
    ScrollableState& RememberScrollable(kiln::Function<float(float)> consume, rt::Key key = {});

    // --- Drag and drop ---------------------------------------------------------------------------

    struct DropEvent {
        Offset position;                     // px in the window
        std::vector<std::string> mimeTypes;
        std::string text;                    // what was dropped (onDrop only)
        std::vector<std::string> uris;       // readable until the app stops, when dropped from another app
        std::string label;                   // the source's (onDrop only)
        std::string note;                    // the source's, when it is in this app
        bool taken = false;                  // onEnded: something took it
    };
    struct DropTarget {
        std::vector<std::string> mimeTypes;  // what it takes ("text/plain", "image/*"); empty: anything
        kiln::Function<void(const DropEvent&)> onStarted;   // something it takes is being dragged
        kiln::Function<void(const DropEvent&)> onEntered;
        kiln::Function<void(const DropEvent&)> onMoved;
        kiln::Function<void(const DropEvent&)> onExited;
        kiln::Function<void(const DropEvent&)> onEnded;
        kiln::Function<bool(const DropEvent&)> onDrop;      // whether it took it
    };
    Modifier DropsInto(Modifier m, DropTarget target);

    struct DragSource {
        std::string text;
        std::vector<std::string> uris;
        std::string label;                   // for screen readers
        std::string note;                    // for the places in this app it is dragged to: which item it is
        bool otherApps = false;              // may be dropped into other apps (which may read `uris`)
    };
    // Dragged with a long press; `data` says what, when it starts. The element is its own picture.
    Modifier DragsOut(Modifier m, kiln::Function<DragSource()> data);

    // --- For screen readers and tests ----------------------------------------------------------------

    struct SemanticsAction {
        std::string label;
        kiln::Function<bool()> action;       // whether it did it
    };
    struct ProgressRange {
        float current = 0, start = 0, end = 1;
        int steps = 0;                       // places between the ends; 0: anywhere
        bool indeterminate = false;          // going on, nobody knows for how long
    };
    struct ListSize { int rows = -1, columns = -1; };
    struct ListPlace { int row = 0, rowSpan = 1, column = 0, columnSpan = 1; };
    struct ScrollRange {
        kiln::Function<float()> value, max;  // px
        bool reversed = false;
    };
    struct NamedValue { std::string name, value; };
    enum class FillKind : std::uint8_t { Text, Toggle, List, Date };
    struct FillValue {
        FillKind kind = FillKind::Text;
        std::string text;                    // the one of these its kind says
        bool on = false;
        int index = 0;
        std::int64_t dateMillis = 0;
    };
    // Modifier.semantics as values: what is set here is set on the element.
    struct SemanticsProperties {
        std::optional<std::string> contentDescription, stateDescription, paneTitle, error, hint, testTag;
        ui::Role role = ui::Role::None;
        bool heading = false;
        bool disabled = false;
        bool hidden = false;                 // not there for a screen reader
        std::optional<bool> selected;
        std::optional<int> toggleableState;  // 0 off, 1 on, 2 in between
        std::optional<ui::LiveRegionMode> liveRegion;   // changes are read out
        std::optional<float> traversalIndex;
        std::optional<bool> isTraversalGroup;
        std::optional<std::string> onClickLabel, onLongClickLabel;
        kiln::Function<bool()> onClick, onLongClick, onDismiss, onExpand, onCollapse;
        std::vector<SemanticsAction> customActions;
        bool mergeDescendants = false;       // one thing with all inside it
        bool clearDescendants = false;       // what is inside is not there (clearAndSetSemantics)

        // What it shows, for elements that draw their own.
        std::optional<std::string> text, editableText;
        std::optional<bool> isEditable;
        bool password = false;
        std::optional<int> maxTextLength;
        std::optional<TextRange> textSelection;
        std::optional<bool> focused;         // set: it can have the focus
        std::optional<ProgressRange> progress;
        std::vector<std::string> contentTypes;   // for autofill: "username", "postalCode"
        std::optional<bool> isSensitiveData;     // only for services that say they help people
        bool isDialog = false, isPopup = false;
        bool selectableGroup = false;        // one of the elements in it is selected
        // Lists: how many rows and columns (-1: not known), and which of them this one is.
        std::optional<ListSize> collection;
        std::optional<ListPlace> collectionItem;
        std::optional<ScrollRange> horizontalScroll, verticalScroll;
        // What can be done with it; each returns whether it did it.
        kiln::Function<bool()> onRequestFocus, onCopyText, onCutText, onPasteText, onImeAction;
        kiln::Function<bool()> onPageUp, onPageDown, onPageLeft, onPageRight;
        kiln::Function<bool(const std::string& text)> onSetText, onInsertText;
        kiln::Function<bool(int start, int end)> onSetSelection;
        kiln::Function<bool(float value)> onSetProgress;
        kiln::Function<bool(float x, float y)> onScrollBy;     // px, further into the content
        kiln::Function<bool(int index)> onScrollToIndex;
        std::optional<std::string> onDismissLabel, onExpandLabel, onCollapseLabel, onImeActionLabel;
        // Less common ones.
        bool isKey = false;                  // of a keyboard: typed when the finger lifts
        std::optional<bool> passwordHidden;  // dots are shown instead
        std::optional<bool> testTagsAsResourceId;       // for UI Automator, from here inwards
        std::optional<std::string> className;           // an Android view's, for screen readers
        std::optional<int> imeAction;        // Android's EditorInfo.IME_ACTION_ number
        std::optional<std::string> inputText;           // what was typed, before it is changed for showing
        std::optional<TextRange> textComposition;       // what the keyboard is still composing
        ShapePtr shape;                      // its outline
        std::optional<ui::Color> backgroundColor;
        // Another text in place of this one, a translation: onShowSubstitution(true) shows it.
        std::optional<std::string> substitution;
        std::optional<bool> substitutionShown;
        kiln::Function<bool(const std::string& text)> onSetSubstitution;
        kiln::Function<bool(bool show)> onShowSubstitution;
        kiln::Function<bool()> onClearSubstitution;
        // For autofill besides contentTypes: what it holds, and what to do with what it is given.
        std::optional<FillValue> fillValue;
        kiln::Function<bool(const FillValue& value)> onFill;
        // Values of an app's own, for its tests.
        std::vector<NamedValue> values;
    };
    Modifier SemanticsOf(Modifier m, SemanticsProperties properties);
    // The key of a NamedValue; its values are strings.
    KILN_INTERNAL const ui::SemanticsPropertyKey<std::string>& NamedSemanticsKey(const std::string& name);

    // --- Back --------------------------------------------------------------------------------------

    // PredictiveBackHandler: `onProgress` follows the finger, then onBack or onCancel ends it. The back
    // button calls onBack alone.
    void PredictiveBack(bool enabled, kiln::Function<void(ui::BackEvent)> onProgress, kiln::Function<void()> onBack, kiln::Function<void()> onCancel = {});

    // --- Anchored dragging ---------------------------------------------------------------------------

    // Where a value sits, px.
    struct DragAnchor {
        int value = 0;
        float position = 0;
    };
    // AnchoredDraggableState with numbers for values: something dragged between a few places.
    class AnchoredDrag {
    public:
        explicit AnchoredDrag(int initial, kiln::Function<bool(int)> confirm = {}) : m_State(initial, std::move(confirm)) {}
        // Unspecified (NaN) before there are anchors.
        float Offset() const { return m_State.Offset(); }
        int CurrentValue() const { return m_State.CurrentValue(); }
        int SettledValue() const { return m_State.SettledValue(); }
        int TargetValue() const { return m_State.TargetValue(); }
        bool IsAnimationRunning() const { return m_State.IsAnimationRunning(); }
        float LastVelocity() const { return m_State.LastVelocity(); }
        // How far it is from one place to another, 0 to 1.
        float Progress(int from, int to) const { return m_State.Progress(from, to); }
        // Unspecified (NaN) for a value without a place, and without places.
        float PositionOf(int value) const { return m_State.Anchors().PositionOf(value); }
        float MinPosition() const { return m_State.Anchors().MinPosition(); }
        float MaxPosition() const { return m_State.Anchors().MaxPosition(); }
        // The value of the nearest place; `otherwise` without places.
        int ClosestTo(float position, int otherwise = -1) const { return m_State.Anchors().ClosestAnchor(position).value_or(otherwise); }
        // Moves it, no further than its places: gives by how much.
        float MoveBy(float delta) { return m_State.DispatchRawDelta(delta); }
        // The places, once their sizes are known (onSizeChanged).
        void SetAnchors(const std::vector<DragAnchor>& anchors);
        rt::Task<> SnapTo(int target) { return m_State.SnapTo(target); }
        rt::Task<> AnimateTo(int target, anim::SpecPtr spec = {}) { return m_State.AnimateTo(target, spec ? std::move(spec) : anchored_draggable::SnapAnimationSpec()); }
        // Goes on with a velocity (px per second), and gives how much of it was used.
        rt::Task<float> FlingTo(int target, float velocity, anim::SpecPtr snap = {}, std::shared_ptr<const anim::DecaySpec> decay = {}) {
            return m_State.AnimateToWithDecay(target, velocity, snap ? std::move(snap) : anchored_draggable::SnapAnimationSpec(), decay ? std::move(decay) : anchored_draggable::DecayAnimationSpec());
        }
        // To the nearest place, or back when that is refused.
        rt::Task<> Settle(anim::SpecPtr spec = {}) { return m_State.Settle(spec ? std::move(spec) : anchored_draggable::SnapAnimationSpec()); }
        KILN_INTERNAL AnchoredDraggableState<int>& State() { return m_State; }
    private:
        AnchoredDraggableState<int> m_State;
    };
    // confirm: whether it may go to a value.
    AnchoredDrag& RememberAnchoredDrag(int initial, kiln::Function<bool(int value)> confirm = {}, rt::Key key = {});
    struct AnchoredDragOptions {
        bool enabled = true;
        std::optional<bool> reverseDirection;           // unset: for sideways drags where text runs from the right
        std::shared_ptr<MutableInteractionSource> interactionSource;
        std::shared_ptr<OverscrollEffect> overscroll;   // for what is dragged past the last place
        std::optional<bool> startDragImmediately;       // unset: while it moves by itself
        kiln::Function<float(float distance)> positionalThreshold;      // how far towards the next place is far enough; else half
        anim::SpecPtr snapAnimationSpec;
        std::optional<Dp> velocityThreshold;            // let go faster than this each second, it goes on however far it is; unset: 125 dp
        kiln::Function<float(float velocity)> changeVelocity;           // before it goes on when let go
        kiln::Function<void()> onSettled;               // it came to rest after it was let go
    };
    Modifier AnchoredDraggableBy(Modifier m, AnchoredDrag& state, Orientation orientation, const AnchoredDragOptions& options = {});

}
