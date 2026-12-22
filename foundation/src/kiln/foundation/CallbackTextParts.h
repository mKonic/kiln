#pragma once

// Where the parts of a laid out text are, what a styled text holds, text that chooses its own size, and
// the pixels of pictures: as values and callbacks, for languages without C++'s classes and templates (the
// C API, kiln++ and Rust). In C++ TextLayoutResult, AnnotatedString, TextAutoSize and ImageBitmap do it.
// Offsets count UTF-16 units.

#include <kiln/Function.h>

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/text/TextAutoSize.h"
#include "kiln/foundation/text/input/TextFieldBuffer.h"
#include "kiln/graphics/Image.h"
#include "kiln/graphics/Path.h"
#include "kiln/text/Paragraph.h"
#include "kiln/text/TextStyle.h"
#include "kiln/ui/Focus.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace kiln::foundation {

    // --- A laid out text ------------------------------------------------------------------------------

    // What is highlighted when that part is selected, px in the text.
    std::vector<Rect> TextSelectionRects(const text::TextLayoutResult& layout, TextRange range);
    // A box around each line of that part, as tall as the line.
    std::vector<Rect> TextLineBoxes(const text::TextLayoutResult& layout, TextRange range);
    // A box around each character of it.
    std::vector<Rect> TextCharacterBoxes(const text::TextLayoutResult& layout, TextRange range);
    // The outline of its selection, or with rounded corners of its lines, added to `into`.
    void AddTextOutline(const text::TextLayoutResult& layout, TextRange range, gfx::Path& into);
    void AddRoundedTextOutline(const text::TextLayoutResult& layout, TextRange range, gfx::Path& into, Offset cornerRadius, bool mergeLines = true);
    // The word there: what a double tap selects.
    TextRange TextWordAt(const text::TextLayoutResult& layout, int offset);
    // From the first to the last character, or word, that a rectangle holds; empty at 0: none.
    enum class TextHeld : std::uint8_t { PartOfIt, ItsCenter, AllOfIt };
    TextRange TextRangeIn(const text::TextLayoutResult& layout, Rect rect, bool wholeWords = false, TextHeld held = TextHeld::PartOfIt);
    // Whether the paragraph, or the run of letters there, goes from the right to the left.
    bool IsTextParagraphRtl(const text::TextLayoutResult& layout, int offset);
    bool IsTextRtlAt(const text::TextLayoutResult& layout, int offset);
    // Where the inline content is, in its order; an empty rectangle for what did not fit.
    std::vector<Rect> TextInlineContentRects(const text::TextLayoutResult& layout);

    // --- A styled text --------------------------------------------------------------------------------

    // A part of it, with the styles, links and notes that are in it.
    text::AnnotatedString StyledTextPart(const text::AnnotatedString& text, TextRange range);
    // Each of its notes, links and styles, in the order they were added.
    void EachTextNote(const text::AnnotatedString& text, kiln::Function<void(const std::string& tag, const std::string& value, TextRange range)> visit);
    // `target`: the address, or the tag of a clickable part.
    void EachTextLink(const text::AnnotatedString& text, kiln::Function<void(const std::string& target, bool isUrl, TextRange range)> visit);
    void EachTextStyle(const text::AnnotatedString& text, kiln::Function<void(const text::TextStyle& style, bool ofParagraph, TextRange range)> visit);
    // Read out by a screen reader as `spoken`, not as it is written.
    text::AnnotatedString SpokenText(const text::AnnotatedString& text, const std::string& spoken);

    // --- Text that chooses its size ---------------------------------------------------------------------

    // Gives the size to use; try one with `scope`, and see whether the result overflows.
    std::shared_ptr<const TextAutoSize> TextAutoSizeBy(kiln::Function<TextUnit(TextAutoSizeLayoutScope& scope, const ui::Constraints& constraints, const text::AnnotatedString& text)> choose);

    // --- Focus --------------------------------------------------------------------------------------------

    // Coming from a side: what is there gets it. False when nothing could.
    bool RequestFocusFrom(FocusRequester& requester, ui::FocusDirection direction);
    // Remembers which element in it has the focus, and gives it back later.
    bool SaveFocusedChild(FocusRequester& requester);
    bool RestoreFocusedChild(FocusRequester& requester);
    // Holds the focus: it cannot go elsewhere until it is freed.
    bool CaptureFocus(FocusRequester& requester);
    bool FreeFocus(FocusRequester& requester);

    // --- The pixels of a picture --------------------------------------------------------------------------

    // Of a part of it, row by row; -1: to its edge.
    std::vector<ui::Color> PicturePixels(const gfx::ImageBitmap& picture, int left = 0, int top = 0, int width = -1, int height = -1);
    gfx::ImageBitmap ScaledPicture(const gfx::ImageBitmap& picture, int width, int height);

}
