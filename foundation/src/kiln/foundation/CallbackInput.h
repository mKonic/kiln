#pragma once

// Nested scrolling, received content, interactions and indications, touch pads of other devices and
// handwriting as callbacks and values, for languages without C++'s classes and coroutines (the C API,
// kiln++ and Rust). Like CallbackGestures.h, they run the newest callbacks; call them inside content.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/foundation/CallbackGestures.h"
#include "kiln/foundation/Interaction.h"
#include "kiln/foundation/MutatorMutex.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/content/ReceiveContent.h"
#include "kiln/ui/InputDevices.h"
#include "kiln/ui/NestedScroll.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation {

    // --- Nested scrolling ---------------------------------------------------------------------------

    // What an element does with the scrolls and flings of what scrolls inside it. Each returns how much of
    // `available` it used; a fling is a velocity, px per second.
    struct NestedScrolling {
        kiln::Function<Offset(Offset available, ui::NestedScrollSource source)> onPreScroll;                    // before the one inside
        kiln::Function<Offset(Offset consumed, Offset available, ui::NestedScrollSource source)> onPostScroll;  // what it left
        kiln::Function<Offset(Offset available)> onPreFling;
        kiln::Function<Offset(Offset consumed, Offset available)> onPostFling;
    };
    // Sends the scrolls of a gesture of your own to the elements around it, as a scrollable does. Each gives
    // back how much of `available` they used: nothing while its element is not shown.
    class NestedScroller : public LongLived {
    public:
        NestedScroller() : m_Dispatcher(std::make_shared<NestedScrollDispatcher>()) {}
        Offset PreScroll(Offset available, ui::NestedScrollSource source = ui::NestedScrollSource::UserInput) { return m_Dispatcher->DispatchPreScroll(available, source); }
        Offset PostScroll(Offset consumed, Offset available, ui::NestedScrollSource source = ui::NestedScrollSource::UserInput) {
            return m_Dispatcher->DispatchPostScroll(consumed, available, source);
        }
        rt::Task<Offset> PreFling(Offset available) { return m_Dispatcher->DispatchPreFling(available); }
        rt::Task<Offset> PostFling(Offset consumed, Offset available) { return m_Dispatcher->DispatchPostFling(consumed, available); }
        KILN_INTERNAL const std::shared_ptr<NestedScrollDispatcher>& Dispatcher() const { return m_Dispatcher; }
    private:
        std::shared_ptr<NestedScrollDispatcher> m_Dispatcher;
    };
    NestedScroller& RememberNestedScroller(rt::Key key = {});
    Modifier NestedScrollBy(Modifier m, NestedScrolling scrolling);
    Modifier NestedScrollBy(Modifier m, NestedScrolling scrolling, NestedScroller& scroller);

    // --- Content from elsewhere -----------------------------------------------------------------------

    // Pasted, dropped, or sent by the keyboard (a picture, a sticker): some items, each a text, HTML or a URI.
    class ReceivedContent {
    public:
        KILN_INTERNAL explicit ReceivedContent(TransferableContentPtr content) : m_Content(std::move(content)), m_Taken(m_Content->clipEntry.items.size()) {}
        TransferableContent::Source Source() const { return m_Content->source; }
        // "image/*" and such.
        bool Has(std::string mimeType) const { return m_Content->HasMediaType({ std::move(mimeType) }); }
        std::optional<std::string> LinkUri() const { return m_Content->linkUri; }
        int Count() const { return int(m_Taken.size()); }
        std::optional<std::string> Text(int index) const { return Item(index).text; }
        std::optional<std::string> Html(int index) const { return Item(index).htmlText; }
        std::optional<std::string> Uri(int index) const { return Item(index).uri; }
        // Used it: the receivers further out, and at last the text field, only get the others.
        void Take(int index) { m_Taken.at(std::size_t(index)) = true; }
        KILN_INTERNAL TransferableContentPtr Rest() const;
    private:
        const ui::ClipItem& Item(int index) const { return m_Content->clipEntry.items.at(std::size_t(index)); }
        TransferableContentPtr m_Content;
        std::vector<bool> m_Taken;
    };
    struct ContentReceiving {
        kiln::Function<void(ReceivedContent& content)> onReceive;
        kiln::Function<void()> onDragStart, onDragEnd, onDragEnter, onDragExit;   // something is dragged; it is over the element
    };
    // For the element and the text fields in it.
    Modifier ReceivesContent(Modifier m, ContentReceiving receiving);

    // --- Interactions -------------------------------------------------------------------------------

    // For components that take their input themselves. Gives what End and Cancel need.
    std::uint64_t InteractionStart(std::shared_ptr<MutableInteractionSource> source, Interaction::Kind kind, Offset position = {});
    void InteractionEnd(std::shared_ptr<MutableInteractionSource> source, Interaction::Kind kind, std::uint64_t id);
    void InteractionCancel(std::shared_ptr<MutableInteractionSource> source, Interaction::Kind kind, std::uint64_t id);
    // Whether one of a kind goes on; reading it follows it.
    bool IsInteracting(std::shared_ptr<MutableInteractionSource> source, Interaction::Kind kind);
    // Every one, as it starts and ends, while this is shown.
    void OnInteractions(std::shared_ptr<MutableInteractionSource> source, kiln::Function<void(Interaction::Kind kind, Interaction::Phase phase, Offset position)> callback, rt::Key key = {});

    // What an indication shows.
    struct IndicationState {
        bool pressed = false, hovered = false, focused = false, dragged = false;
        Offset position;      // where the last press was
    };
    // An indication of your own: draws the element (draw_content) and what is over or under it. The state
    // and what `draw` reads are followed.
    IndicationPtr IndicationOf(kiln::Function<void(ui::ContentDrawScope& scope, IndicationState state)> draw);
    Modifier Indicates(Modifier m, std::shared_ptr<MutableInteractionSource> source, IndicationPtr indication);

    // --- One at a time ---------------------------------------------------------------------------------

    // Lets one thing at a time change something: starting one stops another that is not more important.
    class Turn : public LongLived {
    public:
        // Starts: gives a number for End, or 0 when something more important goes on. `interrupted` runs when another takes over.
        std::uint64_t Begin(MutatePriority priority, kiln::Function<void()> interrupted) { return m_Mutex.Acquire(priority, std::move(interrupted)); }
        void End(std::uint64_t turn) { m_Mutex.Release(turn); }
        bool IsTaken() const { return m_Mutex.IsHeld(); }
        bool Has(std::uint64_t turn) const { return m_Mutex.IsHeld(turn); }
    private:
        MutatorMutex m_Mutex;
    };
    Turn& RememberTurn(rt::Key key = {});

    // --- Scrolling by an amount ---------------------------------------------------------------------------

    // Scrolls anything that scrolls, animated.
    class ScrollAnimator : public LongLived {
    public:
        // Gives how much of it could be scrolled; `state` has to stay until then.
        rt::Task<float> ScrollBy(ScrollableState& state, float pixels, anim::SpecPtr spec = {}) {
            return AnimateScrollBy(state, pixels, spec ? std::move(spec) : anim::Spring());
        }
    };
    ScrollAnimator& RememberScrollAnimator(rt::Key key = {});

    // --- What is connected ------------------------------------------------------------------------------------

    // The keyboards, mice, pens, touch screens... of the device now; reading them follows them.
    class AttachedDevices : public LongLived {
    public:
        int Count() const { return int(All().size()); }
        int Id(int index) const { return All().at(std::size_t(index)).id; }
        bool IsVirtual(int index) const { return All().at(std::size_t(index)).isVirtual; }
        bool IsKeyboard(int index) const { return All().at(std::size_t(index)).IsKeyboard(); }     // with letters
        bool IsMouse(int index) const { return All().at(std::size_t(index)).IsMouse(); }
        bool IsStylus(int index) const { return All().at(std::size_t(index)).HasSource(ui::InputDeviceInfo::SourceStylus); }
        // Android's InputDevice.SOURCE_*.
        bool Has(int index, std::uint32_t source) const { return All().at(std::size_t(index)).HasSource(source); }
        KILN_INTERNAL explicit AttachedDevices(ui::Owner* owner);
        KILN_INTERNAL ~AttachedDevices();
    private:
        const std::vector<ui::InputDeviceInfo>& All() const;
        ui::Owner* m_Owner;
    };
    AttachedDevices& RememberAttachedDevices(rt::Key key = {});

    // --- Touch pads that are not the screen --------------------------------------------------------------

    // Drags on a touch pad beside the screen (glasses, a remote control), while the element or one in it has the focus.
    struct IndirectDragGestures {
        Orientation orientation = Orientation::Vertical;
        kiln::Function<void(Offset)> onDragStart;
        kiln::Function<void(Offset amount)> onDrag;
        kiln::Function<void(Offset velocity)> onDragEnd;     // px per second
        kiln::Function<void()> onDragCancel;
    };
    Modifier DetectIndirectDrags(Modifier m, IndirectDragGestures gestures);
    // Every event of such a pad. `onEvent` returns whether it used it: then nothing else does.
    Modifier OnIndirectPointerEvents(Modifier m, kiln::Function<bool(ui::IndirectPointerEventType type, const std::vector<PointerSample>& pointers)> onEvent);

}
