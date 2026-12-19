#include "kiln/material3/Scrollbar.h"

#include "kiln/animation/Animatable.h"
#include "kiln/material3/MaterialTheme.h"
#include "kiln/ui/LayoutNode.h"

#include <algorithm>
#include <stdexcept>

namespace kiln::material3 {

    ui::Color NonInteractiveScrollbarDefaults::thumbColor() {
        return MaterialTheme::colorScheme().outline.WithAlpha(ThumbOpacity);
    }

    namespace InteractiveScrollbarDefaults {
        InteractiveScrollbarColors colors() {
            const ui::Color outline = MaterialTheme::colorScheme().outline;
            return { outline.WithAlpha(ThumbOpacity), outline.WithAlpha(HoveredThumbOpacity), outline.WithAlpha(PressedThumbOpacity),
                     outline.WithAlpha(PressedThumbOpacity), ui::Color::Transparent() };
        }
        InteractiveScrollbarColors colors(ui::Color thumb, ui::Color hovered, ui::Color pressed, ui::Color dragged, ui::Color track) {
            InteractiveScrollbarColors c = colors();
            if (thumb.Specified()) c.thumbColor = thumb;
            if (hovered.Specified()) c.hoveredThumbColor = hovered;
            if (pressed.Specified()) c.pressedThumbColor = pressed;
            if (dragged.Specified()) c.draggedThumbColor = dragged;
            if (track.Specified()) c.trackColor = track;
            return c;
        }
    }

    namespace {
        // What both scrollbars are: where they are drawn and how they fade.
        struct ScrollbarSpec {
            const foundation::ScrollIndicatorState* state;
            foundation::Orientation orientation;
            ui::Dp thickness, thumbMinLength;
            float thumbMaxLengthFraction;
            bool isFadeEnabled;
            int fadeDurationMillis, fadeDelayMillis;
            ui::Dp mainAxisTrackInset, crossAxisTrackInset;
            bool operator==(const ScrollbarSpec&) const = default;
        };

        // AbstractScrollbarNode, with the geometry. An update recreates Compose's inner node; here
        // the node starts over the same way (alpha, fade job and offset baseline).
        class BaseScrollbarNode : public ui::ModifierNode, public ui::DrawModifier {
        public:
            ui::DrawModifier* AsDraw() override { return this; }
            void OnAttach() override {
                // Baseline the offset on (re-)attach.
                rt::Observation::Untracked([&] { m_LastOffset = Spec().state->ScrollOffset(); });
            }
            void OnDetach() override { m_FadeJob.Cancel(); }
            const internal::ScrollbarFrame& Frame() const { return m_Frame; }

        protected:
            struct Geometry { ui::Rect track, thumb; };
            explicit BaseScrollbarNode(bool fades) : m_Alpha(fades ? 0.0f : 1.0f) {}
            virtual const ScrollbarSpec& Spec() const = 0;

            void StartOver() {
                m_FadeJob.Cancel();
                rt::Observation::Untracked([&] { m_Alpha.SnapTo(Spec().isFadeEnabled ? 0.0f : 1.0f); });
                if (Owner() && Owner()->GetOwner()) OnAttach();
                InvalidateDraw();
            }

            void ScheduleFadeOut() {
                if (!Spec().isFadeEnabled) return;
                m_LastEvent = rt::Dispatcher::Main().Now();
                if (AlphaTarget() != 0.0f && m_FadeJob.Active()) return;   // it waits past this one too
                m_FadeJob.Cancel();
                m_FadeJob = rt::Launch(rt::Dispatcher::Main(), Fade(this));
            }
            float AlphaTarget() const {
                float target = 0;
                rt::Observation::Untracked([&] { target = m_Alpha.Target()[0]; });
                return target;
            }
            float PeekAlpha() const {
                float alpha = 1;
                if (Spec().isFadeEnabled) rt::Observation::Untracked([&] { alpha = m_Alpha.Float(); });
                return alpha;
            }

            // False when there is nothing to scroll (and the offset is left unread, so scrolling
            // does not redraw).
            bool Scrolls() const {
                const int content = Spec().state->ContentSize(), viewport = Spec().state->ViewportSize();
                return content > viewport && viewport != 0;
            }
            // Nothing when the track is too short for the shortest thumb.
            std::optional<Geometry> Measure(const ui::DrawScope& s) const {
                const ScrollbarSpec& p = Spec();
                const ui::Size size = s.GetSize();
                const bool vertical = p.orientation == foundation::Orientation::Vertical, ltr = s.Direction() == ui::LayoutDirection::Ltr;
                const float content = float(p.state->ContentSize()), viewport = float(p.state->ViewportSize());
                const float mainInset = s.ToPx(p.mainAxisTrackInset), crossInset = s.ToPx(p.crossAxisTrackInset);
                const float trackLength = (vertical ? size.height : size.width) - 2 * mainInset;
                const float minThumbLength = s.ToPx(p.thumbMinLength);
                if (trackLength <= 0 || trackLength < minThumbLength) return std::nullopt;
                const float thickness = s.ToPx(p.thickness);
                const float thumbLength = std::clamp(trackLength * (viewport / content), minThumbLength, std::max(minThumbLength, trackLength * p.thumbMaxLengthFraction));
                const float thumbOffset = float(p.state->ScrollOffset()) / (content - viewport) * (trackLength - thumbLength);
                if (vertical) {
                    const float x = ltr ? size.width - crossInset - thickness : crossInset;
                    return Geometry{ { x, mainInset, x + thickness, mainInset + trackLength },
                                     { x, mainInset + thumbOffset, x + thickness, mainInset + thumbOffset + thumbLength } };
                }
                const float y = size.height - crossInset - thickness;
                const float x = ltr ? mainInset + thumbOffset : size.width - mainInset - thumbLength - thumbOffset;
                return Geometry{ { mainInset, y, mainInset + trackLength, y + thickness }, { x, y, x + thumbLength, y + thickness } };
            }
            void Paint(ui::DrawScope& s, const Geometry& g, ui::Color thumb, ui::Color track) {
                const float alpha = Spec().isFadeEnabled ? m_Alpha.Float() : 1.0f;   // read: it redraws as it fades
                const auto withAlpha = [&](ui::Color c) { return alpha == 1 ? c : c.WithAlpha(c.Alpha() * alpha); };
                thumb = withAlpha(thumb);
                track = withAlpha(track);
                const bool trackVisible = track.Alpha() > 0, thumbVisible = thumb.Alpha() > 0;
                if (!trackVisible && !thumbVisible) return;
                const float radius = std::min(g.track.Width(), g.track.Height()) / 2;
                if (trackVisible) s.DrawRoundRect(track, { g.track.left, g.track.top }, { g.track.Width(), g.track.Height() }, 0);
                if (thumbVisible) s.DrawRoundRect(thumb, { g.thumb.left, g.thumb.top }, { g.thumb.Width(), g.thumb.Height() }, radius);
                m_Frame = { true, thumbVisible ? thumb : ui::Color::Transparent(), trackVisible ? track : ui::Color::Transparent(), g.thumb, g.track };
            }

            anim::Animatable m_Alpha;
            int m_LastOffset = -1;
            rt::Job m_FadeJob;
            internal::ScrollbarFrame m_Frame;

        private:
            static rt::Task<> Fade(BaseScrollbarNode* node) {
                node->m_Alpha.SnapTo(1.0f);
                rt::Dispatcher& d = rt::Dispatcher::Main();
                for (;;) {
                    const auto due = node->m_LastEvent + std::chrono::milliseconds(node->Spec().fadeDelayMillis);
                    const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(due - d.Now()).count();
                    if (wait <= 0) break;
                    co_await rt::Delay(wait);
                }
                co_await node->m_Alpha.AnimateTo(0.0f, anim::Tween(node->Spec().fadeDurationMillis, 0, anim::FastOutSlowIn()));
            }
            // When the last scroll event came (the fade waits fadeDelayMillis past it: the
            // withTimeoutOrNull loop over the scroll events channel).
            rt::Dispatcher::Clock::time_point m_LastEvent{};
        };

        struct ScrollbarParams {
            ScrollbarSpec spec;
            ui::Color thumbColor, trackColor;
            bool operator==(const ScrollbarParams&) const = default;
        };

        struct ScrollbarNode final : BaseScrollbarNode {
            ScrollbarParams params;
            explicit ScrollbarNode(ScrollbarParams p) : BaseScrollbarNode(p.spec.isFadeEnabled), params(p) {}
            const ScrollbarSpec& Spec() const override { return params.spec; }
            void OnParamsChanged() { StartOver(); }

            void Draw(ui::ContentDrawScope& s) override {
                s.DrawContent();
                m_Frame = {};
                if (!Scrolls()) return;
                if (const int offset = params.spec.state->ScrollOffset(); offset != m_LastOffset) {
                    m_LastOffset = offset;
                    ScheduleFadeOut();
                }
                if (const auto g = Measure(s)) Paint(s, *g, params.thumbColor, params.trackColor);
            }
        };

        struct InteractiveScrollbarParams {
            ScrollbarSpec spec;
            InteractiveScrollbarColors colors;
            std::shared_ptr<foundation::MutableInteractionSource> source;
            std::shared_ptr<const kiln::Function<void(float)>> onThumbDrag, onTrackPress;
            bool operator==(const InteractiveScrollbarParams&) const = default;
            // All but the callbacks, whose change starts nothing over.
            bool SameScrollbar(const InteractiveScrollbarParams& o) const { return spec == o.spec && colors == o.colors && source == o.source; }
        };

        class InteractiveScrollbarNode final : public BaseScrollbarNode, public ui::PointerInputModifier {
        public:
            InteractiveScrollbarParams params;
            explicit InteractiveScrollbarNode(InteractiveScrollbarParams p) : BaseScrollbarNode(p.spec.isFadeEnabled), params(std::move(p)), m_Built(params) {}
            const ScrollbarSpec& Spec() const override { return params.spec; }
            ui::PointerInputModifier* AsPointerInput() override { return this; }

            void OnParamsChanged() {
                if (m_Built.SameScrollbar(params)) return;
                Forget();   // through the source it started with
                m_Built = params;
                m_Geometry.reset();
                StartOver();
            }
            void OnDetach() override {
                BaseScrollbarNode::OnDetach();
                Forget();
            }
            void OnCancelPointerInput() override { Release(true); }

            // On the Initial pass: before the content under the scrollbar takes the gesture.
            void OnPointerEvent(ui::PointerEvent& event, ui::PointerEventPass pass, ui::IntSize) override {
                if (event.changes.empty() || pass != ui::PointerEventPass::Initial) return;
                if (event.type == ui::PointerEventType::Enter || event.type == ui::PointerEventType::Move) {
                    // Only a pointer that isn't down hovers.
                    for (const auto& c : event.changes)
                        if (!c.pressed) { Hover(c.position); break; }
                } else if (event.type == ui::PointerEventType::Exit) {
                    LeaveTrack();
                }

                if (!m_Captured) {
                    // Hidden, it takes nothing. A mouse brings it back first by being over it, maybe
                    // in this very frame.
                    if (!(PeekAlpha() > 0) && !m_OverTrack) return;
                    for (auto& c : event.changes)
                        if (c.ChangedToDown() && IsPrimary(c, event) && InTrack(c.position)) {
                            m_Captured = c.id;
                            Down(c);
                            break;
                        }
                    return;
                }
                auto it = std::ranges::find(event.changes, *m_Captured, &ui::PointerInputChange::id);
                if (it == event.changes.end() || it->IsConsumed()) Release(true);
                else if (!IsPrimary(*it, event)) Release(false);
                else if (it->PositionChanged()) Drag(*it);
            }

            void Draw(ui::ContentDrawScope& s) override {
                s.DrawContent();
                m_Frame = {};
                m_Geometry.reset();   // content that shrank to fit takes no touches either
                if (!Scrolls()) return;
                const int offset = params.spec.state->ScrollOffset();
                const auto g = Measure(s);
                m_Geometry = g;
                if (offset != m_LastOffset) {
                    m_LastOffset = offset;
                    // The thumb may have moved under, or from under, a mouse that stayed (a wheel).
                    if (m_OverTrack && !m_Captured && m_HoverPosition) HoverThumb(*m_HoverPosition, false);
                    FadeOut();
                }
                if (!g) return;
                // The source's state when there is one: whoever else holds it shows too.
                const auto& source = params.source;
                const bool hovered = source ? source->IsHovered() : m_Hover.has_value(), pressed = source ? source->IsPressed() : m_Press.has_value(),
                           dragged = source ? source->IsDragged() : m_Dragging.has_value();
                Paint(s, *g, params.colors.ThumbColor(hovered, pressed, dragged), params.colors.trackColor);
            }

        private:
            using Kind = foundation::Interaction::Kind;
            using Active = std::optional<std::uint64_t>;   // its id in the source (0 without one)

            static bool IsPrimary(const ui::PointerInputChange& c, const ui::PointerEvent& e) {
                return c.pressed && (c.type != ui::PointerType::Mouse || e.buttons.IsPrimaryPressed());
            }

            // --- along the track, from the content's start
            bool Vertical() const { return params.spec.orientation == foundation::Orientation::Vertical; }
            float TrackLength() const { return Vertical() ? m_Geometry->track.Height() : m_Geometry->track.Width(); }
            float ThumbLength() const { return Vertical() ? m_Geometry->thumb.Height() : m_Geometry->thumb.Width(); }
            float ThumbRange() const { return TrackLength() - ThumbLength(); }
            float OnTrack(ui::Offset p) const {
                if (Vertical()) return p.y - m_Geometry->track.top;
                const float x = p.x - m_Geometry->track.left;
                return ui::RequireLayoutDirection(*this) == ui::LayoutDirection::Rtl ? TrackLength() - x : x;
            }
            // From the state, not the last draw: a press on the track may have scrolled since.
            float ThumbStart() const {
                float start = 0;
                rt::Observation::Untracked([&] {
                    const int range = params.spec.state->ContentSize() - params.spec.state->ViewportSize();
                    if (range > 0) start = std::clamp(float(params.spec.state->ScrollOffset()) / float(range), 0.0f, 1.0f) * ThumbRange();
                });
                return start;
            }
            bool InTrack(ui::Offset p) const {
                if (!m_Geometry) return false;
                const ui::Rect& t = m_Geometry->track;
                return p.x >= t.left && p.x < t.right && p.y >= t.top && p.y < t.bottom;
            }
            bool InThumb(ui::Offset p) const {
                if (!InTrack(p)) return false;
                const float at = OnTrack(p), start = ThumbStart();
                return at >= start && at <= start + ThumbLength();
            }
            float Fraction(float thumbStart) const {
                const float range = ThumbRange();
                return range > 0 ? std::clamp(thumbStart, 0.0f, range) / range : 0.0f;
            }

            // --- showing and hiding
            void FadeIn() {
                if (!params.spec.isFadeEnabled || (!m_FadeJob.Active() && AlphaTarget() == 1.0f)) return;
                m_FadeJob.Cancel();
                m_Alpha.SnapTo(1.0f);
            }
            void FadeOut() { if (!m_Captured && !m_Hover && !m_OverTrack) ScheduleFadeOut(); }

            // --- interactions
            void Begin(Active& which, Kind kind, ui::Offset at = {}) {
                if (!which) which = m_Built.source ? m_Built.source->Start(kind, at) : 0;
            }
            void Finish(Active& which, Kind kind, bool cancelled) {
                if (!which) return;
                if (m_Built.source) { if (cancelled) m_Built.source->Cancel(kind, *which); else m_Built.source->End(kind, *which); }
                which.reset();
            }

            void Hover(ui::Offset p) {
                if (!InTrack(p)) { LeaveTrack(); return; }
                m_HoverPosition = p;
                if (!std::exchange(m_OverTrack, true)) FadeIn();
                HoverThumb(p);
            }
            void HoverThumb(ui::Offset p, bool redraw = true) {
                const bool over = InThumb(p);
                if (over == m_Hover.has_value()) return;
                if (over) Begin(m_Hover, Kind::Hover);
                else Finish(m_Hover, Kind::Hover, false);
                if (redraw) InvalidateDraw();
            }
            void LeaveTrack() {
                m_HoverPosition.reset();
                if (m_Hover) { Finish(m_Hover, Kind::Hover, false); InvalidateDraw(); }
                if (std::exchange(m_OverTrack, false)) FadeOut();
            }

            void Down(ui::PointerInputChange& c) {
                FadeIn();
                c.Consume();
                if (InThumb(c.position)) {
                    Begin(m_Press, Kind::Press, c.position);
                    m_GrabOffset = std::clamp(OnTrack(c.position) - ThumbStart(), 0.0f, ThumbLength());
                    InvalidateDraw();
                } else {
                    m_TrackPress = c.position;
                    if (params.onTrackPress && *params.onTrackPress) (*params.onTrackPress)(Fraction(OnTrack(c.position) - ThumbLength() / 2));
                }
            }
            void Drag(ui::PointerInputChange& c) {
                c.Consume();
                if (!m_Geometry) return;
                // A press on the track drags only once it has brought the thumb under it.
                if (!m_Press && !m_Dragging && !(m_TrackPress && InThumb(*m_TrackPress))) return;
                FadeIn();
                if (!m_Dragging) {
                    // Where in the thumb that press is now: at an end of the track, not its middle.
                    if (!m_Press) m_GrabOffset = std::clamp(OnTrack(*m_TrackPress) - ThumbStart(), 0.0f, ThumbLength());
                    Begin(m_Dragging, Kind::Drag);
                    InvalidateDraw();
                }
                if (params.onThumbDrag && *params.onThumbDrag) (*params.onThumbDrag)(Fraction(OnTrack(c.position) - m_GrabOffset));
            }
            void Release(bool cancelled) {
                Finish(m_Dragging, Kind::Drag, cancelled);
                Finish(m_Press, Kind::Press, cancelled);
                m_Captured.reset();
                m_TrackPress.reset();
                m_GrabOffset = 0;
                if (cancelled) {
                    m_HoverPosition.reset();
                    Finish(m_Hover, Kind::Hover, false);
                    m_OverTrack = false;
                }
                InvalidateDraw();
                FadeOut();
            }
            void Forget() {
                Finish(m_Dragging, Kind::Drag, true);
                Finish(m_Press, Kind::Press, true);
                Finish(m_Hover, Kind::Hover, false);
                m_Captured.reset();
                m_TrackPress.reset();
                m_HoverPosition.reset();
                m_OverTrack = false;
                m_GrabOffset = 0;
            }

            InteractiveScrollbarParams m_Built;            // what the node was last set up with
            std::optional<Geometry> m_Geometry;            // the last draw's, for hit testing
            std::optional<std::int64_t> m_Captured;        // the pointer dragging or pressing
            std::optional<ui::Offset> m_TrackPress, m_HoverPosition;
            float m_GrabOffset = 0;                        // the pointer's place in the thumb
            Active m_Press, m_Dragging, m_Hover;
            bool m_OverTrack = false;
        };

        void CheckThumbFraction(float f) {
            if (!(f >= 0 && f <= 1)) throw std::invalid_argument("thumbMaxLengthFraction must be between 0f and 1f");
        }
        template<typename Options>
        ScrollbarSpec SpecOf(const foundation::ScrollIndicatorState& state, foundation::Orientation orientation, const Options& o) {
            CheckThumbFraction(o.thumbMaxLengthFraction);
            return { &state, orientation, o.thickness, o.thumbMinLength, o.thumbMaxLengthFraction, o.isFadeEnabled, o.fadeDurationMillis,
                     o.fadeDelayMillis, o.mainAxisTrackInset, o.crossAxisTrackInset };
        }
    }

    ui::Modifier NonInteractiveScrollbar(ui::Modifier m, const foundation::ScrollIndicatorState& state, foundation::Orientation orientation,
                                         const NonInteractiveScrollbarOptions& o) {
        const ScrollbarSpec spec = SpecOf(state, orientation, o);
        return m.With<ScrollbarNode>(ScrollbarParams{ spec, o.thumbColor.Specified() ? o.thumbColor : NonInteractiveScrollbarDefaults::thumbColor(), o.trackColor });
    }

    ui::Modifier InteractiveScrollbar(ui::Modifier m, const foundation::ScrollIndicatorState& state, foundation::Orientation orientation,
                                      kiln::Function<void(float)> onThumbDrag, kiln::Function<void(float)> onTrackPress, const InteractiveScrollbarOptions& o) {
        const ScrollbarSpec spec = SpecOf(state, orientation, o);
        using Callback = const kiln::Function<void(float)>;
        return m.With<InteractiveScrollbarNode>(InteractiveScrollbarParams{ spec, o.colors ? *o.colors : InteractiveScrollbarDefaults::colors(), o.thumbInteractionSource,
                                                                            std::make_shared<Callback>(std::move(onThumbDrag)),
                                                                            std::make_shared<Callback>(std::move(onTrackPress)) });
    }

    std::optional<internal::ScrollbarFrame> internal::LastScrollbarFrame(const ui::LayoutNode& node) {
        for (const ui::ModifierNode* m : node.ModifierNodes())
            if (const auto* s = dynamic_cast<const BaseScrollbarNode*>(m)) return s->Frame();
        return std::nullopt;
    }

}
