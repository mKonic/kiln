#include "kiln/foundation/CallbackTextParts.h"

#include "kiln/QuadRenderer.h"

namespace kiln::foundation {

    namespace {
        Rect ToRect(const RectF& r) { return { r.x, r.y, r.x + r.w, r.y + r.h }; }
        TextRange Of(std::pair<int, int> r) { return { r.first, r.second }; }
        struct ChosenSize final : TextAutoSize {
            kiln::Function<TextUnit(TextAutoSizeLayoutScope&, const ui::Constraints&, const text::AnnotatedString&)> choose;
            TextUnit GetFontSize(TextAutoSizeLayoutScope& scope, const ui::Constraints& c, const text::AnnotatedString& t) const override { return choose(scope, c, t); }
            bool Equals(const TextAutoSize& other) const override { return this == &other; }
        };
    }

    std::vector<Rect> TextSelectionRects(const text::TextLayoutResult& layout, TextRange range) {
        std::vector<Rect> out;
        for (const auto& r : layout.SelectionRects(range.Min(), range.Max())) out.push_back(ToRect(r));
        return out;
    }
    std::vector<Rect> TextLineBoxes(const text::TextLayoutResult& layout, TextRange range) { return layout.GetBoundingBoxesForRange(range.Min(), range.Max()); }
    std::vector<Rect> TextCharacterBoxes(const text::TextLayoutResult& layout, TextRange range) {
        std::vector<Rect> out;
        for (int i = range.Min(); i < range.Max(); ++i) out.push_back(ToRect(layout.BoundingBox(i)));
        return out;
    }
    void AddTextOutline(const text::TextLayoutResult& layout, TextRange range, gfx::Path& into) { into.AddPath(layout.GetPathForRange(range.Min(), range.Max())); }
    void AddRoundedTextOutline(const text::TextLayoutResult& layout, TextRange range, gfx::Path& into, Offset cornerRadius, bool mergeLines) {
        gfx::Path outline;
        layout.FillPathForRange(range.Min(), range.Max(), outline, cornerRadius, mergeLines);
        into.AddPath(outline);
    }
    TextRange TextWordAt(const text::TextLayoutResult& layout, int offset) { return Of(layout.WordBoundary(offset)); }
    TextRange TextRangeIn(const text::TextLayoutResult& layout, Rect rect, bool wholeWords, TextHeld held) {
        return Of(layout.RangeForRect(rect, wholeWords ? text::TextGranularity::Word : text::TextGranularity::Character,
                                      held == TextHeld::AllOfIt ? text::inclusion::ContainsAll() : held == TextHeld::ItsCenter ? text::inclusion::ContainsCenter() : text::inclusion::AnyOverlap()));
    }
    bool IsTextParagraphRtl(const text::TextLayoutResult& layout, int offset) { return layout.ParagraphDirection(offset) == text::ResolvedTextDirection::Rtl; }
    bool IsTextRtlAt(const text::TextLayoutResult& layout, int offset) { return layout.BidiRunDirection(offset) == text::ResolvedTextDirection::Rtl; }
    std::vector<Rect> TextInlineContentRects(const text::TextLayoutResult& layout) {
        std::vector<Rect> out;
        for (const auto& r : layout.PlaceholderRects()) out.push_back(r ? ToRect(*r) : Rect{});
        return out;
    }

    text::AnnotatedString StyledTextPart(const text::AnnotatedString& text, TextRange range) { return text.SubSequence(range.Min(), range.Max()); }
    void EachTextNote(const text::AnnotatedString& text, kiln::Function<void(const std::string&, const std::string&, TextRange)> visit) {
        for (const auto& n : text.GetStringAnnotations(0, text.Length())) visit(n.tag, n.item, TextRange(n.start, n.end));
    }
    void EachTextLink(const text::AnnotatedString& text, kiln::Function<void(const std::string&, bool, TextRange)> visit) {
        for (const auto& l : text.GetLinkAnnotations(0, text.Length())) {
            const bool url = l.item.kind == text::LinkAnnotation::Kind::Url;
            visit(url ? l.item.url : l.item.tag, url, TextRange(l.start, l.end));
        }
    }
    void EachTextStyle(const text::AnnotatedString& text, kiln::Function<void(const text::TextStyle&, bool, TextRange)> visit) {
        for (const auto& a : text.Annotations()) {
            text::TextStyle style;
            if (const auto* span = std::get_if<text::SpanStyle>(&a.item)) style.span = *span;
            else if (const auto* paragraph = std::get_if<text::ParagraphStyle>(&a.item)) style.paragraph = *paragraph;
            else continue;
            visit(style, std::holds_alternative<text::ParagraphStyle>(a.item), TextRange(a.start, a.end));
        }
    }
    text::AnnotatedString SpokenText(const text::AnnotatedString& text, const std::string& spoken) {
        text::AnnotatedStringBuilder b(text);
        b.AddTtsAnnotation({ spoken }, 0, b.Length());
        return b.ToAnnotatedString();
    }

    std::shared_ptr<const TextAutoSize> TextAutoSizeBy(kiln::Function<TextUnit(TextAutoSizeLayoutScope&, const ui::Constraints&, const text::AnnotatedString&)> choose) {
        auto size = std::make_shared<ChosenSize>();
        size->choose = std::move(choose);
        return size;
    }

    bool RequestFocusFrom(FocusRequester& requester, ui::FocusDirection direction) { return requester.RequestFocus(direction); }
    bool SaveFocusedChild(FocusRequester& requester) { return requester.SaveFocusedChild(); }
    bool RestoreFocusedChild(FocusRequester& requester) { return requester.RestoreFocusedChild(); }
    bool CaptureFocus(FocusRequester& requester) { return requester.CaptureFocus(); }
    namespace {
        FocusRequester* OrStay(FocusRequester* to) { return to ? to : ui::FocusProperties::Cancel(); }
        kiln::Function<void(ui::FocusEnterExitScope&)> Allowed(kiln::Function<bool(ui::FocusDirection)> allow) {
            if (!allow) return {};
            return [allow = std::move(allow)](ui::FocusEnterExitScope& s) { if (!allow(s.requestedFocusDirection)) s.CancelFocusChange(); };
        }
    }
    void SetCanFocus(ui::FocusProperties& of, bool canFocus) { of.canFocus = canFocus; }
    void MoveFocusTo(ui::FocusProperties& of, ui::FocusDirection direction, FocusRequester* to) {
        using D = ui::FocusDirection;
        switch (direction) {
            case D::Next: of.next = OrStay(to); return;
            case D::Previous: of.previous = OrStay(to); return;
            case D::Left: of.left = OrStay(to); return;
            case D::Right: of.right = OrStay(to); return;
            case D::Up: of.up = OrStay(to); return;
            case D::Down: of.down = OrStay(to); return;
            default: throw std::invalid_argument("The focus moves next, previous, left, right, up or down; use OnFocusEnter and OnFocusExit for a group");
        }
    }
    void MoveFocusToStart(ui::FocusProperties& of, FocusRequester* to) { of.start = OrStay(to); }
    void MoveFocusToEnd(ui::FocusProperties& of, FocusRequester* to) { of.end = OrStay(to); }
    void OnFocusEnter(ui::FocusProperties& of, kiln::Function<bool(ui::FocusDirection)> allow) { of.onEnter = Allowed(std::move(allow)); }
    void OnFocusExit(ui::FocusProperties& of, kiln::Function<bool(ui::FocusDirection)> allow) { of.onExit = Allowed(std::move(allow)); }
    void SetFocusRect(ui::FocusProperties& of, Rect area) { of.focusRect = area; }
    bool FreeFocus(FocusRequester& requester) { return requester.FreeFocus(); }

    std::vector<ui::Color> PicturePixels(const gfx::ImageBitmap& picture, int left, int top, int width, int height) {
        return picture.ToPixelMap(left, top, width, height).Buffer();
    }
    gfx::ImageBitmap ScaledPicture(const gfx::ImageBitmap& picture, int width, int height) { return picture.Scaled(width, height); }

}
