#include "kiln/foundation/text/BasicText.h"
#include "kiln/text/HighContrastText.h"
#include <kiln/Function.h>

#include "kiln/TextBackend.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Hover.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/text/Selection.h"
#include "kiln/runtime/Saveable.h"
#include "kiln/ui/BringIntoView.h"
#include "kiln/ui/Locals.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace kiln::foundation {

    namespace {

        using text::SpanStyle;

        // What the link boxes read: the latest layout, and the owner (for the UriHandler).
        struct LinkShared {
            std::shared_ptr<TextLayoutResult> layout;
            ui::Owner* owner = nullptr;
        };

        // SelectionController: the text's selectable inside a SelectionContainer, and its highlight.
        struct SelectionController {
            std::int64_t selectableId = 0;
            std::shared_ptr<selection::SelectionRegistrar> registrar;
            Color backgroundColor;
            std::shared_ptr<ui::PinnableContainer> pinnable;
            std::optional<selection::Coordinates> coordinates;
            bool inLookaheadTransition = false;
            std::shared_ptr<const TextLayoutResult> layout;
            std::shared_ptr<selection::Selectable> selectable;

            void OnPlaced(TextBackend* backend, ui::LayoutNode* node, const ModifierNode* at) {
                if (selectable) return;
                auto s = std::make_shared<selection::Selectable>();
                s->selectableId = selectableId;
                s->coordinatesCallback = [this] { return Coordinates(); };
                s->layoutCallback = [this] { return layout; };
                s->backend = backend;
                s->pinnableContainer = [this] { return pinnable; };
                s->bringIntoView = [node, at, alive = at->AliveToken()](Rect r) {
                    if (!alive.expired() && node->GetOwner()) ui::BringIntoView(*node, r, at);
                };
                selectable = registrar->Subscribe(std::move(s));
            }
            void OnUnplaced() {
                if (!selectable) return;
                registrar->Unsubscribe(*selectable);
                selectable.reset();
            }
            void UpdateTextLayout(std::shared_ptr<const TextLayoutResult> result) {
                if (layout && !(layout->LayoutInput().text == result->LayoutInput().text)) registrar->NotifySelectableChange(selectableId);
                layout = std::move(result);
            }
            // None while the text is drawn away from its settled place.
            std::optional<selection::Coordinates> Coordinates() const { return inLookaheadTransition ? std::nullopt : coordinates; }
            // The text has reflowed to its destination while its box still animates: a selection
            // would leave handles and a toolbar floating, so starting a transition clears it.
            void UpdateInLookaheadTransition(bool now) {
                if (std::exchange(inLookaheadTransition, now) == now) return;
                if (now) registrar->NotifySelectableChange(selectableId);
                else registrar->NotifyPositionChange(selectableId);
            }
            void UpdateLayoutCoordinates(selection::Coordinates c) {
                coordinates = std::move(c);
                registrar->NotifyPositionChange(selectableId);
            }
            // The selected range's path behind the text (clipped like the text).
            void Draw(ui::DrawScope& s, bool clip) {
                const auto& subs = registrar->subselections.Get();
                auto it = subs.find(selectableId);
                if (it == subs.end() || !layout) return;
                const auto& sel = it->second;
                const int start = sel.handlesCrossed ? sel.end.offset : sel.start.offset;
                const int end = sel.handlesCrossed ? sel.start.offset : sel.end.offset;
                if (start == end) return;
                const int last = selectable ? selectable->GetLastVisibleOffset() : 0;
                const int a = std::min(start, last), b = std::min(end, last);
                if (clip) {
                    s.Save();
                    s.ClipRect({ 0, 0, s.GetSize().width, s.GetSize().height });
                }
                for (const RectF& r : layout->SelectionRects(std::min(a, b), std::max(a, b))) s.DrawRect(backgroundColor, { r.x, r.y }, { r.w, r.h });
                if (clip) s.Restore();
            }
        };

        struct TextParams {
            AnnotatedString text;
            TextStyle style;
            BasicTextOptions options;
            std::shared_ptr<LinkShared> links;
            std::vector<text::Range<text::Placeholder>> placeholders;
            std::shared_ptr<SelectionController> selection;
            bool operator==(const TextParams& o) const {
                // A callback is never equal: the node takes the new one (cheap, no relayout).
                return !options.onTextLayout && !o.options.onTextLayout && !options.colorProducer && !o.options.colorProducer && !options.styleProvider && !o.options.styleProvider && SameAutoSize(o) && links == o.links && selection == o.selection && placeholders == o.placeholders && text == o.text && style == o.style &&
                       options.overflow == o.options.overflow && options.softWrap == o.options.softWrap &&
                       options.maxLines == o.options.maxLines && options.minLines == o.options.minLines;
            }
            bool SameAutoSize(const TextParams& o) const {
                return options.autoSize == o.options.autoSize || (options.autoSize && o.options.autoSize && options.autoSize->Equals(*o.options.autoSize));
            }
            bool SameLayout(const TextParams& o) const {
                return SameAutoSize(o) && text == o.text && placeholders == o.placeholders && style.HasSameLayoutAffectingAttributes(o.style) && options.overflow == o.options.overflow &&
                       options.softWrap == o.options.softWrap && options.maxLines == o.options.maxLines && options.minLines == o.options.minLines;
            }
        };

        struct TextNode final : ModifierNode, LayoutModifier, DrawModifier, ui::GlobalPositionAwareModifier, ui::SemanticsModifier {
            TextParams params;
            explicit TextNode(TextParams p) : params(std::move(p)), m_Previous(params) {}
            LayoutModifier* AsLayout() override { return this; }
            DrawModifier* AsDraw() override { return this; }
            ui::SemanticsModifier* AsSemantics() override { return this; }
            // TextAnnotatedStringNode.applySemantics: the layout last measured, and the text
            // substitution translation shows in place of the text.
            void ApplySemantics(ui::SemanticsConfiguration& c) override {
                auto alive = AliveToken();
                c.getTextLayoutResult = [this, alive]() -> std::shared_ptr<const TextLayoutResult> {
                    return alive.expired() ? nullptr : m_Drawn;
                };
                if (m_Substitution) {
                    c.textSubstitution = m_Substitution->text;
                    c.isShowingTextSubstitution = m_Substitution->showing;
                }
                c.setTextSubstitution = [this, alive](const std::string& t) {
                    if (alive.expired()) return false;
                    if (m_Substitution) {
                        if (m_Substitution->text == t) return true;
                        m_Substitution->text = t;
                    } else {
                        m_Substitution = Substitution{ t, false };
                    }
                    InvalidateForTranslate();
                    return true;
                };
                c.showTextSubstitution = [this, alive](bool show) {
                    if (alive.expired() || !m_Substitution) return false;
                    m_Substitution->showing = show;
                    InvalidateForTranslate();
                    return true;
                };
                c.clearTextSubstitution = [this, alive] {
                    if (alive.expired()) return false;
                    m_Substitution.reset();
                    InvalidateForTranslate();
                    return true;
                };
            }
            struct Substitution { std::string text; bool showing = false; };
            std::optional<Substitution> m_Substitution;
            void InvalidateForTranslate() {
                m_Layouts.clear();
                m_Intrinsics.reset();
                InvalidateSemantics();
                InvalidateMeasure();
                InvalidateDraw();
            }
            ui::GlobalPositionAwareModifier* AsGlobalPositionAware() override { return params.selection ? this : nullptr; }

            void OnAttach() override {
                if (params.selection) params.selection->OnPlaced(Backend(), Owner(), this);
                if (m_LookaheadDetached) {
                    m_LookaheadDetached = false;
                    InvalidateMeasure();
                }
            }
            void OnDetach() override {
                if (params.selection) params.selection->OnUnplaced();
                // It may come back outside the LookaheadScope.
                if (m_LookaheadConstraints) m_LookaheadDetached = true;
                m_LookaheadConstraints.reset();
                m_OffsetX = 0;
            }
            void OnGloballyPositioned() override {
                if (params.selection && Owner()) params.selection->UpdateLayoutCoordinates({ Owner(), this, AliveToken() });
            }

            void OnParamsChanged() {
                if (m_Previous.selection != params.selection) {
                    if (m_Previous.selection) m_Previous.selection->OnUnplaced();
                    if (params.selection && Owner() && Owner()->GetOwner()) {
                        params.selection->OnPlaced(Backend(), Owner(), this);
                        if (m_Drawn) params.selection->UpdateTextLayout(m_Drawn);
                    }
                }
                if (params.options.onTextLayout) m_ReportLayout = true;
                if (params.text.Text() != m_Previous.text.Text()) m_Substitution.reset();
                if (!params.SameLayout(m_Previous)) {
                    m_Layouts.clear();
                    m_Intrinsics.reset();
                    m_LineHeights.reset();
                    InvalidateMeasure();
                }
                if (!(params.style == m_Previous.style)) InvalidateDraw();
                // updateStyle: a new provider is evaluated at the next measure.
                if (params.options.styleProvider || m_Previous.options.styleProvider) {
                    if (!params.options.styleProvider) m_StyleEvaluated = false;
                    InvalidateMeasure();
                }
                m_Previous = params;
            }

            // The style laid out and drawn: the provider's while there is one.
            const TextStyle& Style() const { return params.options.styleProvider ? m_ResolvedStyle : params.style; }
            // evaluateStyleProvider: run the provider; a layout attribute change drops the
            // layouts, any change redraws.
            void UpdateDynamicStyle() {
                const auto& provider = params.options.styleProvider;
                if (!provider) return;
                bool layoutChanged = false, drawChanged = false;
                if (!m_StyleEvaluated) {
                    m_StyleScope.Reset();
                    provider(m_StyleScope);
                    m_StyleEvaluated = true;
                    layoutChanged = drawChanged = true;
                } else {
                    m_EvaluationScope.Reset();
                    provider(m_EvaluationScope);
                    layoutChanged = !m_EvaluationScope.HasSameLayoutAffectingAttributes(m_StyleScope);
                    drawChanged = !m_EvaluationScope.HasSameDrawAffectingAttributes(m_StyleScope);
                    if (layoutChanged || drawChanged) m_StyleScope.CopyFrom(m_EvaluationScope);
                }
                if (!layoutChanged && !drawChanged) return;
                m_ResolvedStyle = m_StyleScope.ToTextStyle();
                if (layoutChanged) {
                    m_Layouts.clear();
                    m_Intrinsics.reset();
                    m_LineHeights.reset();
                }
                InvalidateDraw();
            }
            text::ReusableTextStyleScope m_StyleScope, m_EvaluationScope;
            TextStyle m_ResolvedStyle;
            bool m_StyleEvaluated = false;

            TextBackend* Backend() const {
                return Owner() && Owner()->GetOwner() ? Owner()->GetOwner()->Text() : nullptr;
            }

            // Forgets what was measured for another density, direction or set of fonts.
            void MeasureFor(const ui::Density& d, ui::LayoutDirection dir) {
                const int generation = Owner() && Owner()->GetOwner() ? Owner()->GetOwner()->FontGeneration() : 0;
                if (!(m_Density == d) || m_Direction != dir || generation != m_FontGeneration) {
                    m_FontGeneration = generation;
                    m_Layouts.clear();
                    m_Intrinsics.reset();
                    m_LineHeights.reset();
                    m_Density = d;
                    m_Direction = dir;
                }
            }

            // The layout for the constraints (a few are cached: intrinsics ask several).
            std::shared_ptr<TextLayoutResult> Layout(const ui::Density& d, ui::LayoutDirection dir, const ui::Constraints& c) {
                MeasureFor(d, dir);
                for (auto& [key, result] : m_Layouts)
                    if (key.minWidth == c.minWidth && key.maxWidth == c.maxWidth && key.minHeight == c.minHeight && key.maxHeight == c.maxHeight)
                        return result;
                text::TextLayoutInput in;
                // A shown substitution is plain text without inline content.
                const bool substituted = m_Substitution && m_Substitution->showing;
                in.text = substituted ? AnnotatedString(m_Substitution->text) : params.text;
                in.style = Style();
                in.maxLines = params.options.maxLines;
                in.softWrap = params.options.softWrap;
                in.overflow = params.options.overflow;
                if (!substituted) in.placeholders = params.placeholders;
                in.density = d;
                in.layoutDirection = dir;
                in.constraints = c;
                std::shared_ptr<TextLayoutResult> result;
                if (params.options.autoSize) {
                    // MultiParagraphLayoutCache.layoutWithConstraints: search the font size,
                    // reusing the search's last layout when it was at that size.
                    struct Scope final : TextAutoSizeLayoutScope {
                        TextBackend* backend = nullptr;
                        text::TextLayoutInput base;
                        std::optional<TextLayoutResult> last;
                        TextUnit Scaled(TextUnit f) const {
                            const TextUnit own = base.style.span.fontSize;
                            return f.IsEm() && own.IsSp() ? text::Sp(own.value * f.value) : f;
                        }
                        TextLayoutResult PerformLayout(const ui::Constraints& constraints, const AnnotatedString& t, TextUnit fontSize) override {
                            text::TextLayoutInput i = base;
                            i.text = t;
                            i.constraints = constraints;
                            i.style.span.fontSize = Scaled(fontSize);
                            last = text::LayoutText(backend, std::move(i));
                            return *last;
                        }
                        float ToPx(TextUnit u) const override {
                            const TextUnit sp = Scaled(u);
                            return sp.IsSp() ? SpToPx(sp.value) : 0;
                        }
                    } scope;
                    static_cast<ui::Density&>(scope) = d;
                    scope.backend = Backend();
                    scope.base = in;
                    const TextUnit optimal = scope.Scaled(params.options.autoSize->GetFontSize(scope, c, in.text));
                    if (scope.last && scope.last->LayoutInput().style.span.fontSize == optimal && scope.last->LayoutInput().overflow == in.overflow &&
                        scope.last->LayoutInput().constraints == c) {
                        result = std::make_shared<TextLayoutResult>(std::move(*scope.last));
                    } else {
                        in.style.span.fontSize = optimal;
                    }
                }
                if (!result) result = std::make_shared<TextLayoutResult>(text::LayoutText(Backend(), std::move(in), &m_Intrinsics));
                if (m_Layouts.size() >= 4) m_Layouts.erase(m_Layouts.begin());
                m_Layouts.emplace_back(c, result);
                return result;
            }

            // HeightInLinesModifier: the heights of one and two lines of "H" in this style.
            std::pair<float, float> LineHeights(const ui::Density& d, ui::LayoutDirection dir) {
                MeasureFor(d, dir);
                if (!m_LineHeights) {
                    auto measure = [&](const char* s) {
                        text::MultiParagraph mp(Backend(), AnnotatedString(s), Style(), d, dir, {});
                        return mp.Height();
                    };
                    m_LineHeights = std::pair{ measure("H"), measure("H\nH") };
                }
                return *m_LineHeights;
            }

            // heightInLines: the min / max height for minLines / maxLines.
            ui::Constraints HeightInLines(const ui::Density& d, ui::LayoutDirection dir, ui::Constraints c) {
                const int minLines = std::max(1, params.options.minLines), maxLines = params.options.maxLines;
                if (minLines == 1 && maxLines == INT_MAX) return c;
                const auto [first, second] = LineHeights(d, dir);
                const float lineHeight = second - first;
                int minH = minLines == 1 ? 0 : int(std::lround(first + lineHeight * float(minLines - 1)));
                int maxH = maxLines == INT_MAX ? ui::Constraints::Infinity : int(std::lround(first + lineHeight * float(maxLines - 1)));
                if (c.HasBoundedHeight()) {
                    minH = std::clamp(minH, c.minHeight, c.maxHeight);
                    if (maxH != ui::Constraints::Infinity) maxH = std::clamp(maxH, c.minHeight, c.maxHeight);
                }
                ui::Constraints out = c;
                out.minHeight = std::max(c.minHeight, minH);
                if (maxH != ui::Constraints::Infinity) out.maxHeight = std::min(c.maxHeight, std::max(out.minHeight, maxH));
                return out;
            }

            MeasureResult Measure(MeasureScope& s, Measurable& m, const Constraints& in) override {
                UpdateDynamicStyle();
                // isTextLookaheadOptimizationEnabled: the text is laid out once, for where it is
                // going; the approach only constrains and aligns that layout.
                if (s.IsLookingAhead()) m_LookaheadConstraints = in;
                const ui::Constraints c = HeightInLines(s, s.Direction(), m_LookaheadConstraints.value_or(in));
                auto result = Layout(s, s.Direction(), c);
                const bool changed = std::exchange(m_Drawn, result) != result;
                if (params.links) {
                    params.links->layout = result;
                    params.links->owner = Owner() ? Owner()->GetOwner() : nullptr;
                }
                if (params.selection) params.selection->UpdateTextLayout(result);
                if (changed) InvalidateDraw();
                if (params.options.onTextLayout && (changed || m_ReportLayout)) params.options.onTextLayout(*result);
                m_ReportLayout = false;
                const ui::IntSize size = result->Size();
                int w = c.ConstrainWidth(size.width), h = std::clamp(std::max(size.height, c.minHeight), c.minHeight, c.maxHeight);
                const bool approaching = m_LookaheadConstraints && !(*m_LookaheadConstraints == in);
                float offset = 0;
                if (approaching) {
                    const int textWidth = w;
                    w = in.ConstrainWidth(w);
                    h = in.ConstrainHeight(h);
                    offset = AlignmentOffset(Style().paragraph.textAlign, s.Direction(), w - textWidth);
                }
                if (std::exchange(m_OffsetX, offset) != offset) InvalidateDraw();
                if (!s.IsLookingAhead() && params.selection) params.selection->UpdateInLookaheadTransition(approaching);
                // The content (link boxes) lays out over the text.
                Placeable& content = m.Measure(ui::Constraints::Fixed(w, h));
                return s.Layout(w, h, [&content, x = RoundJava(offset)](PlacementScope& p) { p.Place(content, x, 0); },
                                { { &FirstBaseline, RoundJava(result->FirstBaseline()) }, { &LastBaseline, RoundJava(result->LastBaseline()) } });
            }

            // calculateAlignmentOffset.
            static float AlignmentOffset(text::TextAlign align, ui::LayoutDirection dir, int space) {
                const bool ltr = dir == ui::LayoutDirection::Ltr;
                switch (align) {
                    case text::TextAlign::Center: return float(space) / 2;
                    case text::TextAlign::Right: return float(space);
                    case text::TextAlign::Left: return 0;
                    case text::TextAlign::End: return ltr ? float(space) : 0;
                    default: return ltr ? 0 : float(space);
                }
            }

            int MinIntrinsicWidth(MeasureScope& s, Measurable&, int) override {
                UpdateDynamicStyle();
                Layout(s, s.Direction(), {});
                return int(std::ceil(m_Intrinsics ? m_Intrinsics->minWidth : 0));
            }
            int MaxIntrinsicWidth(MeasureScope& s, Measurable&, int) override {
                UpdateDynamicStyle();
                Layout(s, s.Direction(), {});
                return int(std::ceil(m_Intrinsics ? m_Intrinsics->maxWidth : 0));
            }
            int MinIntrinsicHeight(MeasureScope& s, Measurable&, int w) override {
                UpdateDynamicStyle();
                return Layout(s, s.Direction(), { 0, w, 0, ui::Constraints::Infinity })->Size().height;
            }
            int MaxIntrinsicHeight(MeasureScope& s, Measurable& m, int w) override { return MinIntrinsicHeight(s, m, w); }

            void Draw(ContentDrawScope& s) override {
                // The content was placed at the rounded offset; it moves by what is left, so odd
                // centred widths don't jitter against a moving parent.
                const float rest = m_OffsetX - float(RoundJava(m_OffsetX));
                if (m_OffsetX != 0) {
                    s.Save();
                    s.Translate({ m_OffsetX, 0 });
                    DrawText(s);
                    s.Restore();
                    s.Save();
                    s.Translate({ rest, 0 });
                    s.DrawContent();
                    s.Restore();
                    return;
                }
                DrawText(s);
                s.DrawContent();
            }
            void DrawText(ContentDrawScope& s) {
                if (m_Drawn) {
                    const bool clip = m_Drawn->HasVisualOverflow() && params.options.overflow != TextOverflow::Visible;
                    if (params.selection) params.selection->Draw(s, clip);
                    if (clip) {
                        s.Save();
                        s.ClipRect({ 0, 0, float(m_Drawn->Size().width), float(m_Drawn->Size().height) });
                    }
                    // overrideColor: the producer's colour when it gives one (a brush still wins).
                    const TextStyle& current = Style();
                    const ui::Color color = params.options.colorProducer && !current.span.brush ? params.options.colorProducer() : ui::Color::Unspecified();
                    DrawAnnotationsBehind(s, *m_Drawn);
                    if (color.Specified()) {
                        TextStyle style = current;
                        style.span.color = color;
                        DrawTextLayout(s, *m_Drawn, style);
                    } else {
                        DrawTextLayout(s, *m_Drawn, current);
                    }
                    DrawAnnotationsOver(s, *m_Drawn);
                    if (clip) s.Restore();
                }
            }

            TextParams m_Previous;
            std::vector<std::pair<ui::Constraints, std::shared_ptr<TextLayoutResult>>> m_Layouts;
            std::optional<ParagraphIntrinsicWidths> m_Intrinsics;
            std::optional<std::pair<float, float>> m_LineHeights;
            ui::Density m_Density{ -1, -1 };
            ui::LayoutDirection m_Direction = ui::LayoutDirection::Ltr;
            int m_FontGeneration = 0;
            std::shared_ptr<TextLayoutResult> m_Drawn;
            std::optional<ui::Constraints> m_LookaheadConstraints;
            bool m_LookaheadDetached = false;
            bool m_ReportLayout = true;   // a new onTextLayout hears the layout it missed
            float m_OffsetX = 0;
        };

        Color Resolve(Color own, Color fallback) { return own.Specified() ? own : fallback; }

        // The colour a run draws in: its brush's colour if solid, else its colour, else the
        // style's; alpha multiplies a brush.
        Color RunColor(const SpanStyle& run, const SpanStyle& base) {
            const SpanStyle& s = run.brush || run.color.Specified() ? run : base;
            if (s.brush) {
                if (s.brush->kind != gfx::Brush::Kind::Solid || s.brush->colors.empty()) return Color::Unspecified();
                Color c = s.brush->colors.front();
                if (!std::isnan(s.alpha)) c = c.WithAlpha(c.Alpha() * s.alpha);
                return c;
            }
            return s.color.Specified() ? s.color : Color(0xFF000000u);
        }

        // Shadow.blurRadius to a Gaussian sigma (Skia's ConvertRadiusToSigma).
        float BlurSigma(float radius) { return radius > 0 ? 0.57735f * radius + 0.5f : 0; }
    }

    namespace {
        // drawAnnotationsBehind / drawAnnotationsOver: each draw annotation over its range.
        void DrawAnnotations(ui::DrawScope& s, const TextLayoutResult& layout, bool behind) {
            const AnnotatedString& text = layout.LayoutInput().text;
            const int length = text.Length();
            for (const auto& r : text.GetDrawAnnotations(0, length)) {
                const auto& block = behind ? r.item.drawBehind : r.item.drawOver;
                const int start = std::clamp(r.start, 0, length), end = std::clamp(r.end, start, length);
                if (!block || !*block || start >= end) continue;
                text::DrawAnnotationScope scope{ s, layout, start, end };
                (*block)(scope);
            }
        }
    }
    void DrawAnnotationsBehind(ui::DrawScope& s, const TextLayoutResult& layout) { DrawAnnotations(s, layout, true); }
    void DrawAnnotationsOver(ui::DrawScope& s, const TextLayoutResult& layout) { DrawAnnotations(s, layout, false); }

    void DrawTextLayout(ui::DrawScope& s, const TextLayoutResult& layout, const TextStyle& style) {
        const SpanStyle& base = style.span;
        for (const auto& info : layout.Paragraphs().Paragraphs()) {
            const text::Paragraph& p = *info.paragraph;
            const ParagraphData& d = p.Data();
            const ParagraphData& glyphs = p.DataDrawn(base.drawStyle);
            const auto runs = p.RunStyles();
            const Offset origin{ 0, info.top };
            auto runAt = [&](int i) -> const SpanStyle& { static const SpanStyle none; return i >= 0 && std::size_t(i) < runs.size() ? runs[std::size_t(i)] : none; };

            const bool contrast = s.HighContrastText();
            std::vector<Color> colors(runs.size());
            for (std::size_t i = 0; i < runs.size(); ++i) {
                colors[i] = RunColor(runs[i], base);
                // High contrast draws without shaders (simplifyPaint): a brush's first colour.
                if (contrast && !colors[i].Specified()) {
                    const SpanStyle& src = runs[i].brush || runs[i].color.Specified() ? runs[i] : base;
                    colors[i] = src.brush && !src.brush->colors.empty() ? src.brush->colors.front() : Color(0xFF000000u);
                }
            }

            // Layout.drawHighContrastBackground: behind each line's text, split where the
            // text's contrast colour changes; rounded, no padding.
            if (s.HighContrastTextBackground()) {
                const float density = layout.LayoutInput().density.density;
                for (std::size_t li = 0; li < d.lines.size(); ++li) {
                    const LineData& l = d.lines[li];
                    float left = 0, right = 0, size = 14;
                    std::optional<Color> bg;
                    auto flush = [&] {
                        if (bg && right > left)
                            s.DrawRoundRect(*bg, { origin.x + left, origin.y + l.top }, { right - left, l.bottom - l.top },
                                            text::HighContrastBackgroundRadius(size, density));
                        bg.reset();
                    };
                    for (const RunSegment& seg : d.segments) {
                        if (std::size_t(seg.line) != li) continue;
                        // Within the line's visible extent: no rectangle for its trailing spaces.
                        const float sl = std::max(seg.left, l.left), sr = std::min(seg.right, l.right);
                        if (sr <= sl) continue;
                        const Color tc = std::size_t(seg.run) < colors.size() ? colors[std::size_t(seg.run)] : Color(0xFF000000u);
                        if (!tc.Specified() || tc.Alpha() <= 0) continue;
                        const Color c = text::HighContrastBackgroundColor(tc);
                        if (bg && *bg == c) {
                            left = std::min(left, sl);
                            right = std::max(right, sr);
                            continue;
                        }
                        flush();
                        bg = c;
                        left = sl;
                        right = sr;
                        size = std::size_t(seg.run) < d.runSizes.size() ? d.runSizes[std::size_t(seg.run)] : 14.0f;
                    }
                    flush();
                }
            }

            // Backgrounds: the run's extent, line top to bottom.
            for (const RunSegment& seg : d.segments) {
                const Color bg = Resolve(runAt(seg.run).background, base.background);
                if (!bg.Specified() || bg.Alpha() <= 0 || std::size_t(seg.line) >= d.lines.size()) continue;
                const LineData& l = d.lines[std::size_t(seg.line)];
                s.DrawRect(bg, { origin.x + seg.left, origin.y + l.top }, { seg.right - seg.left, l.bottom - l.top });
            }

            // Bullets before the first line of their list item (CustomBulletSpan.drawLeadingMargin),
            // in the text's own colour, whatever the item's spans, unless they have a brush.
            for (const auto& b : layout.LayoutInput().text.Bullets()) {
                if (b.start != info.startIndex || b.start >= b.end || d.lines.empty()) continue;
                const ui::Density& dens = layout.LayoutInput().density;
                const float fontPx = p.Request().base.sizePx;
                const float w = text::BulletSizePx(b.item.width, fontPx, dens), h = text::BulletSizePx(b.item.height, fontPx, dens);
                const float gap = text::BulletSizePx(b.item.padding, fontPx, dens);
                if (std::isnan(w) || std::isnan(h) || std::isnan(gap)) continue;
                const float xStart = std::max(0.0f, std::round(p.Request().indentFirstPx) - std::round(w + gap));
                const LineData& l = d.lines[0];
                const bool rtl = layout.Paragraphs().ParagraphDirection(info.startIndex) == text::ResolvedTextDirection::Rtl;
                const float x = rtl ? p.Width() - xStart - w : xStart;
                gfx::Path path;
                if (b.item.shape) path = b.item.shape->CreateOutline({ w, h }, rtl ? ui::LayoutDirection::Rtl : ui::LayoutDirection::Ltr, dens).ToPath();
                else path.AddRoundRect(gfx::RoundRect::Uniform({ 0, 0, w, h }, std::min(w, h) / 2));
                const gfx::Brush brush = b.item.brush ? *b.item.brush : gfx::Brush::SolidColor(RunColor(SpanStyle{}, base));
                std::optional<gfx::Stroke> stroke;
                if (b.item.drawStyle.stroke) { stroke.emplace(); stroke->width = b.item.drawStyle.width; stroke->miter = b.item.drawStyle.miter; }
                s.Save();
                s.Translate({ origin.x + x, origin.y + (l.top + l.bottom) / 2 - h / 2 });
                s.DrawPath(path, brush, stroke ? &*stroke : nullptr, std::isnan(b.item.alpha) ? 1.0f : b.item.alpha);
                s.Restore();
            }

            // Shadows (blurred through a layer); none under high contrast (the looper goes).
            for (std::size_t i = 0; i < runs.size() && !contrast; ++i) {
                const auto& sh = runs[i].shadow ? runs[i].shadow : base.shadow;
                // Shadow.None (black, unmoved, not blurred: also what Lerp gives for two styles without
                // one) draws nothing.
                if (!sh || *sh == text::Shadow{} || sh->color.Alpha() <= 0) continue;
                std::vector<Color> only(runs.size(), Color::Transparent());
                for (std::size_t k = i; k < runs.size(); ++k) {
                    const auto& other = runs[k].shadow ? runs[k].shadow : base.shadow;
                    if (other && *other == *sh) only[k] = sh->color;
                }
                if (std::count_if(only.begin(), only.begin() + std::ptrdiff_t(i), [](Color c) { return c.Alpha() > 0; })) continue;
                const float sigma = BlurSigma(sh->blurRadius);
                if (sigma > 0) {
                    const float pad = sigma * 3;
                    s.BeginLayer({ -pad, origin.y - pad, p.Width() + pad, origin.y + d.height + pad }, 1);
                    s.DrawParagraph(glyphs, origin, Color::Transparent(), only);
                    s.EndLayerEffects({ { sigma, sigma, true } }, sh->offset);
                } else {
                    s.DrawParagraph(glyphs, { origin.x + sh->offset.x, origin.y + sh->offset.y }, Color::Transparent(), only);
                }
            }

            // Glyphs in solid colours.
            s.DrawParagraph(glyphs, origin, Color::Transparent(), colors);

            // Underlines and strikethroughs of the runs `color` gives one for.
            const auto decorate = [&](const kiln::Function<std::optional<Color>(int run)>& color) {
                for (const RunSegment& seg : d.segments) {
                    const SpanStyle& run = runAt(seg.run);
                    const auto deco = run.textDecoration ? run.textDecoration : base.textDecoration;
                    if (!deco || *deco == text::TextDecoration::None || std::size_t(seg.line) >= d.lines.size()) continue;
                    const std::optional<Color> c = color(seg.run);
                    if (!c) continue;
                    const RunMetrics m = std::size_t(seg.run) < d.runMetrics.size() ? d.runMetrics[std::size_t(seg.run)] : RunMetrics{};
                    const float baseline = origin.y + d.lines[std::size_t(seg.line)].baseline + seg.baselineShift;
                    if (text::Contains(*deco, text::TextDecoration::Underline))
                        s.DrawRect(*c, { seg.left, baseline + m.underlinePosition }, { seg.right - seg.left, std::max(1.0f, m.underlineThickness) });
                    if (text::Contains(*deco, text::TextDecoration::LineThrough))
                        s.DrawRect(*c, { seg.left, baseline + m.strikePosition }, { seg.right - seg.left, std::max(1.0f, m.strikeThickness) });
                }
            };

            // Gradient brushes: the runs' glyphs and decorations as a mask for the brush. The text's
            // own runs over all its paragraphs (drawMultiParagraph), a span's over its paragraph.
            const auto styledBySpan = [&](std::size_t k) { return runs[k].brush || runs[k].color.Specified(); };
            for (std::size_t i = 0; i < runs.size() && !contrast; ++i) {
                const bool span = styledBySpan(i);
                const SpanStyle& src = span ? runs[i] : base;
                if (!src.brush || src.brush->kind == gfx::Brush::Kind::Solid) continue;
                std::vector<Color> mask(runs.size(), Color::Transparent());
                bool first = true;
                for (std::size_t k = 0; k < runs.size(); ++k) {
                    if (styledBySpan(k) != span) continue;
                    const SpanStyle& o = span ? runs[k] : base;
                    if (o.brush && *o.brush == *src.brush) { mask[k] = Color(0xFFFFFFFFu); if (k < i) first = false; }
                }
                if (!first) continue;
                const ui::Rect bounds{ 0, origin.y, p.Width(), origin.y + d.height };
                s.BeginLayer(bounds, 1);
                s.DrawParagraph(glyphs, origin, Color::Transparent(), mask);
                decorate([&](int run) { return run >= 0 && std::size_t(run) < mask.size() && mask[std::size_t(run)].Alpha() > 0 ? std::optional(mask[std::size_t(run)]) : std::nullopt; });
                s.Save();
                s.SetBlendMode(gfx::BlendMode::SrcIn);
                const float alpha = std::isnan(src.alpha) ? 1.0f : src.alpha;
                if (span) {
                    s.Translate(origin);
                    s.DrawRect(*src.brush, {}, { p.Width(), d.height }, alpha);
                } else {
                    s.DrawRect(*src.brush, {}, { layout.Paragraphs().Width(), layout.Paragraphs().Height() }, alpha);
                }
                s.Restore();
                s.EndLayer();
            }

            // The rest, in the run's colour.
            decorate([&](int run) -> std::optional<Color> {
                if (run < 0 || std::size_t(run) >= colors.size()) return Color(0xFF000000u);
                if (!colors[std::size_t(run)].Specified()) return std::nullopt;   // a brush's, drawn above
                return colors[std::size_t(run)];
            });
        }
    }

    namespace {
        using text::LinkAnnotation;
        using text::Range;

        // The visible part of a link (calculateVisibleLinkRange): none past the last line.
        std::optional<std::pair<int, int>> VisibleLinkRange(const Range<LinkAnnotation>& link, const TextLayoutResult& r) {
            if (r.LineCount() == 0) return std::nullopt;
            const int last = r.LineEnd(r.LineCount() - 1);
            if (link.start >= last) return std::nullopt;
            return std::pair{ link.start, std::min(link.end, last) };
        }

        // The link's geometry (TextLinkScope with isLinkPerformanceOptimizationEnabled, on by
        // default since androidx 65fb6f62fed): a link on one line takes its bounds from the boxes
        // of its visually outermost characters and the line's top and bottom; one that is also a
        // single bidi run is a single rectangle and is not clipped. Others are clipped to their
        // rectangles, relative to their (unrounded) bounds.
        struct LinkGeometry {
            std::vector<RectF> rects;      // empty: a single rectangle, no clip
            float pathLeft = 0, pathTop = 0;
            ui::IntOffset topLeft;
            ui::IntSize size;
        };
        bool SingleBidiDirection(int start, int end, const TextLayoutResult& r) {
            const auto direction = r.BidiRunDirection(start);
            for (int o = start + 1; o < end; ++o)
                if (r.BidiRunDirection(o) != direction) return false;
            return true;
        }
        std::optional<LinkGeometry> Geometry(const Range<LinkAnnotation>& link, const LinkShared& shared) {
            if (!shared.layout) return std::nullopt;
            const TextLayoutResult& r = *shared.layout;
            const auto range = VisibleLinkRange(link, r);
            if (!range || range->first >= range->second) return std::nullopt;
            const auto [start, end] = *range;
            LinkGeometry g;
            const bool singleLine = r.LineCount() == 1 || r.LineForOffset(start) == r.LineForOffset(end - 1);
            if (singleLine) {
                // getSingleLineBounds.
                const bool oneRun = SingleBidiDirection(start, end, r);
                const RectF first = r.BoundingBox(start);
                float left = first.x, right = first.x + first.w;
                for (int o = oneRun ? end - 1 : start + 1; o <= end - 1; ++o) {
                    const RectF b = r.BoundingBox(o);
                    left = std::min(left, b.x);
                    right = std::max(right, b.x + b.w);
                }
                const int line = r.LineForOffset(start);
                g.topLeft = { RoundJava(left), RoundJava(r.LineTop(line)) };
                g.size = { std::max(0, RoundJava(right) - g.topLeft.x), std::max(0, RoundJava(r.LineBottom(line)) - g.topLeft.y) };
                if (oneRun) return g;
            }
            g.rects = r.SelectionRects(start, end);
            if (g.rects.empty()) return std::nullopt;
            float l = INFINITY, t = INFINITY, rt = -INFINITY, b = -INFINITY;
            for (const RectF& x : g.rects) { l = std::min(l, x.x); t = std::min(t, x.y); rt = std::max(rt, x.x + x.w); b = std::max(b, x.y + x.h); }
            g.pathLeft = l;
            g.pathTop = t;
            if (!singleLine) {
                g.topLeft = { RoundJava(l), RoundJava(t) };
                g.size = { std::max(0, RoundJava(rt) - g.topLeft.x), std::max(0, RoundJava(b) - g.topLeft.y) };
            }
            return g;
        }

        // clipLink: the link's path relative to its bounds; a single rectangle is not clipped.
        struct LinkShape final : gfx::Shape {
            Range<LinkAnnotation> link;
            std::shared_ptr<LinkShared> shared;
            LinkShape(Range<LinkAnnotation> l, std::shared_ptr<LinkShared> s) : link(std::move(l)), shared(std::move(s)) {}
            gfx::Outline CreateOutline(ui::Size size, ui::LayoutDirection, const ui::Density&) const override {
                const auto g = Geometry(link, *shared);
                if (!g || g->rects.empty()) return { ui::Rect{ 0, 0, size.width, size.height } };
                gfx::Path p;
                for (const RectF& r : g->rects) p.AddRect({ r.x - g->pathLeft, r.y - g->pathTop, r.x + r.w - g->pathLeft, r.y + r.h - g->pathTop });
                return { std::move(p) };
            }
        };

        void HandleLink(const LinkAnnotation& link, ui::Owner* owner) {
            if (link.listener && *link.listener) { (*link.listener)(link); return; }
            if (link.kind == LinkAnnotation::Kind::Url && owner) owner->OpenUri(link.url);
        }

        std::optional<SpanStyle> MergeOrUse(std::optional<SpanStyle> a, const std::optional<SpanStyle>& b) {
            if (!b) return a;
            return a ? std::optional(a->Merge(*b)) : b;
        }
    }

    void AppendInlineContent(text::AnnotatedStringBuilder& b, const std::string& id, const std::string& alternateText) {
        b.WithAnnotation(kInlineContentTag, id, [&] { b.Append(alternateText); });
    }

    void BasicText(const AnnotatedString& text, const Modifier& modifier, TextStyle style, BasicTextOptions options, rt::Key key) {
        // Inside a SelectionContainer: a selectable with an id that survives re-creation.
        auto* comp = &rt::Composition::Here();
        const auto registrar = comp->Read(selection::LocalSelectionRegistrar);
        const std::int64_t selectableId = rt::RememberSaveable<std::int64_t>(
            [&] { return registrar ? registrar->NextSelectableId() : selection::kInvalidSelectableId; }, rt::AutoSaver<std::int64_t>(),
            rt::Keys(registrar.get()));
        std::shared_ptr<SelectionController> selectionController;
        Modifier selectionModifier = modifier;
        if (registrar) {
            const Color background = comp->Read(LocalTextSelectionColors).backgroundColor;
            selectionController = comp->Remember<std::shared_ptr<SelectionController>>([&] {
                auto c = std::make_shared<SelectionController>();
                c->selectableId = selectableId;
                c->registrar = registrar;
                c->backgroundColor = background;
                return c;
            }, rt::Keys(registrar.get(), selectableId, background.argb));
            selectionController->pinnable = comp->Read(ui::LocalPinnableContainer);
            selectionModifier = PointerHoverIcon(selection::SelectionGestures(modifier, registrar, selectableId, [c = selectionController] { return c->Coordinates(); }),
                                                 PointerIcon::Text);
        }
        std::vector<Range<LinkAnnotation>> links;
        for (auto& l : text.GetLinkAnnotations(0, text.Length()))
            if (l.start != l.end) links.push_back(std::move(l));
        // resolveInlineContent: the inline content ranges with content for their id.
        struct Inline { int start, end; kiln::Function<void(const std::string&)> children; std::string alternate; };
        std::vector<text::Range<text::Placeholder>> placeholders;
        std::vector<Inline> inlines;
        if (!options.inlineContent.empty())
            for (const auto& a : text.GetStringAnnotations(kInlineContentTag, 0, text.Length())) {
                auto it = options.inlineContent.find(a.item);
                if (it == options.inlineContent.end() || a.start >= a.end) continue;
                placeholders.push_back({ it->second.placeholder, a.start, a.end, {} });
                inlines.push_back({ a.start, a.end, it->second.children, text.SubSequence(a.start, a.end).Text() });
            }
        std::sort(placeholders.begin(), placeholders.end(), [](const auto& x, const auto& y) { return x.start < y.start; });
        std::sort(inlines.begin(), inlines.end(), [](const auto& x, const auto& y) { return x.start < y.start; });
        // Text with its link and TTS spans for accessibility.
        std::vector<ui::TextSpanSemantics> spans;
        for (const auto& t : text.GetTtsAnnotations(0, text.Length()))
            if (t.start < t.end) spans.push_back({ ui::TextSpanSemantics::Kind::Tts, 0, t.start, t.end, t.item.verbatim, {} });
        Modifier m = Semantics(selectionModifier, [plain = text.Text(), spans, links](SemanticsConfiguration& c) {
            c.text.push_back(plain);
            c.textSpans = spans;
            for (const auto& l : links) {
                if (l.item.kind == LinkAnnotation::Kind::Url && !(l.item.listener && *l.item.listener))
                    c.textSpans.push_back({ ui::TextSpanSemantics::Kind::Url, 0, l.start, l.end, l.item.url, {} });
                else
                    c.textSpans.push_back({ ui::TextSpanSemantics::Kind::Clickable, 0, l.start, l.end, l.item.url,
                                            [link = l.item] { if (link.listener && *link.listener) (*link.listener)(link); } });
            }
        });
        if (links.empty() && inlines.empty()) {
            Box(m.With<TextNode>(TextParams{ text, std::move(style), std::move(options), nullptr, {}, selectionController }), Alignment::TopStart(), false, {}, key);
            return;
        }

        // A child scope: hover / press / focus changes recompose only it.
        rt::Composition::Here().Child([text, m, selectionController, style = std::move(style), options = std::move(options), links = std::move(links),
                                           placeholders = std::move(placeholders), inlines = std::move(inlines)]() mutable {
            auto* c = &rt::Composition::Here();
            // TextLinkScope: each link's style, merged with its focused / hovered / pressed
            // styles while those hold, goes in right after the link (so later spans still win).
            std::vector<std::shared_ptr<MutableInteractionSource>> sources;
            for (std::size_t i = 0; i < links.size(); ++i) sources.push_back(RememberInteractionSource(rt::Key(int(i))));
            auto shared = c->Remember<std::shared_ptr<LinkShared>>([] { return std::make_shared<LinkShared>(); });
            std::vector<Range<text::Annotation>> annotations;
            std::size_t index = 0;
            for (const auto& a : text.Annotations()) {
                annotations.push_back(a);
                const auto* link = std::get_if<LinkAnnotation>(&a.item);
                if (!link || a.start == a.end) continue;
                const auto& source = sources[index++];
                const auto& st = link->styles;
                if (!st.style && !st.focusedStyle && !st.hoveredStyle && !st.pressedStyle) continue;
                std::optional<SpanStyle> merged = st.style;
                if (source->IsFocused()) merged = MergeOrUse(merged, st.focusedStyle);
                if (source->IsHovered()) merged = MergeOrUse(merged, st.hoveredStyle);
                if (source->IsPressed()) merged = MergeOrUse(merged, st.pressedStyle);
                annotations.push_back({ merged.value_or(SpanStyle{}), a.start, a.end, {} });
            }
            AnnotatedString styled(text.Text(), std::move(annotations));

            // Children: the link boxes, then the inline content, placed over the text.
            const std::size_t nLinks = links.size();
            auto policy = std::make_shared<ui::LambdaMeasurePolicy>([shared, links, nLinks](MeasureScope& s, std::span<Measurable* const> children, const Constraints& con) {
                std::vector<std::pair<Placeable*, std::optional<ui::IntOffset>>> placed;
                for (std::size_t i = 0; i < children.size(); ++i) {
                    if (i < nLinks) {
                        const auto g = Geometry(links[i], *shared);
                        Placeable& p = children[i]->Measure(ui::Constraints::Fixed(g ? g->size.width : 0, g ? g->size.height : 0));
                        placed.emplace_back(&p, g ? std::optional(g->topLeft) : std::nullopt);
                        continue;
                    }
                    // TextMeasurePolicy: up to the placeholder's size, at its top-left.
                    std::optional<RectF> rect;
                    const std::size_t ph = i - nLinks;
                    if (shared->layout && ph < shared->layout->PlaceholderRects().size()) rect = shared->layout->PlaceholderRects()[ph];
                    Placeable& p = children[i]->Measure(rect ? ui::Constraints{ 0, int(std::floor(rect->w)), 0, int(std::floor(rect->h)) }
                                                             : ui::Constraints::Fixed(0, 0));
                    placed.emplace_back(&p, rect ? std::optional(ui::IntOffset{ RoundJava(rect->x), RoundJava(rect->y) }) : std::nullopt);
                }
                return s.Layout(con.minWidth, con.minHeight, [placed](PlacementScope& ps) {
                    for (auto& [p, at] : placed) if (at) ps.Place(*p, at->x, at->y);
                });
            });
            Layout(m.With<TextNode>(TextParams{ std::move(styled), style, options, shared, placeholders, selectionController }), policy, [text, links, sources, inlines, shared] {
                for (std::size_t i = 0; i < links.size(); ++i) {
                    const auto link = links[i];
                    ClickableOptions click;
                    click.interactionSource = sources[i];
                    click.useLocalIndication = false;
                    const std::string linkText = text.SubSequence(link.start, link.end).Text();
                    Modifier box = Semantics(Clip(Modifier{}, std::make_shared<LinkShape>(link, shared)),
                                             [linkText](SemanticsConfiguration& sc) { sc.text.push_back(linkText); sc.linkTestMarker = true; });
                    box = PointerHoverIcon(Hoverable(std::move(box), sources[i]), PointerIcon::Hand);
                    box = Clickable(std::move(box), [link, shared] { HandleLink(link.item, shared->owner); }, click);
                    Box(box, Alignment::TopStart(), false, {}, rt::Key(int(i)));
                }
                for (std::size_t i = 0; i < inlines.size(); ++i) {
                    const auto& in = inlines[i];
                    Box(Modifier{}, Alignment::TopStart(), false, [in] { if (in.children) in.children(in.alternate); }, rt::Key(int(1000000 + i)));
                }
            });
        }, key);
    }

    void BasicText(const std::string& text, const Modifier& modifier, TextStyle style, BasicTextOptions options, rt::Key key) {
        BasicText(AnnotatedString(text), modifier, std::move(style), std::move(options), key);
    }

    void BasicText(const AnnotatedString& text, kiln::Function<void(text::TextStyleScope&)> styleProvider, const Modifier& modifier, BasicTextOptions options,
                   rt::Key key) {
        options.styleProvider = std::move(styleProvider);
        BasicText(text, modifier, TextStyle{}, std::move(options), key);
    }

    void BasicText(const std::string& text, kiln::Function<void(text::TextStyleScope&)> styleProvider, const Modifier& modifier, BasicTextOptions options,
                   rt::Key key) {
        BasicText(AnnotatedString(text), std::move(styleProvider), modifier, std::move(options), key);
    }

}
