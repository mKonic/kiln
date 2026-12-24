#include "kiln/foundation/CallbackGestures.h"

#include "kiln/foundation/Back.h"
#include "kiln/foundation/CallbackLatest.h"
#include "kiln/foundation/Scrollable2D.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/draganddrop/DragAndDrop.h"

#include <map>
#include <memory>
#include <utility>

namespace kiln::foundation {

    using detail::Call;
    using detail::Latest;

    VelocityMeter& RememberVelocityMeter(rt::Key key) { return rt::Composition::Here().RememberNew<VelocityMeter>({}, key); }

    Modifier DetectTaps(Modifier m, TapGestures gestures) {
        // Whether there is a double tap or a long press decides how long a tap waits: another gesture.
        const rt::Keys keys(std::string("taps"), bool(gestures.onTap), bool(gestures.onDoubleTap), bool(gestures.onLongPress));
        auto box = std::make_shared<TapGestures>(std::move(gestures));
        return detail::PointerInputWithNewest(std::move(m), keys, box, [box](PointerInputScope& s) {
            TapCallbacks cb;
            // One task, as code around tryAwaitRelease is: a tap is told before the press's end is.
            cb.onPressScoped = [&s](PressGestureScope& press, Offset at) -> rt::Task<> {
                Call(detail::NewestOf<TapGestures>(s), &TapGestures::onPress, at);
                const bool released = co_await press.TryAwaitRelease();
                Call(detail::NewestOf<TapGestures>(s), &TapGestures::onPressEnd, released);
            };
            if (box->onTap) cb.onTap = [&s](Offset at) { Call(detail::NewestOf<TapGestures>(s), &TapGestures::onTap, at); };
            if (box->onDoubleTap) cb.onDoubleTap = [&s](Offset at) { Call(detail::NewestOf<TapGestures>(s), &TapGestures::onDoubleTap, at); };
            if (box->onLongPress) cb.onLongPress = [&s](Offset at) { Call(detail::NewestOf<TapGestures>(s), &TapGestures::onLongPress, at); };
            return DetectTapGestures(s, std::move(cb));
        });
    }

    Modifier DetectDrags(Modifier m, DragGestures gestures) {
        const rt::Keys keys(std::string("drags"), gestures.orientation ? int(*gestures.orientation) : -1, gestures.afterLongPress);
        auto box = std::make_shared<DragGestures>(std::move(gestures));
        return detail::PointerInputWithNewest(std::move(m), keys, box, [box](PointerInputScope& s) {
            DragCallbacks cb;
            cb.onDragStart = [&s](const PointerInputChange&, const PointerInputChange& moved, Offset) { Call(detail::NewestOf<DragGestures>(s), &DragGestures::onDragStart, moved.position); };
            cb.onDrag = [&s](const PointerInputChange& change, Offset amount) { Call(detail::NewestOf<DragGestures>(s), &DragGestures::onDrag, amount, change.position); };
            cb.onDragEnd = [&s](const PointerInputChange&) { Call(detail::NewestOf<DragGestures>(s), &DragGestures::onDragEnd); };
            cb.onDragCancel = [&s] { Call(detail::NewestOf<DragGestures>(s), &DragGestures::onDragCancel); };
            return box->afterLongPress ? DetectDragGesturesAfterLongPress(s, std::move(cb)) : DetectDragGestures(s, box->orientation, std::move(cb));
        });
    }

    Modifier DetectTransforms(Modifier m, kiln::Function<void(const TransformGesture&)> onGesture, bool panZoomLock) {
        struct Gesture { kiln::Function<void(const TransformGesture&)> run; };
        auto box = std::make_shared<Gesture>(std::move(onGesture));
        return detail::PointerInputWithNewest(std::move(m), rt::Keys(std::string("transforms"), panZoomLock), box, [panZoomLock](PointerInputScope& s) {
            return DetectTransformGestures(s, panZoomLock, [&s](Offset centroid, Offset pan, float zoom, float rotation) {
                Call(detail::NewestOf<Gesture>(s), &Gesture::run, TransformGesture{ centroid, pan, zoom, rotation });
            });
        });
    }
    TransformableState& RememberTransformable(kiln::Function<void(const TransformGesture&)> onTransformation, rt::Key key) {
        return RememberTransformableState([f = std::move(onTransformation)](Offset centroid, float zoom, Offset pan, float rotation) {
            if (f) f({ centroid, pan, zoom, rotation });
        }, key);
    }

    namespace {
        struct EventCallback { kiln::Function<bool(ui::PointerEventType, const std::vector<PointerSample>&)> run; };
        rt::Task<> SendEvents(PointerInputScope& scope) {
            for (;;) {
                auto e = co_await scope.AwaitPointerEvent();
                if (!e) continue;
                std::vector<PointerSample> pointers;
                pointers.reserve(e->changes.size());
                for (const auto& c : e->changes) {
                    pointers.push_back({ c.id, c.type, c.position, c.previousPosition, c.pressed, c.previousPressed, c.IsConsumed(), c.pressure, c.uptimeMillis, c.scrollDelta,
                                         c.originalEventPosition, c.previousUptimeMillis, c.panOffset, c.scaleFactor, {} });
                    for (const auto& h : c.historical) pointers.back().history.push_back({ h.uptimeMillis, h.position });
                }
                if (Call(detail::NewestOf<EventCallback>(scope), &EventCallback::run, e->type, pointers))
                    for (auto& c : e->changes) c.Consume();
            }
        }
    }
    Modifier OnPointerEvents(Modifier m, kiln::Function<bool(ui::PointerEventType, const std::vector<PointerSample>&)> onEvent) {
        return detail::PointerInputWithNewest(std::move(m), rt::Keys(std::string("events")), std::make_shared<EventCallback>(std::move(onEvent)),
                                              [](PointerInputScope& s) { return SendEvents(s); });
    }

    ScrollableState& RememberScrollable(kiln::Function<float(float)> consume, rt::Key key) { return RememberScrollableState(std::move(consume), key); }

    // --- Drag and drop ---------------------------------------------------------------------------

    namespace {
        struct DragNote { std::string text; };
        DropEvent ToDropEvent(const DragAndDropEvent& e) {
            DropEvent d;
            d.position = e.positionInRoot;
            d.mimeTypes = e.mimeTypes;
            if (e.metadata) d.label = e.metadata->label;
            if (e.localState) d.note = static_cast<const DragNote*>(e.localState.get())->text;
            d.taken = e.result;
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
            if (!s.note.empty()) t.localState = std::make_shared<DragNote>(s.note);
            // View.DRAG_FLAG_GLOBAL, and DRAG_FLAG_GLOBAL_URI_READ for what the uris name.
            if (s.otherApps) t.flags = 0x100 | (s.uris.empty() ? 0 : 0x1);
            return t;
        };
        return DragAndDropSource(std::move(m), std::move(transfer));
    }

    // --- For screen readers and tests ----------------------------------------------------------------

    const ui::SemanticsPropertyKey<std::string>& NamedSemanticsKey(const std::string& name) {
        // Kept for good: a key is its address.
        static auto& keys = *new std::map<std::string, ui::SemanticsPropertyKey<std::string>>();
        return keys.try_emplace(name, ui::SemanticsPropertyKey<std::string>{ name, {} }).first->second;
    }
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
            if (p.text) c.text = { *p.text };
            if (p.editableText) c.editableText = p.editableText;
            if (p.isEditable) c.isEditable = p.isEditable;
            if (p.password) c.password = true;
            if (p.maxTextLength) c.maxTextLength = p.maxTextLength;
            if (p.textSelection) c.textSelection = std::pair(p.textSelection->start, p.textSelection->end);
            if (p.focused) c.focused = p.focused;
            if (p.progress) c.progressBarRangeInfo = ui::ProgressBarRangeInfo{ p.progress->current, p.progress->start, p.progress->end, p.progress->steps, p.progress->indeterminate };
            if (!p.contentTypes.empty()) c.contentType = p.contentTypes;
            if (p.isSensitiveData) c.isSensitiveData = p.isSensitiveData;
            if (p.isDialog) c.isDialog = true;
            if (p.isPopup) c.isPopup = true;
            if (p.selectableGroup) c.selectableGroup = true;
            if (p.collection) c.collectionInfo = std::pair(p.collection->rows, p.collection->columns);
            if (p.collectionItem) c.collectionItemInfo = ui::CollectionItemInfo{ p.collectionItem->row, p.collectionItem->rowSpan, p.collectionItem->column, p.collectionItem->columnSpan };
            const auto range = [](const ScrollRange& r) { return ui::ScrollAxisRange{ r.value, r.max, r.reversed }; };
            if (p.horizontalScroll) c.horizontalScrollAxisRange = range(*p.horizontalScroll);
            if (p.verticalScroll) c.verticalScrollAxisRange = range(*p.verticalScroll);
            const auto set = [](auto& to, const auto& from) { if (from) to = from; };
            set(c.requestFocus, p.onRequestFocus);
            set(c.copyText, p.onCopyText);
            set(c.cutText, p.onCutText);
            set(c.pasteText, p.onPasteText);
            set(c.onImeAction, p.onImeAction);
            set(c.pageUp, p.onPageUp);
            set(c.pageDown, p.onPageDown);
            set(c.pageLeft, p.onPageLeft);
            set(c.pageRight, p.onPageRight);
            set(c.setText, p.onSetText);
            set(c.insertTextAtCursor, p.onInsertText);
            if (p.onSetSelection) c.setSelection = [f = p.onSetSelection](int start, int end, bool) { return f(start, end); };
            set(c.setProgress, p.onSetProgress);
            set(c.scrollBy, p.onScrollBy);
            set(c.scrollToIndex, p.onScrollToIndex);
            set(c.dismissLabel, p.onDismissLabel);
            set(c.expandLabel, p.onExpandLabel);
            set(c.collapseLabel, p.onCollapseLabel);
            set(c.onImeActionLabel, p.onImeActionLabel);
            if (p.isKey) c.textEntryKey = true;
            set(c.isPasswordObfuscated, p.passwordHidden);
            set(c.testTagsAsResourceId, p.testTagsAsResourceId);
            set(c.accessibilityClassName, p.className);
            set(c.imeAction, p.imeAction);
            set(c.inputText, p.inputText);
            if (p.textComposition) c.textCompositionRange = std::pair(p.textComposition->start, p.textComposition->end);
            set(c.shape, p.shape);
            if (p.backgroundColor) c.backgroundColor = [color = *p.backgroundColor] { return color; };
            set(c.textSubstitution, p.substitution);
            set(c.isShowingTextSubstitution, p.substitutionShown);
            set(c.setTextSubstitution, p.onSetSubstitution);
            set(c.showTextSubstitution, p.onShowSubstitution);
            set(c.clearTextSubstitution, p.onClearSubstitution);
            if (p.fillValue) {
                const auto& v = *p.fillValue;
                c.contentDataType = ui::autofill::kTypeText + int(v.kind);
                c.fillableData = ui::FillableData{ ui::FillableData::Kind(v.kind), v.text, v.on, v.index, v.dateMillis };
            }
            if (p.onFill) c.onFillData = [f = p.onFill](const ui::FillableData& v) { return f({ FillKind(v.kind), v.text, v.toggle, v.listIndex, v.dateMillis }); };
            for (const auto& v : p.values) c.Set(NamedSemanticsKey(v.name), v.value);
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
    namespace {
        struct Confirm { kiln::Function<bool(int)> run; };
        rt::Task<> TellSettled(kiln::Function<void()> onSettled) { onSettled(); co_return; }
    }
    AnchoredDrag& RememberAnchoredDrag(int initial, kiln::Function<bool(int)> confirm, rt::Key key) {
        auto& latest = rt::Composition::Here().Remember<std::shared_ptr<Confirm>>([] { return std::make_shared<Confirm>(); }, {}, key);
        latest->run = std::move(confirm);
        return rt::Composition::Here().RememberNew<AnchoredDrag>({}, key, initial, [latest](int value) { return !latest->run || latest->run(value); });
    }
    Modifier AnchoredDraggableBy(Modifier m, AnchoredDrag& state, Orientation orientation, const AnchoredDragOptions& options) {
        AnchoredDraggableOptions o;
        o.enabled = options.enabled;
        o.reverseDirection = options.reverseDirection;
        o.interactionSource = options.interactionSource;
        o.overscroll = options.overscroll;
        o.startDragImmediately = options.startDragImmediately;
        if (options.positionalThreshold) o.positionalThreshold = options.positionalThreshold;
        if (options.snapAnimationSpec) o.snapAnimationSpec = options.snapAnimationSpec;
        o.velocityThreshold = options.velocityThreshold;
        o.transformVelocity = options.changeVelocity;
        if (options.onSettled) o.afterFling = [run = options.onSettled] { return TellSettled(run); };
        return AnchoredDraggable(std::move(m), state.State(), orientation, std::move(o));
    }

}
