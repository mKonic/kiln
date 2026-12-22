#pragma once

// Text for languages without C++ classes to derive from or templates: edits as calls on a handle,
// transformations made of callbacks, and the less common parts of a text style in one struct. The C
// API, kiln++ and Rust are generated from these. In C++ TextFieldState, TextFieldBuffer and the
// transformations themselves do the same. Offsets count UTF-16 units, as Compose's do.

#include <kiln/Function.h>

#include "kiln/foundation/Shapes.h"
#include "kiln/Internal.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/text/BasicTextField.h"
#include "kiln/foundation/text/TextFieldState.h"
#include "kiln/foundation/text/contextmenu/TextContextMenu.h"
#include "kiln/foundation/text/input/Transformations.h"
#include "kiln/text/TextStyle.h"

#include <cmath>
#include <optional>
#include <string>

namespace kiln::foundation {

    // --- Editing a field ------------------------------------------------------------------------

    // TextFieldBuffer: an edit going on, only valid in the callback that is given it. The selection
    // moves with the text.
    class TextEdit {
    public:
        KILN_INTERNAL explicit TextEdit(TextFieldBuffer& b) : m_B(&b) {}
        std::string Text() const { return m_B->ToString(); }
        int Length() const { return m_B->Length(); }
        std::string TextIn(TextRange range) const;
        void ReplaceRange(TextRange range, const std::string& text);
        void Insert(int at, const std::string& text) { ReplaceRange(TextRange(at), text); }
        void Append(const std::string& text) { ReplaceRange(TextRange(Length()), text); }
        void Remove(TextRange range) { ReplaceRange(range, {}); }
        // Changes only what differs, so that the cursor stays where it can.
        void SetText(const std::string& text) { m_B->SetTextIfChanged(ToUtf16(text)); }
        // As if nothing had been typed: what an input transformation does to refuse an edit.
        void Revert() { m_B->RevertAllChanges(); }

        TextRange Selection() const { return m_B->Selection(); }
        void Select(TextRange range) { m_B->SetSelection(range); }
        void SelectAll() { m_B->SelectAll(); }
        void PlaceCursor(int at) { m_B->SetSelection(TextRange(at)); }
        void PlaceCursorAtEnd() { m_B->PlaceCursorAtEnd(); }

        // Before this edit.
        std::string OriginalText() const { return ToUtf8(m_B->OriginalText()); }
        TextRange OriginalSelection() const { return m_B->OriginalSelection(); }
        // What the edit changed so far, in order: where it is now, and where it was in the original text.
        int ChangeCount() const { return m_B->Changes().ChangeCount(); }
        TextRange Change(int index) const { return m_B->Changes().Range(Checked(index)); }
        TextRange OriginalChange(int index) const { return m_B->Changes().OriginalRange(Checked(index)); }

        // The style of a part of the text; it moves and grows with it.
        void AddStyle(const text::TextStyle& style, TextRange range) { m_B->AddStyle(style.span, range.Min(), range.Max()); }
        // The style of whole paragraphs: their alignment, indent, line height...
        void AddParagraphStyle(const text::TextStyle& style, TextRange range) { m_B->AddStyle(style.paragraph, range.Min(), range.Max()); }
        // Takes away the styles that touch the range.
        void ClearStyles(TextRange range);

    private:
        int Checked(int index) const;
        TextFieldBuffer* m_B;
    };

    // Methods of the field's state. Reading what changes observes it.
    void TextFieldStateEdit(TextFieldState& state, const kiln::Function<void(TextEdit&)>& edit);
    TextRange TextFieldStateSelection(const TextFieldState& state);
    void TextFieldStateSelect(TextFieldState& state, TextRange range);
    std::string TextFieldStateSelectedText(const TextFieldState& state);
    // What the keyboard is still composing.
    std::optional<TextRange> TextFieldStateComposition(const TextFieldState& state);
    void TextFieldStateClear(TextFieldState& state);
    bool TextFieldStateCanUndo(const TextFieldState& state);
    bool TextFieldStateCanRedo(const TextFieldState& state);
    void TextFieldStateUndo(TextFieldState& state);
    void TextFieldStateRedo(TextFieldState& state);
    void TextFieldStateClearUndoHistory(TextFieldState& state);

    // --- What happens to text on its way in and out ----------------------------------------------

    // Each of the user's edits, before it counts: it can be changed, or refused with Revert.
    InputTransformationPtr InputBy(kiln::Function<void(TextEdit&)> transform);
    // The text to have, of the present one and the one the edit would make.
    InputTransformationPtr InputByValue(kiln::Function<std::string(const std::string& current, const std::string& proposed)> transform);
    InputTransformationPtr InputAllCaps(const std::string& locale = {});
    // Drops what goes past the length; or refuses the whole edit.
    InputTransformationPtr InputMaxLength(int length, bool refuse = false);
    InputTransformationPtr InputThen(InputTransformationPtr first, InputTransformationPtr next);
    // The same, asking for a keyboard; the field's own options come first.
    InputTransformationPtr InputWithKeyboard(InputTransformationPtr transformation, KeyboardOptions keyboard);
    // Changes what is shown, not the text: the spaces in a card number.
    OutputTransformationPtr OutputBy(kiln::Function<void(TextEdit&)> transform);

    // --- The menus of texts ----------------------------------------------------------------------

    // The entries of the menus that text shows (copy, paste ...).
    enum class TextMenuItemKind : std::uint8_t { Cut, Copy, Paste, SelectAll, Autofill, LookUp, Suggestion, Custom, Separator };
    class TextMenuScope {
    public:
        KILN_INTERNAL explicit TextMenuScope(TextContextMenuBuilderScope& s) : m_S(&s) {}
        // icon: an Android drawable's id. The menu closes after onClick unless keepOpen.
        void Item(const std::string& label, kiln::Function<void()> onClick, int icon = 0, bool keepOpen = false);
        void Separator() { m_S->Separator(); }
        // Never a password's.
        std::optional<std::string> SelectedText() const;
    private:
        TextContextMenuBuilderScope* m_S;
        int m_Next = 0;
    };
    // Entries for the menus of the texts and fields inside.
    Modifier TextMenuItems(Modifier m, kiln::Function<void(TextMenuScope&)> items);
    // Which entries those menus keep. The label is empty for the platform's own.
    Modifier FilterTextMenu(Modifier m, kiln::Function<bool(TextMenuItemKind kind, const std::string& label)> filter);

    // --- Drawn with a text ---------------------------------------------------------------------------

    // Behind a part of a text, rounded and over several lines when it is. Only drawn: a colour that changes
    // does not lay the text out again.
    struct TextHighlight {
        ui::Color color = ui::Color::Unspecified();         // one of these three
        kiln::Function<ui::Color()> colorNow;               // asked while drawing
        std::optional<gfx::Brush> brush;
        ui::Dp cornerRadius{ 0 };
        ui::Dp spreadLeft{ 0 }, spreadTop{ 0 }, spreadRight{ 0 }, spreadBottom{ 0 };     // past the letters, or less than them below 0
        bool mergeLines = true;                             // lines that touch are one shape
        std::optional<float> borderWidth;                   // dp; 0: a hairline
        ui::Color borderColor = ui::Color::Unspecified();   // one of these three
        kiln::Function<ui::Color()> borderColorNow;
        std::optional<gfx::Brush> borderBrush;
        float alpha = 1;
    };
    // The text with that part highlighted; end -1: to its end.
    text::AnnotatedString HighlightedText(const text::AnnotatedString& text, const TextHighlight& highlight, int start = 0, int end = -1);
    // The text with a drawing of your own behind that part, or over it: `layout` says where its letters are.
    text::AnnotatedString DrawnText(const text::AnnotatedString& text, kiln::Function<void(ui::DrawScope& scope, const text::TextLayoutResult& layout, TextRange range)> onDraw,
                                    bool over = false, int start = 0, int end = -1);
    // A link and how it looks: these styles add to the text's.
    struct TextLink {
        std::string target;                                 // an address, or with onClick any text
        std::optional<text::TextStyle> style, focused, hovered, pressed;
        kiln::Function<void(const std::string& target)> onClick;        // instead of opening the address
    };
    // The text with that part a link.
    text::AnnotatedString LinkedText(const text::AnnotatedString& text, const TextLink& link, int start = 0, int end = -1);
    // The mark before an item of a list. Sizes in em are parts of the text's size.
    struct TextBullet {
        ShapePtr shape;                                     // a circle
        text::TextUnit width = text::Em(0.25f), height = text::Em(0.25f), padding = text::Em(0.25f);
        std::optional<gfx::Brush> brush;                    // the text's colour
        float alpha = NAN;
        text::DrawStyle drawStyle;                          // filled, or an outline
        text::TextUnit indentation = text::Em(1);           // of the item
    };
    // The text with that part an item of a list: a paragraph of its own.
    text::AnnotatedString BulletedText(const text::AnnotatedString& text, const TextBullet& bullet, int start = 0, int end = -1);

    // --- Styles ------------------------------------------------------------------------------------

    // The parts of a TextStyle besides colour, weight, slant, alignment, decoration and background. What is not set comes from around it.
    struct TextStyleDetails {
        std::optional<gfx::Brush> brush;                  // a gradient, in place of the colour
        float brushAlpha = NAN;
        // These also in em: parts of the size around it, and of its own.
        std::optional<text::TextUnit> fontSize, letterSpacing, lineHeight;
        std::optional<text::FontFamily> fontFamily;
        std::optional<text::FontSynthesis> fontSynthesis;
        std::optional<std::string> fontFeatures;          // "tnum, smcp"
        std::optional<float> baselineShift;               // of the ascent: 0.5 superscript, -0.5 subscript
        std::optional<text::TextGeometricTransform> transform;
        std::optional<std::string> locales;               // "ja-JP,en"
        std::optional<text::Shadow> shadow;
        std::optional<text::DrawStyle> drawStyle;         // outlined letters
        // Of paragraphs.
        text::TextDirection direction = text::TextDirection::Unspecified;
        std::optional<text::TextIndent> indent;
        std::optional<text::LineHeightStyle> lineHeightStyle;
        text::LineBreak lineBreak;
        text::Hyphens hyphens = text::Hyphens::Unspecified;
        std::optional<text::TextMotion> motion;           // Animated: for text that is scaled or turned
        std::optional<bool> includeFontPadding;
        std::optional<text::EmojiSupportMatch> emojiSupport;
    };
    text::TextStyle TextStyleWith(const text::TextStyle& style, const TextStyleDetails& details);
    // What is `part` of the way from one to the other, 0 to 1: to animate between them.
    text::TextStyle MixedTextStyle(const text::TextStyle& from, const text::TextStyle& to, float part);
    gfx::Brush MixedBrush(const gfx::Brush& from, const gfx::Brush& to, float part);
    // The second, once past half way, when the two are of different kinds.
    ShapePtr MixedShape(const ShapePtr& from, const ShapePtr& to, float part);

}
