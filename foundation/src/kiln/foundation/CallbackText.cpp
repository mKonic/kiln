#include "kiln/foundation/CallbackText.h"


#include <stdexcept>
#include <utility>

namespace kiln::foundation {

    namespace {
        struct WithKeyboard final : InputTransformation {
            InputTransformationPtr inner;
            foundation::KeyboardOptions options;
            WithKeyboard(InputTransformationPtr i, foundation::KeyboardOptions o) : inner(std::move(i)), options(std::move(o)) {}
            std::optional<foundation::KeyboardOptions> KeyboardOptions() const override {
                const auto under = inner ? inner->KeyboardOptions() : std::nullopt;
                return under ? options.FillUnspecifiedValuesWith(*under) : options;
            }
            void ApplySemantics(ui::SemanticsConfiguration& c) const override { if (inner) inner->ApplySemantics(c); }
            void TransformInput(TextFieldBuffer& b) const override { if (inner) inner->TransformInput(b); }
        };

        TextMenuItemKind KindOf(const TextContextMenuComponent& c) {
            const auto key = KeyOf(c);
            if (!key) return TextMenuItemKind::Separator;
            namespace K = TextContextMenuKeys;
            if (*key == K::Cut) return TextMenuItemKind::Cut;
            if (*key == K::Copy) return TextMenuItemKind::Copy;
            if (*key == K::Paste) return TextMenuItemKind::Paste;
            if (*key == K::SelectAll) return TextMenuItemKind::SelectAll;
            if (*key == K::Autofill) return TextMenuItemKind::Autofill;
            if (*key == K::LookUp) return TextMenuItemKind::LookUp;
            if (std::holds_alternative<TextContextMenuTextClassificationItem>(c)) return TextMenuItemKind::Suggestion;
            return TextMenuItemKind::Custom;
        }
        const char kCustomItem = 0;
    }

    int TextEdit::Checked(int index) const {
        if (index < 0 || index >= ChangeCount()) throw std::out_of_range("TextEdit: there is no such change");
        return index;
    }
    std::string TextEdit::TextIn(TextRange range) const {
        const TextRange r = range.CoerceIn(0, Length());
        return ToUtf8(std::u16string_view(m_B->AsCharSequence()).substr(std::size_t(r.Min()), std::size_t(r.Length())));
    }
    void TextEdit::ReplaceRange(TextRange range, const std::string& text) {
        if (range.Min() < 0 || range.Max() > Length()) throw std::out_of_range("TextEdit: the range is outside the text");
        m_B->Replace(range.Min(), range.Max(), ToUtf16(text));
    }
    void TextEdit::ClearStyles(TextRange range) {
        const TextRange r{ range.Min(), range.Max() };
        for (const auto& s : m_B->GetSpanStyles(r)) m_B->RemoveStyle(s);
        for (const auto& s : m_B->GetParagraphStyles(r)) m_B->RemoveStyle(s);
    }

    void TextFieldStateEdit(TextFieldState& state, const kiln::Function<void(TextEdit&)>& edit) {
        state.Edit([&](TextFieldBuffer& b) { TextEdit e(b); edit(e); });
    }
    TextRange TextFieldStateSelection(const TextFieldState& state) { return state.Selection(); }
    void TextFieldStateSelect(TextFieldState& state, TextRange range) {
        state.Edit([&](TextFieldBuffer& b) { b.SetSelectionCoerced(range.start, range.end); });
    }
    std::string TextFieldStateSelectedText(const TextFieldState& state) { return ToUtf8(state.Value().SelectedText()); }
    std::optional<TextRange> TextFieldStateComposition(const TextFieldState& state) { return state.Composition(); }
    void TextFieldStateClear(TextFieldState& state) { state.ClearText(); }
    bool TextFieldStateCanUndo(const TextFieldState& state) { return state.CanUndo(); }
    bool TextFieldStateCanRedo(const TextFieldState& state) { return state.CanRedo(); }
    void TextFieldStateUndo(TextFieldState& state) { state.Undo(); }
    void TextFieldStateRedo(TextFieldState& state) { state.Redo(); }
    void TextFieldStateClearUndoHistory(TextFieldState& state) { state.ClearUndoHistory(); }

    InputTransformationPtr InputBy(kiln::Function<void(TextEdit&)> transform) {
        return InputTransformationOf([f = std::move(transform)](TextFieldBuffer& b) { TextEdit e(b); f(e); });
    }
    InputTransformationPtr InputByValue(kiln::Function<std::string(const std::string&, const std::string&)> transform) {
        return ByValue([f = std::move(transform)](std::u16string_view current, std::u16string_view proposed) {
            return ToUtf16(f(ToUtf8(current), ToUtf8(proposed)));
        });
    }
    InputTransformationPtr InputAllCaps(const std::string& locale) { return AllCaps(locale); }
    InputTransformationPtr InputMaxLength(int length, bool refuse) { return refuse ? MaxLengthReject(length) : MaxLengthTrim(length); }
    InputTransformationPtr InputThen(InputTransformationPtr first, InputTransformationPtr next) {
        if (!first) return next;
        if (!next) return first;
        return Then(std::move(first), std::move(next));
    }
    InputTransformationPtr InputWithKeyboard(InputTransformationPtr transformation, KeyboardOptions keyboard) {
        return std::make_shared<const WithKeyboard>(std::move(transformation), std::move(keyboard));
    }
    OutputTransformationPtr OutputBy(kiln::Function<void(TextEdit&)> transform) {
        return OutputTransformationOf([f = std::move(transform)](TextFieldBuffer& b) { TextEdit e(b); f(e); });
    }

    void TextMenuScope::Item(const std::string& label, kiln::Function<void()> onClick, int icon, bool keepOpen) {
        m_S->Item({ &kCustomItem, m_Next++ }, label, [f = std::move(onClick), keepOpen](TextContextMenuSession& s) {
            if (f) f();
            if (!keepOpen) s.Close();
        }, icon);
    }
    std::optional<std::string> TextMenuScope::SelectedText() const {
        const auto& s = m_S->textSelection;
        if (!s) return std::nullopt;
        return ToUtf8(std::u16string_view(s->text).substr(std::size_t(s->start), std::size_t(s->end - s->start)));
    }
    Modifier TextMenuItems(Modifier m, kiln::Function<void(TextMenuScope&)> items) {
        return AppendTextContextMenuComponents(std::move(m), [f = std::move(items)](TextContextMenuBuilderScope& s) { TextMenuScope t(s); f(t); });
    }
    Modifier FilterTextMenu(Modifier m, kiln::Function<bool(TextMenuItemKind, const std::string&)> filter) {
        return FilterTextContextMenuComponents(std::move(m), [f = std::move(filter)](const TextContextMenuComponent& c) {
            const auto* item = std::get_if<TextContextMenuItem>(&c);
            return f(KindOf(c), item ? item->label : std::string());
        });
    }

    text::TextStyle TextStyleWith(const text::TextStyle& style, const TextStyleDetails& d) {
        text::TextStyle s = style;
        auto& span = s.span;
        auto& paragraph = s.paragraph;
        const auto set = [](auto& to, const auto& from) { if (from) to = from; };
        set(span.brush, d.brush);
        if (!std::isnan(d.brushAlpha)) span.alpha = d.brushAlpha;
        if (d.fontSize) span.fontSize = *d.fontSize;
        if (d.letterSpacing) span.letterSpacing = *d.letterSpacing;
        if (d.lineHeight) paragraph.lineHeight = *d.lineHeight;
        set(span.fontFamily, d.fontFamily);
        set(span.fontSynthesis, d.fontSynthesis);
        set(span.fontFeatureSettings, d.fontFeatures);
        if (d.baselineShift) span.baselineShift = text::BaselineShift{ *d.baselineShift };
        set(span.textGeometricTransform, d.transform);
        set(span.localeList, d.locales);
        set(span.shadow, d.shadow);
        set(span.drawStyle, d.drawStyle);
        if (d.direction != text::TextDirection::Unspecified) paragraph.textDirection = d.direction;
        set(paragraph.textIndent, d.indent);
        set(paragraph.lineHeightStyle, d.lineHeightStyle);
        if (d.lineBreak.IsSpecified()) paragraph.lineBreak = d.lineBreak;
        if (d.hyphens != text::Hyphens::Unspecified) paragraph.hyphens = d.hyphens;
        set(paragraph.textMotion, d.motion);
        if (d.includeFontPadding || d.emojiSupport) {
            auto p = paragraph.platformStyle.value_or(text::PlatformParagraphStyle{});
            if (d.includeFontPadding) p.includeFontPadding = *d.includeFontPadding;
            if (d.emojiSupport) p.emojiSupportMatch = *d.emojiSupport;
            paragraph.platformStyle = p;
        }
        return s;
    }

    namespace {
        text::AnnotatedString With(const text::AnnotatedString& text, text::DrawAnnotation drawn, int start, int end) {
            text::AnnotatedStringBuilder b(text);
            b.AddDrawAnnotation(std::move(drawn), start, end < 0 ? b.Length() : end);
            return b.ToAnnotatedString();
        }
    }
    text::AnnotatedString HighlightedText(const text::AnnotatedString& text, const TextHighlight& h, int start, int end) {
        text::BackgroundAnnotation b;
        b.color = h.color;
        b.colorProducer = h.colorNow;
        b.brush = h.brush;
        b.cornerRadius = h.cornerRadius;
        b.spread = { h.spreadLeft, h.spreadTop, h.spreadRight, h.spreadBottom };
        b.mergeLines = h.mergeLines;
        if (h.borderWidth) b.border = text::BackgroundAnnotation::Border{ .width = ui::Dp(*h.borderWidth), .color = h.borderColor, .colorProducer = h.borderColorNow, .brush = h.borderBrush };
        b.alpha = h.alpha;
        return With(text, text::MakeDrawAnnotation(std::move(b)), start, end);
    }
    text::AnnotatedString DrawnText(const text::AnnotatedString& text, kiln::Function<void(ui::DrawScope&, const text::TextLayoutResult&, TextRange)> onDraw,
                                    bool over, int start, int end) {
        text::DrawAnnotation::Block draw = [onDraw = std::move(onDraw)](text::DrawAnnotationScope& s) { onDraw(s.drawScope, s.textLayoutResult, TextRange(s.start, s.end)); };
        return With(text, over ? text::MakeDrawAnnotation({}, std::move(draw)) : text::MakeDrawAnnotation(std::move(draw)), start, end);
    }
    text::AnnotatedString LinkedText(const text::AnnotatedString& text, const TextLink& link, int start, int end) {
        const auto span = [](const std::optional<text::TextStyle>& s) { return s ? std::optional(s->span) : std::nullopt; };
        const text::TextLinkStyles styles{ span(link.style), span(link.focused), span(link.hovered), span(link.pressed) };
        text::AnnotatedStringBuilder b(text);
        const int to = end < 0 ? b.Length() : end;
        if (link.onClick)
            b.AddLink(text::LinkAnnotation::Clickable(link.target, styles, [f = link.onClick](const text::LinkAnnotation& l) { f(l.tag); }), start, to);
        else b.AddLink(text::LinkAnnotation::Url(link.target, styles), start, to);
        return b.ToAnnotatedString();
    }
    text::AnnotatedString BulletedText(const text::AnnotatedString& text, const TextBullet& o, int start, int end) {
        text::AnnotatedStringBuilder b(text);
        b.AddBullet(text::Bullet{ o.shape, o.width, o.height, o.padding, o.brush, o.alpha, o.drawStyle }, o.indentation, start, end < 0 ? b.Length() : end);
        return b.ToAnnotatedString();
    }

    text::TextStyle MixedTextStyle(const text::TextStyle& from, const text::TextStyle& to, float part) { return text::Lerp(from, to, part); }
    gfx::Brush MixedBrush(const gfx::Brush& from, const gfx::Brush& to, float part) { return gfx::Lerp(from, &to, part); }
    ShapePtr MixedShape(const ShapePtr& from, const ShapePtr& to, float part) { return Lerp(from, to, part); }

}
