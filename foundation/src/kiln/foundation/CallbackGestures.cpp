#include "kiln/foundation/CallbackGestures.h"

#include "kiln/foundation/Back.h"
#include "kiln/foundation/Scrollable2D.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/draganddrop/DragAndDrop.h"

#include <memory>
#include <utility>

namespace kiln::foundation {

    namespace {
        // The newest callbacks of this call, in a box the running gesture reads.
        template<typename T>
        std::shared_ptr<T> Latest(T value) {
            auto box = std::make_shared<T>();
            if (auto* c = rt::Composition::Current()) box = c->Remember<std::shared_ptr<T>>([&] { return box; });
            *box = std::move(value);
            return box;
        }
        // Calls the callback `f` finds in the newest ones, if it is there. A copy: the callback may
        // replace the box's.
        template<typename T, typename F, typename... A>
        auto Call(const std::shared_ptr<T>& box, F T::* f, A&&... args) {
            const auto fn = (*box).*f;
            using R = decltype(fn(std::forward<A>(args)...));
            if constexpr (std::is_void_v<R>) { if (fn) fn(std::forward<A>(args)...); }
            else return fn ? fn(std::forward<A>(args)...) : R{};
        }
    }

    Modifier DetectTaps(Modifier m, TapGestures gestures) {
        // Whether there is a double tap or a long press decides how long a tap waits: another gesture.
        const rt::Keys keys(std::string("taps"), bool(gestures.onTap), bool(gestures.onDoubleTap), bool(gestures.onLongPress));
        auto box = Latest(std::move(gestures));
        return PointerInput(std::move(m), keys, [box](PointerInputScope& s) {
            TapCallbacks cb;
            cb.onPress = [box](Offset at) { Call(box, &TapGestures::onPress, at); };
            cb.onPressEnd = [box](bool released) { Call(box, &TapGestures::onPressEnd, released); };
            if (box->onTap) cb.onTap = [box](Offset at) { Call(box, &TapGestures::onTap, at); };
            if (box->onDoubleTap) cb.onDoubleTap = [box](Offset at) { Call(box, &TapGestures::onDoubleTap, at); };
            if (box->onLongPress) cb.onLongPress = [box](Offset at) { Call(box, &TapGestures::onLongPress, at); };
            return DetectTapGestures(s, std::move(cb));
        });
    }

    Modifier DetectDrags(Modifier m, DragGestures gestures) {
        const rt::Keys keys(std::string("drags"), gestures.orientation ? int(*gestures.orientation) : -1, gestures.afterLongPress);
        auto box = Latest(std::move(gestures));
        return PointerInput(std::move(m), keys, [box](PointerInputScope& s) {
            DragCallbacks cb;
            cb.onDragStart = [box](const PointerInputChange& down, const PointerInputChange&, Offset) { Call(box, &DragGestures::onDragStart, down.position); };
            cb.onDrag = [box](const PointerInputChange& change, Offset amount) { Call(box, &DragGestures::onDrag, amount, change.position); };
            cb.onDragEnd = [box](const PointerInputChange&) { Call(box, &DragGestures::onDragEnd); };
            cb.onDragCancel = [box] { Call(box, &DragGestures::onDragCancel); };
            return box->afterLongPress ? DetectDragGesturesAfterLongPress(s, std::move(cb)) : DetectDragGestures(s, box->orientation, std::move(cb));
        });
    }

    Modifier DetectTransforms(Modifier m, kiln::Function<void(Offset, Offset, float, float)> onGesture, bool panZoomLock) {
        struct Gesture { kiln::Function<void(Offset, Offset, float, float)> run; };
        auto box = Latest(Gesture{ std::move(onGesture) });
        return PointerInput(std::move(m), rt::Keys(std::string("transforms"), panZoomLock), [box, panZoomLock](PointerInputScope& s) {
            return DetectTransformGestures(s, panZoomLock, [box](Offset centroid, Offset pan, float zoom, float rotation) {
                Call(box, &Gesture::run, centroid, pan, zoom, rotation);
            });
        });
    }

    namespace {
        struct EventCallback { kiln::Function<bool(ui::PointerEventType, const std::vector<PointerSample>&)> run; };
        rt::Task<> SendEvents(PointerInputScope& scope, std::shared_ptr<EventCallback> box) {
            for (;;) {
                auto e = co_await scope.AwaitPointerEvent();
                if (!e) continue;
                std::vector<PointerSample> pointers;
                pointers.reserve(e->changes.size());
                for (const auto& c : e->changes)
                    pointers.push_back({ c.id, c.type, c.position, c.previousPosition, c.pressed, c.previousPressed, c.IsConsumed(), c.pressure, c.uptimeMillis, c.scrollDelta });
                if (Call(box, &EventCallback::run, e->type, pointers))
                    for (auto& c : e->changes) c.Consume();
            }
        }
    }
    Modifier OnPointerEvents(Modifier m, kiln::Function<bool(ui::PointerEventType, const std::vector<PointerSample>&)> onEvent) {
        auto box = Latest(EventCallback{ std::move(onEvent) });
        return PointerInput(std::move(m), rt::Keys(std::string("events")), [box](PointerInputScope& s) { return SendEvents(s, box); });
    }

    ScrollableState& RememberScrollable(kiln::Function<float(float)> consume, rt::Key key) { return RememberScrollableState(std::move(consume), key); }

    // --- Drag and drop ---------------------------------------------------------------------------

    namespace {
        DropEvent ToDropEvent(const DragAndDropEvent& e) {
            DropEvent d;
            d.position = e.positionInRoot;
            d.mimeTypes = e.mimeTypes;
            if (e.clip) {
                for (const auto& item : e.clip->items) {
                    if (item.text) d.text += *item.text;
                    if (item.uri) d.uris.push_back(*item.uri);
                }
            }
            return d;
        }
        struct CallbackTarget final : ui::DragAndDropTarget {
            std::shared_ptr<DropTarget> box;
            bool OnDrop(const DragAndDropEvent& e) override {
                if (e.requestPermissions) e.requestPermissions();   // the uris of another app
                return Call(box, &DropTarget::onDrop, ToDropEvent(e));
            }
            void OnStarted(const DragAndDropEvent& e) override { Call(box, &DropTarget::onStarted, ToDropEvent(e)); }
            void OnEntered(const DragAndDropEvent& e) override { Call(box, &DropTarget::onEntered, ToDropEvent(e)); }
            void OnMoved(const DragAndDropEvent& e) override { Call(box, &DropTarget::onMoved, ToDropEvent(e)); }
            void OnExited(const DragAndDropEvent& e) override { Call(box, &DropTarget::onExited, ToDropEvent(e)); }
            void OnEnded(const DragAndDropEvent& e) override { Call(box, &DropTarget::onEnded, ToDropEvent(e)); }
        };
    }
    Modifier DropsInto(Modifier m, DropTarget target) {
        auto fresh = std::make_shared<CallbackTarget>();
        auto held = fresh;
        if (auto* c = rt::Composition::Current()) held = c->Remember<std::shared_ptr<CallbackTarget>>([&] { return fresh; });
        if (!held->box) held->box = std::make_shared<DropTarget>();
        *held->box = std::move(target);
        return DragAndDropTarget(std::move(m), [box = held->box](const DragAndDropEvent& e) {
            if (box->mimeTypes.empty()) return true;
            const ui::ClipMetadata offered{ {}, e.mimeTypes };
            for (const auto& type : box->mimeTypes)
                if (offered.HasMimeType(type)) return true;
            return false;
        }, held);
    }

    Modifier DragsOut(Modifier m, kiln::Function<DragSource()> data) {
        struct Source { kiln::Function<DragSource()> data; };
        auto box = Latest(Source{ std::move(data) });
        auto transfer = [box](Offset) -> std::optional<DragAndDropTransferData> {
            const DragSource s = Call(box, &Source::data);
            if (s.text.empty() && s.uris.empty()) return std::nullopt;
            DragAndDropTransferData t;
            if (!s.text.empty()) { t.clip.items.push_back({ s.text, std::nullopt, std::nullopt }); t.metadata.mimeTypes.push_back("text/plain"); }
            for (const auto& uri : s.uris) t.clip.items.push_back({ std::nullopt, std::nullopt, uri });
            if (!s.uris.empty()) t.metadata.mimeTypes.push_back("text/uri-list");
            t.metadata.label = s.label;
            t.clip.clipMetadata = t.metadata;
            // View.DRAG_FLAG_GLOBAL, and DRAG_FLAG_GLOBAL_URI_READ for what the uris name.
            if (s.otherApps) t.flags = 0x100 | (s.uris.empty() ? 0 : 0x1);
            return t;
        };
        return DragAndDropSource(std::move(m), std::move(transfer));
    }

    // --- For screen readers and tests ----------------------------------------------------------------

    Modifier SemanticsOf(Modifier m, SemanticsProperties p) {
        const bool clear = p.clearDescendants, merge = p.mergeDescendants;
        auto set = [p = std::move(p)](SemanticsConfiguration& c) {
            if (p.contentDescription) c.contentDescription = { *p.contentDescription };
            if (p.stateDescription) c.stateDescription = p.stateDescription;
            if (p.paneTitle) c.paneTitle = p.paneTitle;
            if (p.error) c.error = p.error;
            if (p.hint) c.hintText = p.hint;
            if (p.testTag) c.testTag = p.testTag;
            if (p.role != ui::Role::None) c.role = p.role;
            if (p.heading) c.heading = true;
            if (p.disabled) c.disabled = true;
            if (p.hidden) c.hideFromAccessibility = true;
            if (p.selected) c.selected = p.selected;
            if (p.toggleableState) c.toggleableState = p.toggleableState;
            if (p.liveRegion) c.liveRegion = p.liveRegion;
            if (p.traversalIndex) c.traversalIndex = p.traversalIndex;
            if (p.isTraversalGroup) c.isTraversalGroup = p.isTraversalGroup;
            if (p.onClickLabel) c.onClickLabel = p.onClickLabel;
            if (p.onLongClickLabel) c.onLongClickLabel = p.onLongClickLabel;
            if (p.onClick) c.onClick = p.onClick;
            if (p.onLongClick) c.onLongClick = p.onLongClick;
            if (p.onDismiss) c.dismiss = p.onDismiss;
            if (p.onExpand) c.expand = p.onExpand;
            if (p.onCollapse) c.collapse = p.onCollapse;
            for (const auto& a : p.customActions) c.customActions.push_back({ a.label, a.action });
        };
        return clear ? ClearAndSetSemantics(std::move(m), std::move(set)) : Semantics(std::move(m), std::move(set), merge);
    }

    // --- Back --------------------------------------------------------------------------------------

    namespace {
        struct BackCallbacks {
            kiln::Function<void(ui::BackEvent)> onProgress;
            kiln::Function<void()> onBack, onCancel;
        };
        rt::Task<> FollowBack(BackProgress& progress, std::shared_ptr<BackCallbacks> box) {
            struct Ended {      // the task goes away without having finished when the gesture is cancelled
                std::shared_ptr<BackCallbacks> box;
                bool done = false;
                ~Ended() { if (!done) Call(box, &BackCallbacks::onCancel); }
            } ended{ box };
            while (auto e = co_await progress.Next()) Call(box, &BackCallbacks::onProgress, *e);
            ended.done = true;
            Call(box, &BackCallbacks::onBack);
        }
    }
    void PredictiveBack(bool enabled, kiln::Function<void(ui::BackEvent)> onProgress, kiln::Function<void()> onBack, kiln::Function<void()> onCancel) {
        auto box = Latest(BackCallbacks{ std::move(onProgress), std::move(onBack), std::move(onCancel) });
        PredictiveBackHandler(enabled, [box](BackProgress& p) { return FollowBack(p, box); });
    }

    // --- Anchored dragging ---------------------------------------------------------------------------

    void AnchoredDrag::SetAnchors(const std::vector<DragAnchor>& anchors) {
        DraggableAnchors<int> a;
        for (const auto& [value, position] : anchors) a.At(value, position);
        m_State.UpdateAnchors(std::move(a));
    }
    AnchoredDrag& RememberAnchoredDrag(int initial, rt::Key key) { return rt::Composition::Current()->RememberNew<AnchoredDrag>({}, key, initial); }
    Modifier AnchoredDraggableBy(Modifier m, AnchoredDrag& state, Orientation orientation, bool enabled, bool reverseDirection) {
        AnchoredDraggableOptions o;
        o.enabled = enabled;
        if (reverseDirection) o.reverseDirection = true;
        return AnchoredDraggable(std::move(m), state.State(), orientation, std::move(o));
    }

}
