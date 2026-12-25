#include "Check.h"
#include <kiln/Function.h>
#include "ToolbarHelpers.h"
#include "FakeText.h"
#include "kiln/foundation/text/TextMeasurer.h"

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/text/Paragraph.h"
#include "kiln/ui/Focus.h"
#include "kiln/runtime/Composition.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/Semantics.h"
#include "kiln/ui/Pointer.h"
#include "kiln/ui/Accessibility.h"
#include "kiln/ui/DrawInspection.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

using namespace kiln;
using namespace kiln::text;

namespace {
    // The handle popups: where each sits relative to its anchor (the layout it is called in).
    struct HandleAt {
        ui::IntOffset at;
        ui::IntOffset Position() const { return at; }
    };
    std::vector<HandleAt> PopupHandles(ui::Owner& owner) {
        std::vector<HandleAt> out;
        for (ui::PopupLayer* l : owner.Popups()) {
            const auto anchor = l->anchorBounds ? l->anchorBounds() : std::nullopt;
            if (!l->bounds || !anchor) continue;
            out.push_back({ { l->bounds->left - anchor->left, l->bounds->top - anchor->top } });
        }
        return out;
    }
}

namespace {
    using kiln::test::FakeText;
}

TEST(FontScalingIsNonlinearAboveOnePointZeroThree) {
    // Linear at 1 and below the threshold.
    CHECK_NEAR(ui::FontScaleSpToDp(1.0f, 14), 14, 1e-4f);
    CHECK_NEAR(ui::FontScaleSpToDp(1.02f, 10), 10.2f, 1e-4f);
    // The 2.0 table: small sizes double, large ones grow less.
    CHECK_NEAR(ui::FontScaleSpToDp(2.0f, 8), 16, 1e-4f);
    CHECK_NEAR(ui::FontScaleSpToDp(2.0f, 14), 26, 1e-4f);
    CHECK_NEAR(ui::FontScaleSpToDp(2.0f, 100), 100, 1e-4f);
    CHECK_NEAR(ui::FontScaleSpToDp(2.0f, 5), 10, 1e-4f);   // below the table: towards 0
    // Past the last table: linear.
    CHECK_NEAR(ui::FontScaleSpToDp(3.0f, 50), 150, 1e-3f);
    // Between tables: interpolated, under linear for large sizes.
    CHECK_NEAR(ui::FontScaleSpToDp(1.06f, 8), 8 * 1.06f, 0.05f);
    CHECK(ui::FontScaleSpToDp(1.06f, 100) < 106);
    CHECK_NEAR(ui::FontScaleSpToDp(1.9999f, 10), 20, 0.05f);
    // And back.
    CHECK_NEAR(ui::FontScaleDpToSp(2.0f, 26), 14, 1e-4f);
    const ui::Density d{ 2.0f, 1.5f };
    CHECK_NEAR(d.SpToPx(14), 44, 1e-3f);   // 22 dp at 1.5
}

TEST(FontMatcherFollowsCssWeightRules) {
    auto font = [](int w, FontStyle s = FontStyle::Normal) { Font f; f.path = std::to_string(w); f.weight = { w }; f.style = s; return f; };
    const std::vector<Font> fonts{ font(300), font(500), font(700), font(400, FontStyle::Italic) };
    // 400..500 looks up to 500 first.
    CHECK(MatchFont(fonts, FontWeight::W400(), FontStyle::Normal).front().weight == FontWeight::W500());
    // Above 500: heavier first.
    CHECK(MatchFont(fonts, FontWeight::W600(), FontStyle::Normal).front().weight == FontWeight::W700());
    // Below 400: lighter first.
    CHECK(MatchFont(fonts, FontWeight::W200(), FontStyle::Normal).front().weight == FontWeight::W300());
    CHECK(MatchFont(fonts, FontWeight::W100(), FontStyle::Normal).front().weight == FontWeight::W300());
    // The style wins over weight when any font has it.
    const auto italic = MatchFont(fonts, FontWeight::W800(), FontStyle::Italic);
    CHECK(italic.size() == 1 && italic.front().style == FontStyle::Italic);
    CHECK(MatchFont({}, FontWeight::W400(), FontStyle::Normal).empty());
}

TEST(SpanStylesFlattenIntoRuns) {
    AnnotatedStringBuilder b;
    b.Append("abcdef");
    SpanStyle bold;
    bold.fontWeight = FontWeight::Bold();
    SpanStyle red;
    red.color = ui::Color(0xFFFF0000u);
    b.AddStyle(bold, 1, 4);
    b.AddStyle(red, 2, 5);
    const auto runs = FlattenSpanStyles(b.ToAnnotatedString(), {});
    CHECK(runs.size() == 5);
    CHECK(runs[0].start == 0 && runs[0].end == 1 && !runs[0].item.fontWeight);
    CHECK(runs[1].start == 1 && runs[1].end == 2 && runs[1].item.fontWeight == FontWeight::Bold() && !runs[1].item.color.Specified());
    CHECK(runs[2].start == 2 && runs[2].end == 4 && runs[2].item.fontWeight && runs[2].item.color == red.color);
    CHECK(runs[3].start == 4 && runs[3].end == 5 && !runs[3].item.fontWeight && runs[3].item.color == red.color);
    CHECK(runs[4].start == 5 && runs[4].end == 6);
    // Equal neighbours join; empty text is one empty run.
    AnnotatedStringBuilder same;
    same.Append("abcd");
    same.AddStyle(bold, 0, 2);
    same.AddStyle(bold, 2, 4);
    CHECK(FlattenSpanStyles(same.ToAnnotatedString(), {}).size() == 1);
    CHECK(FlattenSpanStyles(AnnotatedString(""), {}).size() == 1);
}

TEST(ParagraphRequestsResolveSizesFontsAndLineHeight) {
    const ui::Density d{ 2.0f, 1.0f };
    AnnotatedStringBuilder b;
    b.Append("Hello world");
    SpanStyle big;
    big.fontSize = Sp(15.3f);
    b.AddStyle(big, 6, 11);
    TextStyle style = ResolveDefaults(TextStyle(Sp(14.3f)), ui::LayoutDirection::Ltr);
    style.paragraph.lineHeight = Sp(20);
    std::vector<SpanStyle> runStyles;
    const auto r = BuildParagraphRequest(b.ToAnnotatedString(), style, d, {}, &runStyles);
    CHECK(r.runs.size() == 2 && runStyles.size() == 2);
    CHECK_NEAR(r.base.sizePx, 28.6f, 1e-4f);         // the paragraph size is exact
    CHECK_NEAR(r.runs[0].sizePx, 28.6f, 1e-4f);
    CHECK_NEAR(r.runs[1].sizePx, 31.0f, 1e-4f);      // a span's rounds (AbsoluteSizeSpan)
    CHECK_NEAR(r.lineHeightPx, 40, 1e-4f);
    CHECK(!r.hasLineHeightStyle && r.lineHeightTrim == 0x11);
    CHECK(r.widthPx == 0 && r.textAlign == std::uint8_t(TextAlign::Start));
    // Run styles hold only what the spans set (colours come from the style when drawn).
    CHECK(!runStyles[0].fontSize.IsSpecified() && runStyles[1].fontSize == Sp(15.3f));
    // Em line heights scale the font size; nonlinear scaling keeps the sp multiplier.
    CHECK_NEAR(ResolveLineHeightPx(Em(1.5f), 20, d), 30, 1e-4f);
    const ui::Density big2{ 1.0f, 2.0f };
    CHECK_NEAR(ResolveLineHeightPx(Sp(28), big2.SpToPx(14), big2), 52, 1e-3f);   // 2x the 26 px font

    // Font files: the matched file, with synthesis as Compose and the platform apply it.
    Font regular;
    regular.path = "fonts/r.ttf";
    TextStyle bold = ResolveDefaults(TextStyle(Sp(14)), ui::LayoutDirection::Ltr);
    bold.span.fontFamily = FontFamily::Of({ regular });
    bold.span.fontWeight = FontWeight::Bold();
    bold.span.fontStyle = FontStyle::Italic;
    auto f = BuildParagraphRequest(AnnotatedString("x"), bold, d, {}).base.font;
    CHECK(f.kind == TextFontRequest::Kind::Asset && f.name == "fonts/r.ttf");
    CHECK(f.weight == 700 && f.italic && f.fakeBold && f.fakeItalic);
    CHECK(f.variationSettings == "'wght' 400, 'ital' 0");
    bold.span.fontSynthesis = FontSynthesis::None;
    f = BuildParagraphRequest(AnnotatedString("x"), bold, d, {}).base.font;
    CHECK(f.weight == 400 && !f.italic && !f.fakeBold && !f.fakeItalic);
    // A 600 request from a 500 file is asked for but not faked (under 200 apart).
    Font medium = regular;
    medium.weight = FontWeight::Medium();
    bold.span.fontFamily = FontFamily::Of({ medium });
    bold.span.fontSynthesis = FontSynthesis::All;
    bold.span.fontWeight = FontWeight::SemiBold();
    f = BuildParagraphRequest(AnnotatedString("x"), bold, d, {}).base.font;
    CHECK(f.weight == 600 && !f.fakeBold);
    // The bold-text setting shifts weights before matching.
    const ui::Density boldText{ 1.0f, 1.0f, 300 };
    CHECK(BuildParagraphRequest(AnnotatedString("x"), ResolveDefaults(TextStyle(Sp(14)), ui::LayoutDirection::Ltr), boldText, {}).base.font.weight == 700);
}

TEST(MultiParagraphStacksParagraphStyles) {
    FakeText backend;
    const ui::Density d{ 1.0f, 1.0f };
    AnnotatedStringBuilder b;
    b.Append("Hello\n");
    ParagraphStyle centred;
    centred.textAlign = TextAlign::Center;
    b.WithStyle(centred, [&] { b.Append("World wide"); });
    const AnnotatedString text = b.ToAnnotatedString();
    {
        MultiParagraph mp(&backend, text, TextStyle(Sp(20)), d, ui::LayoutDirection::Ltr, { 90, INFINITY, 0x7fffffff, TextOverflow::Clip });
        CHECK(mp.Paragraphs().size() == 2);
        CHECK(mp.Paragraphs()[1].startIndex == 6 && mp.Paragraphs()[1].endIndex == 16);
        CHECK(mp.Paragraphs()[1].paragraph->Request().textAlign == std::uint8_t(TextAlign::Center));
        CHECK(mp.Paragraphs()[0].paragraph->Request().textAlign == std::uint8_t(TextAlign::Start));
        // "Hello\n" has its own (empty) last line; "World wide" wraps at 90 px (10 px chars).
        CHECK(mp.LineCount() == 4);
        CHECK_NEAR(mp.Paragraphs()[1].top, 50, 1e-4f);
        CHECK_NEAR(mp.Height(), 100, 1e-4f);
        CHECK(mp.LineForOffset(0) == 0 && mp.LineForOffset(7) == 2 && mp.LineForOffset(16) == 3);
        CHECK(mp.LineStart(2) == 6 && mp.LineStart(3) == 15);
        CHECK_NEAR(mp.LineTop(3), 75, 1e-4f);
        CHECK(mp.LineForVerticalPosition(80) == 3);
        CHECK_NEAR(mp.FirstBaseline(), 20, 1e-4f);
        CHECK_NEAR(mp.LastBaseline(), 95, 1e-4f);
        CHECK(!mp.DidExceedMaxLines());
        // maxLines: a paragraph that fills them ends the layout.
        MultiParagraph two(&backend, text, TextStyle(Sp(20)), d, ui::LayoutDirection::Ltr, { 90, INFINITY, 2, TextOverflow::Clip });
        CHECK(two.Paragraphs().size() == 1 && two.DidExceedMaxLines() && two.LineCount() == 2);
    }
    // Paragraphs release their handles.
    CHECK(backend.released == backend.layouts);
}

TEST(MultiParagraphValidatesPlaceholdersEvenInTruncatedText) {
    FakeText backend;
    AnnotatedStringBuilder b;
    b.Append("one");
    b.WithStyle(ParagraphStyle{}, [&] { b.Append("two"); });
    b.WithStyle(ParagraphStyle{}, [&] { b.Append("six"); });
    const auto text = b.ToAnnotatedString();
    const TextStyle style(Sp(20));
    const ui::Density density{1, 1};
    const auto direction = ui::LayoutDirection::Ltr;
    const ParagraphConstraints singleLine{ 150, INFINITY, 1, TextOverflow::Clip };
    const Placeholder placeholder{Sp(10), Sp(10)};
    const std::array<Range<Placeholder>, 1> crossing{{{placeholder, 5, 7}}};
    CHECK_THROWS(MeasureIntrinsics(&backend, text, style, density, direction, crossing));
    CHECK_THROWS(MultiParagraph(&backend, text, style, density, direction, singleLine, crossing));

    const std::array<Range<Placeholder>, 2> valid{{{placeholder, 0, 1}, {placeholder, 6, 8}}};
    const MultiParagraph mp(&backend, text, style, density, direction, singleLine, valid);
    CHECK(mp.DidExceedMaxLines());
    CHECK_EQ(mp.PlaceholderRects().size(), 2u);
    CHECK(!mp.PlaceholderRects()[1]);
    CHECK_EQ(mp.BoundingBox(7).w, 0.f); // truncated paragraphs return the laid-out end caret
    std::vector<float> boxes;
    mp.FillBoundingBoxes(1, 8, boxes);
    CHECK_EQ(boxes.size(), 8u); // only the visible paragraph contributed boxes
}

TEST(LayoutTextSizesToIntrinsicsAndConstraints) {
    FakeText backend;
    TextLayoutInput in;
    in.text = AnnotatedString("Hi there");
    in.style = TextStyle(Sp(20));
    in.constraints = { 0, 200, 0, ui::Constraints::Infinity };
    // Short text: as wide as it is (8 chars of 10 px).
    auto r = LayoutText(&backend, in);
    CHECK(r.Size().width == 80 && r.Size().height == 25);
    CHECK(!r.HasVisualOverflow());
    // Long text: the max width, wrapped.
    in.text = AnnotatedString("Hi there, this wraps onto more lines");
    r = LayoutText(&backend, in);
    CHECK(r.Size().width == 200 && r.LineCount() == 2);
    // No soft wrap: one line, wider than allowed.
    in.softWrap = false;
    r = LayoutText(&backend, in);
    CHECK(r.LineCount() == 1 && r.Size().width == 200 && r.DidOverflowWidth());
    // Ellipsis without soft wrap: one line at the max width.
    in.overflow = TextOverflow::Ellipsis;
    r = LayoutText(&backend, in);
    CHECK(r.LineCount() == 1 && r.Paragraphs().Width() == 200);
    // maxLines and a height limit: overflow reported.
    in.softWrap = true;
    in.overflow = TextOverflow::Clip;
    in.maxLines = 1;
    r = LayoutText(&backend, in);
    CHECK(r.LineCount() == 1 && r.DidOverflowHeight());
    in.maxLines = 0x7fffffff;
    in.constraints.maxHeight = 30;
    r = LayoutText(&backend, in);
    CHECK(r.Size().height == 30 && r.DidOverflowHeight());
    // A fixed width is used as is.
    in.constraints = ui::Constraints::FixedWidth(150);
    r = LayoutText(&backend, in);
    CHECK(r.Size().width == 150 && r.Paragraphs().Width() == 150);
    // Intrinsics are measured once and reused.
    std::optional<ParagraphIntrinsicWidths> intr;
    in.constraints = {};
    LayoutText(&backend, in, &intr);
    CHECK(intr && std::abs(intr->maxWidth - 360) < 1e-3f && std::abs(intr->minWidth - 60) < 1e-3f);
}

namespace {
    // The link box over the text whose semantics text is `text`.
    const ui::LayoutNode* FindLinkBox(const ui::LayoutNode& n, const std::string& text) {
        ui::SemanticsConfiguration c;
        if (n.Parent() && ui::CalculateSemanticsConfiguration(const_cast<ui::LayoutNode&>(n), c) && c.text.size() == 1 && c.text[0] == text &&
            n.Children().empty())
            return &n;
        for (const auto* child : n.Children())
            if (const auto* r = FindLinkBox(*child, text)) return r;
        return nullptr;
    }
}

// TextLinkScope with the link performance optimizations (Compose's default since androidx
// 65fb6f62fed): a link on one line spans its characters' boxes and the line's top and bottom; a
// wrapped link spans its rectangles.
TEST(BasicTextLinkBoxesCoverTheirCharactersAndLines) {
    FakeText backend;
    ui::Owner owner;
    owner.SetDensity({ 1, 1 });
    owner.SetText(&backend);
    rt::Composition comp(owner.Root(), rt::Dispatcher::Main());
    AnnotatedStringBuilder b;
    b.Append("Go ");
    b.WithLink(LinkAnnotation::Url("https://a.example"), [&] { b.Append("one"); });
    b.Append(" xx ");
    b.WithLink(LinkAnnotation::Url("https://b.example"), [&] { b.Append("wrapped"); });
    const AnnotatedString text = b.ToAnnotatedString();   // "Go one xx wrapped": 17 chars of 10 px
    comp.SetContent([&] {
        foundation::Column(ui::Modifier{}, [&] {
            foundation::BasicText(text, foundation::Width(ui::Modifier{}, ui::Dp(120)), TextStyle(Sp(20)));
        });
    });
    comp.Recompose();
    owner.MeasureAndLayout({ 300, 200 });
    const ui::LayoutNode* one = FindLinkBox(owner.Root(), "one");
    const ui::LayoutNode* wrapped = FindLinkBox(owner.Root(), "wrapped");
    CHECK(one && wrapped);
    if (!one || !wrapped) return;
    // "one" at 30..60 on the first line (0..25).
    CHECK(one->PositionInRoot().x == 30 && one->PositionInRoot().y == 0);
    CHECK(one->Size().width == 30 && one->Size().height == 25);
    // "wrapped" starts at 100 on line 1 and goes on at 0 on line 2: its box spans both lines.
    CHECK(wrapped->PositionInRoot().y == 0);
    CHECK(wrapped->Size().height == 50);
    CHECK(wrapped->PositionInRoot().x == 0 && wrapped->Size().width == 120);
}

TEST(BasicTextLinksClickHoverAndOpenUris) {
    FakeText backend;
    ui::Owner owner;
    owner.SetDensity({ 1, 1 });
    owner.SetText(&backend);
    std::vector<std::string> opened;
    owner.SetUriHandler([&](const std::string& uri) { opened.push_back(uri); return true; });
    std::vector<int> icons;
    owner.SetPointerIconHost([&](int type) { icons.push_back(type); });
    rt::Composition comp(owner.Root(), rt::Dispatcher::Main());
    int clicks = 0;
    AnnotatedStringBuilder b;
    b.Append("Go to ");
    TextLinkStyles styles;
    SpanStyle underline;
    underline.textDecoration = TextDecoration::Underline;
    styles.hoveredStyle = underline;
    SpanStyle focusBg;
    focusBg.background = ui::Color(0xFF00FF00u);
    styles.focusedStyle = focusBg;
    b.WithLink(LinkAnnotation::Clickable("kiln", styles, [&](const LinkAnnotation& l) { if (l.tag == "kiln") ++clicks; }), [&] { b.Append("kiln"); });
    b.Append(" or ");
    b.WithLink(LinkAnnotation::Url("https://example.com"), [&] { b.Append("site"); });
    const AnnotatedString text = b.ToAnnotatedString();
    std::shared_ptr<TextLayoutResult> last;
    foundation::BasicTextOptions options;
    options.onTextLayout = [&](const TextLayoutResult& r) { last = std::make_shared<TextLayoutResult>(r); };
    comp.SetContent([&] { foundation::Column(ui::Modifier{}, [&] { foundation::BasicText(text, {}, TextStyle(Sp(20)), options); }); });
    comp.Recompose();
    owner.MeasureAndLayout({ 300, 100 });
    CHECK(last && last->Size().width == 180);   // 18 chars of 10 px

    std::int64_t t = 1000;
    auto send = [&](ui::PointerEventType type, float x, bool down) {
        ui::RawPointerEvent e;
        e.type = type;
        e.uptimeMillis = t += 20;
        e.buttons = down ? 1u : 0u;
        e.pointers.push_back({ 1, { x, 10 }, down, ui::PointerType::Mouse, {} });
        owner.ProcessPointer(e);
        rt::Dispatcher::Main().RunPending();
    };
    auto tap = [&](float x) { send(ui::PointerEventType::Press, x, true); send(ui::PointerEventType::Release, x, false); };
    tap(80);    // "kiln" spans 60..100
    CHECK_EQ(clicks, 1);
    tap(20);    // plain text
    CHECK_EQ(clicks, 1);
    tap(155);   // "site" spans 140..180: no listener, so the UriHandler opens it
    CHECK(opened.size() == 1 && opened[0] == "https://example.com");

    // Hover: the hand icon, and the hovered style (a re-layout with an underline span).
    send(ui::PointerEventType::Move, 80, false);
    CHECK(owner.CurrentPointerIcon() == 1002);
    comp.Recompose();
    owner.MeasureAndLayout({ 300, 100 });
    bool underlined = false;
    for (const auto& span : last->LayoutInput().text.SpanStyles())
        if (span.start == 6 && span.end == 10 && span.item.textDecoration == TextDecoration::Underline) underlined = true;
    CHECK(underlined);
    send(ui::PointerEventType::Move, 20, false);
    CHECK(owner.CurrentPointerIcon() == 1000);
    CHECK(icons.size() >= 2 && icons.back() == 1000);

    // Accessibility: the text node carries the link spans; each link is its own node.
    const ui::SemanticsNode root = owner.BuildSemanticsTree();
    CHECK(root.children.size() == 1);
    if (root.children.size() == 1) {
        const auto& textNode = root.children[0];
        CHECK(textNode.config.text.size() == 1 && textNode.config.textSpans.size() == 2);
        if (textNode.config.textSpans.size() == 2) {
            const auto& site = textNode.config.textSpans[1];
            CHECK(site.kind == ui::TextSpanSemantics::Kind::Url && site.value == "https://example.com" && site.start == 14 && site.end == 18);
            const auto& kiln = textNode.config.textSpans[0];
            CHECK(kiln.kind == ui::TextSpanSemantics::Kind::Clickable && kiln.start == 6);
            kiln.onClick();
        }
        CHECK(textNode.children.size() == 2 && textNode.children[0].config.text[0] == "kiln");
    }
    CHECK_EQ(clicks, 2);
    clicks = 1;

    // Keys: Tab focuses the first link (with its focused style), Enter follows it.
    auto key = [&](int code) {
        owner.DispatchKeyEvent(ui::KeyEvent{ code, ui::KeyEventType::KeyDown, 0 });
        owner.DispatchKeyEvent(ui::KeyEvent{ code, ui::KeyEventType::KeyUp, 0 });
        rt::Dispatcher::Main().RunPending();
        comp.Recompose();
        owner.MeasureAndLayout({ 300, 100 });
    };
    key(ui::keys::Tab);
    CHECK(owner.ActiveFocus() != nullptr);
    bool focusStyled = false;
    for (const auto& span : last->LayoutInput().text.SpanStyles())
        if (span.start == 6 && span.end == 10 && span.item.background == focusBg.background) focusStyled = true;
    CHECK(focusStyled);
    key(ui::keys::Enter);
    CHECK_EQ(clicks, 2);
    key(ui::keys::Tab);
    key(ui::keys::Enter);
    CHECK(opened.size() == 2);
}

TEST(BasicTextPlacesInlineContentInPlaceholders) {
    FakeText backend;
    ui::Owner owner;
    owner.SetDensity({ 1, 1 });
    owner.SetText(&backend);
    rt::Composition comp(owner.Root(), rt::Dispatcher::Main());
    AnnotatedStringBuilder b;
    b.Append("ab ");
    foundation::AppendInlineContent(b, "icon", "[i]");
    b.Append(" cd");
    const AnnotatedString text = b.ToAnnotatedString();
    std::string alternate;
    foundation::BasicTextOptions options;
    options.inlineContent["icon"] = { Placeholder{ Sp(30), Sp(16), PlaceholderVerticalAlign::AboveBaseline },
                                      [&](const std::string& alt) {
                                          alternate = alt;
                                          foundation::Box(foundation::Semantics(foundation::SizeMod(ui::Modifier{}, ui::Dp(30), ui::Dp(16)),
                                                                               [](ui::SemanticsConfiguration& c) { c.text.push_back("icon"); }));
                                      } };
    std::shared_ptr<TextLayoutResult> last;
    options.onTextLayout = [&](const TextLayoutResult& r) { last = std::make_shared<TextLayoutResult>(r); };
    comp.SetContent([&] { foundation::Column(ui::Modifier{}, [&] { foundation::BasicText(text, {}, TextStyle(Sp(20)), options); }); });
    comp.Recompose();
    owner.MeasureAndLayout({ 300, 100 });
    CHECK(alternate == "[i]");
    // "ab " is 30 px, the placeholder 30 px (its other two characters none), " cd" 30 px.
    CHECK(last && last->Size().width == 90);
    CHECK(last && last->PlaceholderRects().size() == 1 && last->PlaceholderRects()[0]);
    if (last && !last->PlaceholderRects().empty() && last->PlaceholderRects()[0]) {
        const RectF r = *last->PlaceholderRects()[0];
        CHECK_NEAR(r.x, 30, 1e-3f);
        CHECK_NEAR(r.y, 20 - 16, 1e-3f);   // above the baseline (at 20)
    }
    // The content sits in it.
    const ui::SemanticsNode root = owner.BuildSemanticsTree();
    bool found = false;
    kiln::Function<void(const ui::SemanticsNode&)> walk = [&](const ui::SemanticsNode& n) {
        if (!n.config.text.empty() && n.config.text[0] == "icon") {
            found = true;
            CHECK_NEAR(n.boundsInRoot.left, 30, 1e-3f);
            CHECK_NEAR(n.boundsInRoot.top, 4, 1e-3f);
            CHECK_NEAR(n.boundsInRoot.Width(), 30, 1e-3f);
        }
        for (const auto& c : n.children) walk(c);
    };
    walk(root);
    CHECK(found);
}

TEST(DownloadableFontsQueryTheProviderAndRelayoutOnArrival) {
    const Font lobster = Font::Google("Lobster Two", FontWeight::Bold(), FontStyle::Italic);
    CHECK(lobster.source == Font::Source::Downloadable);
    CHECK(lobster.path == "name=Lobster Two&weight=700&italic=1&besteffort=true");
    CHECK(lobster.provider.authority == "com.google.android.gms.fonts" && lobster.provider.certificates.size() == 2);
    TextStyle style = ResolveDefaults(TextStyle(Sp(14)), ui::LayoutDirection::Ltr);
    style.span.fontFamily = FontFamily::Of({ lobster });
    style.span.fontWeight = FontWeight::Bold();
    style.span.fontStyle = FontStyle::Italic;
    const auto f = BuildParagraphRequest(AnnotatedString("x"), style, {}, {}).base.font;
    CHECK(f.kind == TextFontRequest::Kind::Downloadable);
    CHECK(f.name.rfind("com.google.android.gms.fonts\ncom.google.android.gms\nname=Lobster Two", 0) == 0);
    CHECK(f.weight == 700 && f.italic && !f.fakeBold && !f.fakeItalic);

    // When fonts arrive, text lays out again.
    FakeText backend;
    ui::Owner owner;
    owner.SetDensity({ 1, 1 });
    owner.SetText(&backend);
    rt::Composition comp(owner.Root(), rt::Dispatcher::Main());
    comp.SetContent([&] { foundation::Column(ui::Modifier{}, [&] { foundation::BasicText("Hello", {}, style); }); });
    comp.Recompose();
    owner.MeasureAndLayout({ 300, 100 });
    const int before = backend.layouts;
    owner.MeasureAndLayout({ 300, 100 });
    CHECK_EQ(backend.layouts, before);
    owner.OnFontsChanged();
    owner.MeasureAndLayout({ 300, 100 });
    CHECK(backend.layouts > before);
}

#include "kiln/foundation/text/Selection.h"


namespace {
    // Two texts in a SelectionContainer: "Hello world" at y 0..25 and "Second line" at 25..50,
    // 10 px per character.
    struct SelectionHarness {
        FakeText backend;
        ui::Owner owner;
        rt::Composition comp{ owner.Root(), rt::Dispatcher::Main() };
        std::int64_t t = 1000;
        SelectionHarness() {
            owner.SetDensity({ 1, 1 });
            owner.SetText(&backend);
            owner.Config().longPressTimeoutMillis = 40;
        }
        void Pump() {
            rt::Dispatcher::Main().RunPending();
            comp.Recompose();
            owner.MeasureAndLayout({ 300, 200 });
        }
        void Run(kiln::Function<void()> content) {
            comp.SetContent(std::move(content));
            Pump();
        }
        void Send(ui::PointerType type, ui::PointerEventType kind, float x, float y, bool down, std::int64_t dt = 16, std::uint32_t meta = 0) {
            ui::RawPointerEvent e;
            e.type = kind;
            e.uptimeMillis = t += dt;
            e.buttons = down && type == ui::PointerType::Mouse ? 1u : 0u;
            e.metaState = meta;
            e.pointers.push_back({ 1, { x, y }, down, type, {} });
            owner.ProcessPointer(e);
            Pump();
        }
        void Wait(int ms) {
            rt::Dispatcher::Main().AdvanceTimeBy(std::chrono::milliseconds(ms));
            t += ms;
            Pump();
        }
        // The container's handle layer (its last child) and the handles in it.
        std::vector<HandleAt> Handles() { return PopupHandles(owner); }
    };
    void TwoTexts() {
        foundation::Column(ui::Modifier{}, [] {
            // "world" in bold: a copy carries its style.
            text::AnnotatedStringBuilder b;
            b.Append("Hello ");
            text::SpanStyle bold;
            bold.fontWeight = text::FontWeight::Bold();
            b.WithStyle(bold, [&] { b.Append("world"); });
            foundation::BasicText(b.ToAnnotatedString(), {}, TextStyle(Sp(20)));
            foundation::BasicText("Second line", {}, TextStyle(Sp(20)));
        });
    }
}

TEST(SelectionLongPressSelectsWordsAcrossTextsAndCopies) {
    SelectionHarness h;
    foundation::SelectionState* state = nullptr;
    h.Run([&] {
        auto& s = foundation::RememberSelectionState();
        state = &s;
        foundation::SelectionContainer(s, ui::Modifier{}, TwoTexts);
    });
    using ui::PointerEventType;
    using ui::PointerType;
    // Long press on "world": the word is selected, the toolbar waits for the gesture to end.
    h.Send(PointerType::Touch, PointerEventType::Press, 75, 10, true);
    h.Wait(80);
    CHECK(state->SelectedTexts().size() == 1 && state->SelectedTexts()[0].Text() == "world");
    CHECK(!h.owner.TextToolbarShown());
    // Dragging into the second text extends by words.
    h.Send(PointerType::Touch, PointerEventType::Move, 75, 30, true);
    h.Send(PointerType::Touch, PointerEventType::Move, 45, 35, true);
    CHECK(state->SelectedTexts().size() == 2);
    if (state->SelectedTexts().size() == 2) {
        CHECK(state->SelectedTexts()[0].Text() == "world");
        CHECK(state->SelectedTexts()[1].Text() == "Second");
    }
    h.Send(PointerType::Touch, PointerEventType::Release, 45, 35, false);
    // Released: the toolbar with Copy and Select all over the selection.
    CHECK(h.owner.TextToolbarShown());
    CHECK((tests::ToolbarIds(h.owner) == std::vector{ ui::TextToolbarItemId::Copy, ui::TextToolbarItemId::SelectAll }));
    CHECK(h.owner.TextToolbarRect().top >= 0 && h.owner.TextToolbarRect().bottom > 50);
    // Two handles, at the ends of the selection.
    const auto handles = h.Handles();
    CHECK_EQ(int(handles.size()), 2);
    if (handles.size() == 2) {
        CHECK_EQ(handles[0].Position().x, 60 - 25);   // the start handle's point at x 60, left of it
        CHECK_EQ(handles[0].Position().y, 25);
        CHECK_EQ(handles[1].Position().x, 60);        // after "Second", on its line's bottom
        CHECK_EQ(handles[1].Position().y, 50);
    }
    // Copy: the texts joined by a line break; touch mode clears the selection.
    CHECK(tests::ClickToolbar(h.owner, ui::TextToolbarItemId::Copy));
    h.Pump();
    CHECK(h.owner.ClipboardText() == std::optional<std::string>("world\nSecond"));
    const auto styled = h.owner.ClipboardAnnotatedText();
    const auto spans = styled ? styled->SpanStyles() : std::vector<text::Range<text::SpanStyle>>{};
    CHECK(spans.size() == 1);
    if (spans.size() == 1) {
        const auto& r = spans[0];
        CHECK(r.start == 0 && r.end == 5 && r.item.fontWeight == std::optional(text::FontWeight::Bold()));
    }
    CHECK(state->SelectedTexts().empty());
    CHECK(!h.owner.TextToolbarShown());
    CHECK(h.Handles().empty());
}

TEST(SelectionHandlesDragAndTapClears) {
    SelectionHarness h;
    foundation::SelectionState* state = nullptr;
    h.Run([&] {
        auto& s = foundation::RememberSelectionState();
        state = &s;
        foundation::SelectionContainer(s, ui::Modifier{}, TwoTexts);
    });
    using ui::PointerEventType;
    using ui::PointerType;
    h.Send(PointerType::Touch, PointerEventType::Press, 25, 10, true);
    h.Wait(80);
    h.Send(PointerType::Touch, PointerEventType::Release, 25, 10, false);
    CHECK(state->SelectedTexts().size() == 1 && state->SelectedTexts()[0].Text() == "Hello");
    // The end handle hangs below "Hello" (point at 50, 25); drag it down into the second text.
    const auto handles = h.Handles();
    CHECK_EQ(int(handles.size()), 2);
    h.Send(PointerType::Touch, PointerEventType::Press, 60, 35, true, 400);
    h.Send(PointerType::Touch, PointerEventType::Move, 60, 50, true);
    h.Send(PointerType::Touch, PointerEventType::Move, 32, 60, true);
    CHECK(state->SelectedTexts().size() == 2);
    if (state->SelectedTexts().size() == 2) CHECK(state->SelectedTexts()[0].Text() == "Hello world");
    CHECK(!h.owner.TextToolbarShown());   // hidden while a handle drags
    h.Send(PointerType::Touch, PointerEventType::Release, 32, 60, false);
    CHECK(h.owner.TextToolbarShown());
    // A tap (no slop) on the container clears the selection.
    h.Send(PointerType::Touch, PointerEventType::Press, 100, 40, true, 400);
    h.Send(PointerType::Touch, PointerEventType::Release, 100, 40, false);
    CHECK(state->SelectedTexts().empty());
    CHECK(!h.owner.TextToolbarShown());
}

TEST(SelectionMouseClicksShiftExtendAndCtrlC) {
    SelectionHarness h;
    foundation::SelectionState* state = nullptr;
    h.Run([&] {
        auto& s = foundation::RememberSelectionState();
        state = &s;
        foundation::SelectionContainer(s, ui::Modifier{}, TwoTexts);
    });
    using ui::PointerEventType;
    using ui::PointerType;
    // A double click selects a word.
    h.Send(PointerType::Mouse, PointerEventType::Press, 25, 10, true);
    h.Send(PointerType::Mouse, PointerEventType::Release, 25, 10, false);
    h.Send(PointerType::Mouse, PointerEventType::Press, 25, 10, true, 60);
    h.Send(PointerType::Mouse, PointerEventType::Release, 25, 10, false);
    CHECK(state->SelectedTexts().size() == 1 && state->SelectedTexts()[0].Text() == "Hello");
    CHECK(!h.owner.TextToolbarShown());   // no toolbar for a mouse
    CHECK(h.Handles().empty());
    // Shift-click extends by characters into the second text.
    h.Send(PointerType::Mouse, PointerEventType::Press, 30, 35, true, 400, ui::kMetaShift);
    h.Send(PointerType::Mouse, PointerEventType::Release, 30, 35, false, 16, ui::kMetaShift);
    CHECK(state->SelectedTexts().size() == 2);
    if (state->SelectedTexts().size() == 2) CHECK(state->SelectedTexts()[1].Text() == "Sec");
    // Ctrl+C copies.
    h.owner.DispatchKeyEvent(ui::KeyEvent{ 31, ui::KeyEventType::KeyDown, ui::kMetaCtrl });
    h.owner.DispatchKeyEvent(ui::KeyEvent{ 31, ui::KeyEventType::KeyUp, ui::kMetaCtrl });
    CHECK(h.owner.ClipboardText() == std::optional<std::string>("Hello world\nSec"));
    // A triple click selects the paragraph.
    h.Send(PointerType::Mouse, PointerEventType::Press, 25, 35, true, 400);
    h.Send(PointerType::Mouse, PointerEventType::Release, 25, 35, false);
    h.Send(PointerType::Mouse, PointerEventType::Press, 25, 35, true, 60);
    h.Send(PointerType::Mouse, PointerEventType::Release, 25, 35, false);
    h.Send(PointerType::Mouse, PointerEventType::Press, 25, 35, true, 60);
    h.Send(PointerType::Mouse, PointerEventType::Release, 25, 35, false);
    CHECK(state->SelectedTexts().size() == 1 && state->SelectedTexts()[0].Text() == "Second line");
}

TEST(SelectionStateSelectAllSkipsDisabledTexts) {
    SelectionHarness h;
    foundation::SelectionState* state = nullptr;
    h.Run([&] {
        auto& s = foundation::RememberSelectionState();
        state = &s;
        foundation::SelectionContainer(s, ui::Modifier{}, [] {
            foundation::Column(ui::Modifier{}, [] {
                foundation::BasicText("One", {}, TextStyle(Sp(20)));
                foundation::DisableSelection([] { foundation::BasicText("Two", {}, TextStyle(Sp(20))); });
                foundation::BasicText("Three", {}, TextStyle(Sp(20)));
            });
        });
    });
    CHECK(state->GetSelectableTexts().size() == 2);
    state->SelectAll();
    h.Pump();
    CHECK(state->SelectedTexts().size() == 2);
    if (state->SelectedTexts().size() == 2) {
        CHECK(state->SelectedTexts()[0].Text() == "One");
        CHECK(state->SelectedTexts()[1].Text() == "Three");
    }
    // select(range): over the texts end to end ("OneThree").
    state->Select(1, 5);
    h.Pump();
    CHECK(state->SelectedTexts().size() == 2);
    if (state->SelectedTexts().size() == 2) {
        CHECK(state->SelectedTexts()[0].Text() == "ne");
        CHECK(state->SelectedTexts()[1].Text() == "Th");
    }
    state->Clear();
    h.Pump();
    CHECK(state->SelectedTexts().empty());
}

TEST(SelectionGesturesSurviveParentRecomposition) {
    // A parent that recomposes (a ticking clock) hands the container new handler lambdas; the
    // running gesture handlers must not depend on the old ones.
    SelectionHarness h;
    rt::State<int> tick(0);
    foundation::SelectionState* state = nullptr;
    h.Run([&] {
        (void)tick.Get();
        auto& s = foundation::RememberSelectionState();
        state = &s;
        foundation::SelectionContainer(s, ui::Modifier{}, TwoTexts);
    });
    using ui::PointerEventType;
    using ui::PointerType;
    h.Send(PointerType::Touch, PointerEventType::Press, 100, 60, true);
    h.Send(PointerType::Touch, PointerEventType::Release, 100, 60, false);
    for (int i = 1; i <= 3; ++i) {
        tick.Set(i);
        h.Pump();
    }
    h.Send(PointerType::Touch, PointerEventType::Press, 75, 10, true, 400);
    h.Wait(80);
    h.Send(PointerType::Touch, PointerEventType::Release, 75, 10, false);
    CHECK(state->SelectedTexts().size() == 1 && state->SelectedTexts()[0].Text() == "world");
}

TEST(TranslationShowsTheSubstitutedTextAndContentCaptureSeesIt) {
    FakeText backend;
    ui::Owner owner;
    owner.SetDensity({ 2, 1.5f });
    owner.SetText(&backend);
    rt::Composition comp(owner.Root(), rt::Dispatcher::Main());
    std::shared_ptr<const TextLayoutResult> last;
    foundation::BasicTextOptions options;
    options.onTextLayout = [&](const TextLayoutResult& r) { last = std::make_shared<TextLayoutResult>(r); };
    comp.SetContent([&] { foundation::BasicText("Hello", {}, TextStyle(Sp(10)), options); });
    comp.Recompose();
    owner.MeasureAndLayout({ 300, 100 });
    auto& a11y = owner.Accessibility();
    auto& cc = a11y.ContentCapture();
    cc.SetEnabled(true);
    cc.OnStart();
    auto events = cc.TakeEvents();
    const auto appeared = std::find_if(events.begin(), events.end(), [](const ui::ContentCaptureEvent& e) {
        return e.kind == ui::ContentCaptureEvent::Kind::Appear && e.text == std::optional<std::string>("Hello");
    });
    CHECK(appeared != events.end());
    if (appeared != events.end()) {
        CHECK(appeared->className == std::optional<std::string>("android.widget.TextView"));
        CHECK(appeared->textSizePx && std::abs(*appeared->textSizePx - 30) < 1e-3f);   // 10sp at 2x and 1.5 font scale
    }
    CHECK(!events.empty() && events.back().kind == ui::ContentCaptureEvent::Kind::Flush);
    cc.CheckForChanges();   // the first copy: the text counts as new
    cc.TakeEvents();

    // A translation arrives and is shown: the text lays out the substitution.
    int id = ui::a11y::kInvalidId;
    for (const auto& [k, n] : a11y.Nodes()) if (!n.config.text.empty()) id = k;
    const auto requests = cc.TranslationRequests({ id });
    CHECK(requests.size() == 1 && requests[0].second == "Hello");
    cc.TranslationResponses({ { id, "Hallo Welt" } });
    cc.OnShowTranslation();
    comp.Recompose();
    owner.MeasureAndLayout({ 300, 100 });
    CHECK(last && last->LayoutInput().text.Text() == "Hallo Welt");
    const auto* node = a11y.Find(id);
    CHECK(node && node->config.textSubstitution == std::optional<std::string>("Hallo Welt") &&
          node->config.isShowingTextSubstitution == std::optional(true));
    const auto info = a11y.CreateNodeInfo(id);
    CHECK(info && info->text == std::optional<std::string>("Hallo Welt"));   // the shown text
    cc.OnHideTranslation();
    owner.MeasureAndLayout({ 300, 100 });
    CHECK(last && last->LayoutInput().text.Text() == "Hello");
    cc.OnClearTranslation();
    CHECK(a11y.Find(id) && !a11y.Find(id)->config.textSubstitution);
    // The text changing sends its new text.
    cc.CheckForChanges();
    cc.TakeEvents();
    cc.OnStop();
    events = cc.TakeEvents();
    CHECK(std::any_of(events.begin(), events.end(), [&](const ui::ContentCaptureEvent& e) {
        return e.kind == ui::ContentCaptureEvent::Kind::Disappear && e.id == id;
    }));
}

TEST(TextMeasurerCachesLayoutsByInput) {
    FakeText backend;
    kiln::foundation::TextMeasurer measurer(&backend, { 1, 1 }, kiln::ui::LayoutDirection::Ltr, 2);
    const TextStyle style(Sp(10));
    const auto a = measurer.Measure("hello world", style);
    const auto b = measurer.Measure("hello world", style);
    CHECK(a.SharedParagraphs() == b.SharedParagraphs());   // cached
    kiln::ui::Constraints narrow;
    narrow.maxWidth = 30;
    const auto c = measurer.Measure("hello world", style, kiln::text::TextOverflow::Clip, true, INT_MAX, narrow);
    CHECK(c.SharedParagraphs() != a.SharedParagraphs() && c.LineCount() > a.LineCount() && c.Size().width <= 30);
    // Past the cache size the oldest goes.
    measurer.Measure("x", style);
    measurer.Measure("y", style);
    CHECK(measurer.Measure("hello world", style).SharedParagraphs() != a.SharedParagraphs());
    // skipCache lays out again.
    CHECK(measurer.Measure("y", style, kiln::text::TextOverflow::Clip, true, INT_MAX, {}, std::nullopt, std::nullopt, true).SharedParagraphs() !=
          measurer.Measure("y", style).SharedParagraphs());
}

TEST(BulletListsIndentAndDrawAnnotationsDraw) {
    using namespace kiln::text;
    // withBulletList / withBulletListItem: each item is a paragraph indented by the list's
    // indentation (nested lists add theirs) with the list's bullet over it.
    AnnotatedStringBuilder b;
    b.WithBulletList([&](AnnotatedStringBuilder::BulletScope& list) {
        list.WithBulletListItem([&](AnnotatedStringBuilder& item) { item.Append("one"); });
        list.builder.WithBulletList(Em(1), Bullet::Default(), [&](AnnotatedStringBuilder::BulletScope& inner) {
            inner.WithBulletListItem([&](AnnotatedStringBuilder& item) { item.Append("two"); });
        });
    });
    const AnnotatedString text = b.ToAnnotatedString();
    const auto bullets = text.Bullets();
    CHECK(bullets.size() == 2 && bullets[0].start == 0 && bullets[0].end == 3 && bullets[1].start == 3 && bullets[1].end == 6);
    const auto paragraphs = text.ParagraphStyles();
    CHECK(std::any_of(paragraphs.begin(), paragraphs.end(), [](const auto& p) {
        return p.start == 3 && p.item.textIndent && p.item.textIndent->firstLine == Em(2);
    }));

    // An indent smaller than the bullet and its padding grows by what is missing.
    const ui::Density d{ 1, 1 };
    TextStyle style = ResolveDefaults(TextStyle(Sp(20)), ui::LayoutDirection::Ltr);
    AnnotatedStringBuilder tight;
    Bullet wide;
    wide.width = Sp(10);
    wide.padding = Sp(6);
    tight.AddBullet(wide, Sp(4), 0, 1);
    tight.Append("x");
    const auto r = BuildParagraphRequest(tight.ToAnnotatedString(), style, d, {});
    CHECK_NEAR(r.indentFirstPx, 16, 1e-4f);
    CHECK_NEAR(r.indentRestPx, 16, 1e-4f);

    // Draw annotations draw behind and over their range, through drawText.
    std::vector<std::string> order;
    AnnotatedStringBuilder drawn;
    drawn.Append("ab");
    drawn.WithDrawAnnotation(MakeDrawAnnotation([&](DrawAnnotationScope& s) { order.push_back("behind " + std::to_string(s.start) + "-" + std::to_string(s.end)); },
                                                [&](DrawAnnotationScope& s) { order.push_back("over " + std::to_string(s.textLayoutResult.LayoutInput().text.Length())); }),
                             [&] { drawn.Append("cd"); });
    const AnnotatedString annotated = drawn.ToAnnotatedString();
    CHECK(annotated.HasDrawAnnotations(0, 4) && !annotated.HasDrawAnnotations(0, 2));
    FakeText backend;
    kiln::foundation::TextMeasurer measurer(&backend, d, ui::LayoutDirection::Ltr);
    ui::ContentDrawScope scope(d, ui::LayoutDirection::Ltr, ui::DrawTarget{});
    kiln::foundation::DrawText(scope, measurer, annotated);
    CHECK(order == (std::vector<std::string>{ "behind 2-4", "over 4" }));
}

TEST(ABulletHasTheTextsColourNotItsItems) {
    struct Probe : ui::detail::DrawInspection {
        std::vector<gfx::Brush> brushes;
        void Path(const gfx::Matrix&, const gfx::Path&, const gfx::Brush& b, const gfx::Stroke*) override { brushes.push_back(b); }
    };
    SpanStyle red;
    red.color = ui::Color::Red();
    AnnotatedStringBuilder b;
    b.WithBulletList([&](AnnotatedStringBuilder::BulletScope& list) {
        list.WithBulletListItem([&](AnnotatedStringBuilder& item) { item.WithStyle(red, [&] { item.Append("one"); }); });
    });
    TextStyle style;
    style.span.color = ui::Color::Blue();
    const ui::Density d{ 1, 1 };
    FakeText backend;
    kiln::foundation::TextMeasurer measurer(&backend, d, ui::LayoutDirection::Ltr);
    ui::ContentDrawScope scope(d, ui::LayoutDirection::Ltr, ui::DrawTarget{});
    Probe probe;
    auto* previous = std::exchange(ui::detail::DrawInspection::current, &probe);
    kiln::foundation::DrawText(scope, measurer.Measure(b.ToAnnotatedString(), style));
    ui::detail::DrawInspection::current = previous;
    CHECK(probe.brushes.size() == 1 && probe.brushes[0] == gfx::Brush::SolidColor(ui::Color::Blue()));
}

TEST(AStyleBetweenTwoWithoutAShadowHasNone) {
    // Lerp gives Shadow.None (black at no offset, no blur), which must not be drawn: a label
    // on its way between two styles had black letters under its own.
    struct Probe : ui::detail::DrawInspection {
        int paragraphs = 0;
        void Paragraph(const gfx::Matrix&, ui::Rect) override { ++paragraphs; }
    };
    const ui::Density d{ 1, 1 };
    FakeText backend;
    kiln::foundation::TextMeasurer measurer(&backend, d, ui::LayoutDirection::Ltr);
    const auto draws = [&](const TextStyle& style) {
        AnnotatedStringBuilder b;
        b.Append("Name");
        ui::ContentDrawScope scope(d, ui::LayoutDirection::Ltr, ui::DrawTarget{});
        Probe probe;
        auto* previous = std::exchange(ui::detail::DrawInspection::current, &probe);
        kiln::foundation::DrawText(scope, measurer.Measure(b.ToAnnotatedString(), style));
        ui::detail::DrawInspection::current = previous;
        return probe.paragraphs;
    };
    CHECK_EQ(draws(Lerp(TextStyle{}, TextStyle{}, 0.5f)), 1);
    TextStyle shadowed;
    shadowed.span.shadow = Shadow{ ui::Color::Black(), { 1, 1 }, 0 };
    CHECK_EQ(draws(Lerp(TextStyle{}, shadowed, 0.5f)), 2);
}

TEST(TextBrushesCoverTheWholeText) {
    // AndroidMultiParagraphDraw: a text's gradient runs on through its paragraphs; a span's own
    // covers its paragraph.
    struct Probe : ui::detail::DrawInspection {
        std::vector<std::pair<ui::Rect, gfx::Brush>> brushes;   // in root pixels
        void BrushRectangle(const gfx::Matrix& m, ui::Rect r, const gfx::Brush& b, float) override { brushes.push_back({ r.Translate({ m.e, m.f }), b }); }
    };
    const gfx::Brush text = gfx::Brush::VerticalGradient({ ui::Color::Red(), ui::Color::Blue() }, 0, 100);
    const gfx::Brush span = gfx::Brush::VerticalGradient({ ui::Color::Green(), ui::Color::Black() }, 0, 10);
    SpanStyle own, colored;
    own.brush = span;
    colored.color = ui::Color::Green();
    AnnotatedStringBuilder b;
    b.WithStyle(ParagraphStyle{}, [&] { b.Append("one"); });
    b.WithStyle(ParagraphStyle{}, [&] { b.Append("two"); b.WithStyle(colored, [&] { b.Append("green"); }); });
    b.WithStyle(ParagraphStyle{}, [&] { b.WithStyle(own, [&] { b.Append("own"); }); });
    TextStyle style;
    style.span.brush = text;
    const ui::Density d{ 1, 1 };
    FakeText backend;
    kiln::foundation::TextMeasurer measurer(&backend, d, ui::LayoutDirection::Ltr);
    const TextLayoutResult layout = measurer.Measure(b.ToAnnotatedString(), style);
    const auto& paragraphs = layout.Paragraphs().Paragraphs();
    CHECK_EQ(int(paragraphs.size()), 3);
    if (paragraphs.size() != 3) return;
    ui::ContentDrawScope scope(d, ui::LayoutDirection::Ltr, ui::DrawTarget{});
    Probe probe;
    auto* previous = std::exchange(ui::detail::DrawInspection::current, &probe);
    kiln::foundation::DrawText(scope, layout);
    ui::detail::DrawInspection::current = previous;
    const ui::Rect whole{ 0, 0, layout.Paragraphs().Width(), layout.Paragraphs().Height() };
    CHECK_EQ(int(probe.brushes.size()), 3);
    if (probe.brushes.size() != 3) return;
    CHECK(probe.brushes[0].second == text && probe.brushes[0].first == whole);
    CHECK(probe.brushes[1].second == text && probe.brushes[1].first == whole);
    CHECK(probe.brushes[2].second == span && probe.brushes[2].first.top == paragraphs[2].top);
}

TEST(BasicTextStyleProviderRelaysOutOnlyForLayoutAttributes) {
    FakeText backend;
    ui::Owner owner;
    owner.SetDensity({ 1, 1 });
    owner.SetText(&backend);
    rt::Composition comp(owner.Root(), rt::Dispatcher::Main());
    rt::State<ui::Color> color{ ui::Color(0xFFFF0000u) };
    rt::State<float> size{ 10 };
    std::shared_ptr<TextLayoutResult> last;
    int provided = 0;
    foundation::BasicTextOptions options;
    options.onTextLayout = [&](const TextLayoutResult& r) { last = std::make_shared<TextLayoutResult>(r); };
    comp.SetContent([&] {
        foundation::Column(ui::Modifier{}, [&] {
            foundation::BasicText("hello", [&](TextStyleScope& s) {
                ++provided;
                s.SetColor(color.Get());
                s.SetFontSize(Sp(size.Get()));
            }, ui::Modifier{}, options);
        });
    });
    comp.Recompose();
    owner.MeasureAndLayout({ 300, 100 });
    CHECK(last && last->LayoutInput().style.span.fontSize == Sp(10) && last->Size().width == 25);   // 5 px a char at 10
    const auto first = last->SharedParagraphs();
    // A colour read by the provider: measured again (the read is observed), same layout.
    const int before = provided;
    color.Set(ui::Color(0xFF0000FFu));
    rt::Observation::ApplyChanges();
    owner.MeasureAndLayout({ 300, 100 });
    CHECK(provided > before && last->SharedParagraphs() == first);
    // A font size: a new layout.
    size.Set(20);
    rt::Observation::ApplyChanges();
    owner.MeasureAndLayout({ 300, 100 });
    CHECK(last->SharedParagraphs() != first && last->LayoutInput().style.span.fontSize == Sp(20) && last->Size().width == 50);

    // ReusableTextStyleScope: a colour clears the brush; the comparisons split layout from draw.
    ReusableTextStyleScope a, b;
    a.SetBrush(gfx::Brush::SolidColor(ui::Color(0xFF00FF00u)));
    a.SetAlpha(0.5f);
    a.SetColor(ui::Color(0xFF112233u));
    CHECK(!a.GetBrush() && std::isnan(a.GetAlpha()) && a.GetColor() == ui::Color(0xFF112233u));
    b.CopyFrom(a);
    b.SetTextDecoration(TextDecoration::Underline);
    CHECK(a.HasSameLayoutAffectingAttributes(b) && !a.HasSameDrawAffectingAttributes(b));
    b.SetBackground(ui::Color(0xFF000000u));   // counts as layout here, as in Compose
    CHECK(!a.HasSameLayoutAffectingAttributes(b));
    b.Reset();
    b.SetTextStyle(a.ToTextStyle());
    CHECK(a.HasSameLayoutAffectingAttributes(b) && a.HasSameDrawAffectingAttributes(b) && b.HasSameDrawAffectingAttributes(a.ToTextStyle()));
    b.SetPlatformStyle(PlatformTextStyle(true));
    CHECK(!a.HasSameLayoutAffectingAttributes(b) && b.GetPlatformStyle() && b.ToTextStyle().paragraph.IncludeFontPadding());
}

TEST(FontListCarriesLoadingStrategiesInOrder) {
    // A Google font with a device font and a file after it, all bold: the request is the first
    // with the others as its fallbacks, each with its strategy; past them, the requested weight.
    const Font google = Font::Google("Lobster Two", FontWeight::Bold());
    const Font device = Font::Device("sans-serif-condensed", FontWeight::Bold());
    Font file;
    file.path = "fonts/b.ttf";
    file.weight = FontWeight::Bold();
    Font light;   // not matched: another weight
    light.path = "fonts/l.ttf";
    light.weight = FontWeight::Light();
    CHECK(google.loadingStrategy == FontLoadingStrategy::Async && device.loadingStrategy == FontLoadingStrategy::OptionalLocal &&
          file.loadingStrategy == FontLoadingStrategy::Blocking);
    CHECK(std::string(ToString(FontLoadingStrategy::OptionalLocal)) == "Optional");
    TextStyle style = ResolveDefaults(TextStyle(Sp(14)), ui::LayoutDirection::Ltr);
    style.span.fontFamily = FontFamily::Of({ light, google, device, file });
    style.span.fontWeight = FontWeight::Bold();
    const auto f = BuildParagraphRequest(AnnotatedString("x"), style, {}, {}).base.font;
    CHECK(f.kind == TextFontRequest::Kind::Downloadable && f.strategy == 2 && f.fallbacks.size() == 2);
    CHECK(f.fallbacks[0].kind == TextFontRequest::Kind::SystemName && f.fallbacks[0].name == "sans-serif-condensed" && f.fallbacks[0].strategy == 1);
    CHECK(f.fallbacks[1].kind == TextFontRequest::Kind::Asset && f.fallbacks[1].name == "fonts/b.ttf" && f.fallbacks[1].strategy == 0);
    CHECK(f.defaultWeight == 700 && !f.defaultItalic);
    bool threw = false;
    try { (void)Font::Device(""); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
}

// TextLayoutResult.getBoundingBoxesForRange / fillPathForRange and BackgroundAnnotation's path
// (MultiParagraphBoundingBoxesForRangeTest, BoundingBoxesPathTest).
TEST(BoundingBoxesAndTheirOutlineFollowTheLines) {
    FakeText backend;
    TextLayoutInput in;
    // 10 px a character, wraps after "bbbb " (the fake keeps the space at the wrap visible).
    in.text = AnnotatedString("aaaa bbbb cccc");
    in.style = TextStyle(Sp(20));
    in.constraints = ui::Constraints::FixedWidth(100);
    const auto r = LayoutText(&backend, in);
    CHECK_EQ(r.LineCount(), 2);
    // Part of the first line, all of the second.
    auto boxes = r.GetBoundingBoxesForRange(5, 14);
    CHECK_EQ(boxes.size(), std::size_t(2));
    if (boxes.size() == 2) {
        CHECK((boxes[0] == ui::Rect{ 50, 0, 100, 25 }));
        CHECK((boxes[1] == ui::Rect{ 0, 25, 40, 50 }));
    }
    CHECK(r.GetBoundingBoxesForRange(3, 3).empty());
    // Overlapping lines merge into one outline: six corners, one contour.
    gfx::Path p;
    r.FillPathForRange(0, 14, p);
    CHECK((p.Bounds() == ui::Rect{ 0, 0, 100, 50 }));
    const auto closes = [](const gfx::Path& path) { return std::count(path.Verbs().begin(), path.Verbs().end(), gfx::Path::Verb::Close); };
    CHECK_EQ(int(closes(p)), 1);
    CHECK_EQ(int(std::count(p.Verbs().begin(), p.Verbs().end(), gfx::Path::Verb::Line)), 5);
    // Rounded: each corner becomes a curve.
    r.FillPathForRange(0, 14, p, { 4, 4 });
    CHECK_EQ(int(std::count(p.Verbs().begin(), p.Verbs().end(), gfx::Path::Verb::Quad)), 6);
    // Not merged, or not overlapping: a rectangle per line.
    r.FillPathForRange(0, 14, p, {}, false);
    CHECK_EQ(int(closes(p)), 2);
    r.FillPathForRange(5, 14, p);
    CHECK_EQ(int(closes(p)), 2);
    // Spread: 5 px out at the sides, 3 px in at the top and bottom of each line.
    r.PathFromBoundingBoxes(5, 14, p, {}, 5, -3, 5, -3, false);
    CHECK((p.Bounds() == ui::Rect{ -5, 3, 105, 47 }));
    // A spread that leaves no height draws nothing.
    r.PathFromBoundingBoxes(5, 14, p, {}, 0, -13, 0, -13, false);
    CHECK(p.IsEmpty());
}

namespace {
    // Gives its child `lookahead` px in the lookahead pass and `approach` px in the main one.
    void WidthByPass(int lookahead, rt::State<int>& approach, kiln::Function<void()> content) {
        auto policy = std::make_shared<ui::LambdaMeasurePolicy>([lookahead, &approach](ui::MeasureScope& s, std::span<ui::Measurable* const> children, const ui::Constraints&) {
            ui::Placeable& p = children[0]->Measure(ui::Constraints::Fixed(s.IsLookingAhead() ? lookahead : approach.Get(), 50));
            return s.Layout(p.Width(), p.Height(), [&p](ui::PlacementScope& ps) { ps.Place(p, 0, 0); });
        });
        // In a Column: the root would otherwise centre what is smaller than the window.
        foundation::Column(ui::Modifier{}, [policy, content = std::move(content)] { foundation::Layout(ui::Modifier{}, policy, content); });
    }
}

TEST(SelectionFollowsAScrollWithOneToolbarUpdate) {
    // isSelectionPositionChangeOptimizationEnabled: the handles move with the layout, the
    // toolbar once for all the selected texts.
    SelectionHarness h;
    int moves = 0;
    ui::Rect toolbar;
    ui::Owner::TextToolbarHost host;
    host.show = [&](ui::Rect r, const std::vector<ui::TextToolbarEntry>&) { toolbar = r; return true; };
    host.move = [&](ui::Rect r) { ++moves; toolbar = r; };
    h.owner.SetTextToolbarHost(host);
    foundation::SelectionState* state = nullptr;
    foundation::ScrollState scroll;
    h.Run([&] {
        auto& s = foundation::RememberSelectionState();
        state = &s;
        foundation::SelectionContainer(s, ui::Modifier{}, [&] {
            foundation::Column(foundation::VerticalScroll(foundation::SizeMod(ui::Modifier{}, ui::Dp(200), ui::Dp(150)), scroll), [] {
                foundation::Box(foundation::SizeMod(ui::Modifier{}, ui::Dp(10), ui::Dp(50)));
                for (int i = 0; i < 4; ++i) foundation::BasicText("text", {}, TextStyle(Sp(20)), {}, rt::Key(i + 1));
                foundation::Box(foundation::SizeMod(ui::Modifier{}, ui::Dp(10), ui::Dp(300)));
            });
        });
    });
    // From the first text to the last.
    h.Send(ui::PointerType::Touch, ui::PointerEventType::Press, 15, 60, true);
    h.Wait(80);
    h.Send(ui::PointerType::Touch, ui::PointerEventType::Move, 25, 100, true);
    h.Send(ui::PointerType::Touch, ui::PointerEventType::Move, 25, 135, true);
    h.Send(ui::PointerType::Touch, ui::PointerEventType::Release, 25, 135, false);
    h.Pump();
    CHECK_EQ(int(state->SelectedTexts().size()), 4);
    CHECK(h.owner.TextToolbarShown());
    const ui::Rect before = toolbar;
    const auto handles = h.Handles();
    CHECK_EQ(int(handles.size()), 2);
    moves = 0;
    scroll.ScrollBy(20);
    h.comp.Recompose();
    h.owner.MeasureAndLayout({ 300, 200 });
    const auto moved = h.Handles();
    CHECK(moved.size() == 2 && handles.size() == 2 && moved[0].at.y == handles[0].at.y - 20 && moved[1].at.y == handles[1].at.y - 20);
    h.Pump();
    h.Pump();
    CHECK_EQ(moves, 1);
    CHECK_NEAR(toolbar.top, before.top - 20, 1e-3f);
}

TEST(ApproachingTextKeepsItsLookaheadLayoutAndMovesByItsAlignment) {
    // BasicTextLookaheadTest: the text is laid out for the destination only; a wider approach
    // box shifts it, with its inline content, by the alignment. (In RTL the box grows leftwards,
    // so text at its right end stays where it was.)
    struct Case { TextAlign align; ui::LayoutDirection dir; float shift; };
    for (const Case& k : { Case{ TextAlign::Center, ui::LayoutDirection::Ltr, 76 }, Case{ TextAlign::Right, ui::LayoutDirection::Ltr, 151 },
                           Case{ TextAlign::Left, ui::LayoutDirection::Ltr, 0 }, Case{ TextAlign::End, ui::LayoutDirection::Ltr, 151 },
                           Case{ TextAlign::End, ui::LayoutDirection::Rtl, -151 }, Case{ TextAlign::Start, ui::LayoutDirection::Rtl, 0 } }) {
        SelectionHarness h;
        AnnotatedStringBuilder b;
        b.Append("ab ");
        foundation::AppendInlineContent(b, "icon", "[i]");
        const AnnotatedString text = b.ToAnnotatedString();
        std::vector<int> widths;
        foundation::BasicTextOptions options;
        options.inlineContent["icon"] = { Placeholder{ Sp(30), Sp(16), PlaceholderVerticalAlign::AboveBaseline }, [](const std::string&) {
            foundation::Box(foundation::Semantics(foundation::SizeMod(ui::Modifier{}, ui::Dp(30), ui::Dp(16)), [](ui::SemanticsConfiguration& c) { c.text.push_back("icon"); }));
        } };
        options.onTextLayout = [&](const TextLayoutResult& r) { widths.push_back(r.LayoutInput().constraints.maxWidth); };
        rt::State<int> approach{ 100 };
        h.Run([&] {
            rt::Composition::Current()->Provide(ui::LocalLayoutDirection, k.dir, [&] {
                foundation::LookaheadScope([&](ui::LookaheadScope&) {
                    WidthByPass(100, approach, [&] { foundation::BasicText(text, {}, TextStyle(Sp(20)).WithAlign(k.align), options); });
                });
            });
        });
        const auto iconLeft = [&] {
            float left = NAN;
            kiln::Function<void(const ui::SemanticsNode&)> walk = [&](const ui::SemanticsNode& n) {
                if (!n.config.text.empty() && n.config.text[0] == "icon") left = n.boundsInRoot.left;
                for (const auto& c : n.children) walk(c);
            };
            walk(h.owner.BuildSemanticsTree());
            return left;
        };
        const float settled = iconLeft();
        approach.Set(251);
        h.Pump();
        CHECK_NEAR(iconLeft() - settled, k.shift, 1e-3f);   // an odd centre rounds; drawing adds the rest
        CHECK(widths == std::vector<int>{ 100 });           // one layout, reported once
        approach.Set(100);
        h.Pump();
        CHECK_NEAR(iconLeft(), settled, 1e-3f);
        CHECK(widths == std::vector<int>{ 100 });
    }
}

TEST(SelectionClearsWhenItsTextStartsApproaching) {
    SelectionHarness h;
    foundation::SelectionState* state = nullptr;
    rt::State<int> approach{ 100 };
    h.Run([&] {
        auto& s = foundation::RememberSelectionState();
        state = &s;
        foundation::LookaheadScope([&](ui::LookaheadScope&) {
            WidthByPass(100, approach, [&] { foundation::SelectionContainer(s, ui::Modifier{}, [] { foundation::BasicText("abcdef", {}, TextStyle(Sp(20))); }); });
        });
    });
    const auto select = [&] {
        h.Send(ui::PointerType::Touch, ui::PointerEventType::Press, 25, 10, true);
        h.Wait(80);
        h.Send(ui::PointerType::Touch, ui::PointerEventType::Release, 25, 10, false);
    };
    select();
    CHECK_EQ(int(state->SelectedTexts().size()), 1);
    approach.Set(300);
    h.Pump();
    h.Pump();
    CHECK(state->SelectedTexts().empty());
    CHECK(h.Handles().empty() && !h.owner.TextToolbarShown());
    // Settled: it can be selected again.
    approach.Set(100);
    h.Pump();
    h.Wait(1000);
    select();
    CHECK_EQ(int(state->SelectedTexts().size()), 1);
}

TEST(TextMovedOutOfALookaheadScopeLaysOutForItsNewConstraints) {
    SelectionHarness h;
    rt::State<bool> inside{ true };
    rt::State<int> wide{ 200 }, narrow{ 80 };
    std::shared_ptr<TextLayoutResult> last;
    foundation::BasicTextOptions options;
    options.onTextLayout = [&](const TextLayoutResult& r) { last = std::make_shared<TextLayoutResult>(r); };
    h.Run([&] {
        auto& movable = rt::Composition::Current()->Remember<rt::MovableContent<int>>([&] {
            return rt::MovableContentOf<int>(kiln::Function<void(int)>([&](int) { foundation::BasicText("aaaa bbbb", {}, TextStyle(Sp(20)), options); }));
        });
        if (inside.Get()) foundation::LookaheadScope([&](ui::LookaheadScope&) { WidthByPass(200, wide, [&] { movable(0); }); });
        else WidthByPass(80, narrow, [&] { movable(0); });
    });
    CHECK(last && last->LineCount() == 1);
    inside.Set(false);
    h.Pump();
    h.Pump();
    CHECK(last && last->LineCount() == 2 && last->Size().width == 80);
}

TEST(TextLayoutInALooseBoxDoesNotReportOverflow) {
    // ParagraphLayoutCache's accessibility layout: a maximum wider than the text, and one
    // ellipsized line without wrapping.
    for (const bool wrap : { true, false }) {
        SelectionHarness h;
        foundation::BasicTextOptions options;
        options.softWrap = wrap;
        options.overflow = TextOverflow::Ellipsis;
        std::shared_ptr<const TextLayoutResult> result;
        h.Run([&] { foundation::Column(ui::Modifier{}, [&] { foundation::BasicText("hello", {}, TextStyle(Sp(20)), options); }); });
        kiln::Function<void(const ui::SemanticsNode&)> walk = [&](const ui::SemanticsNode& n) {
            if (n.config.getTextLayoutResult) result = n.config.getTextLayoutResult();
            for (const auto& c : n.children) walk(c);
        };
        walk(h.owner.BuildSemanticsTree());
        CHECK(result && result->Size().width == 50 && !result->HasVisualOverflow());
    }
}

// A limit of lines is as high as they are now, not as they were before the density or the text size changed.
TEST(LineLimitFollowsTheDensityAndTheTextSize) {
    FakeText backend;
    ui::Owner owner;
    owner.SetText(&backend);
    rt::Composition c(owner.Root(), rt::Dispatcher::Main());
    c.SetContent([] {
        foundation::Column(ui::Modifier{}, [] {
            for (const int most : { 1, INT_MAX }) {
                foundation::BasicTextOptions o;
                o.maxLines = most;
                foundation::BasicText("one", ui::Modifier{}, TextStyle(Sp(20)), o, rt::Key(most));
            }
        });
    });
    for (const ui::Density d : { ui::Density{ 1, 1 }, ui::Density{ 1, 2 }, ui::Density{ 2, 2 }, ui::Density{ 1, 1 } }) {
        owner.SetDensity(d);
        c.Recompose();
        // Measured again at the same density, it keeps what it knows of its lines.
        for (const int width : { 300, 280 }) {
            owner.MeasureAndLayout({ width, 300 });
            const auto& texts = owner.Root().Children()[0]->Children();
            CHECK_EQ(texts[0]->Size().height, texts[1]->Size().height);
        }
    }
}

TEST(OutlinedTextAsksForOutlinedGlyphs) {
    AnnotatedStringBuilder b;
    b.Append("outlined filled");
    SpanStyle filled;
    filled.drawStyle = DrawStyle{};
    b.AddStyle(filled, 9, 15);
    TextStyle style = ResolveDefaults(TextStyle(Sp(20)), ui::LayoutDirection::Ltr);
    style.span.drawStyle = DrawStyle{ .stroke = true, .width = 6, .miter = 2 };
    const auto r = BuildParagraphRequest(b.ToAnnotatedString(), style, {}, {});
    CHECK(r.runs.size() == 2);
    CHECK(r.runs[0].stroke && r.runs[0].strokeWidth == 6 && r.runs[0].strokeMiter == 2);
    CHECK(!r.runs[1].stroke);
    auto thinner = r;
    thinner.runs[0].strokeWidth = 5;
    CHECK(!(thinner == r));
}

TEST(TextDrawnWithAnotherDrawStyleTakesItsGlyphsOnce) {
    FakeText backend;
    TextLayoutInput in;
    in.text = AnnotatedString("word");
    in.style = ResolveDefaults(TextStyle(Sp(20)), ui::LayoutDirection::Ltr);
    const auto layout = LayoutText(&backend, in);
    const Paragraph& p = *layout.Paragraphs().Paragraphs()[0].paragraph;
    const int before = backend.layouts;
    CHECK(&p.DataDrawn(std::nullopt) == &p.Data() && &p.DataDrawn(DrawStyle{}) == &p.Data());
    CHECK_EQ(backend.layouts, before);
    const DrawStyle stroke{ .stroke = true, .width = 3 };
    CHECK(&p.DataDrawn(stroke) != &p.Data());
    CHECK_EQ(backend.layouts, before + 1);
    CHECK(backend.lastRuns[0].stroke && backend.lastRuns[0].strokeWidth == 3);
    CHECK(p.DataDrawn(stroke).handle == 0);   // it is only drawn: the layout's own answers questions
    CHECK_EQ(backend.layouts, before + 1);
    CHECK(&p.DataDrawn(std::nullopt) == &p.Data());
}

// MultiSelectionLayout with both handles on one text: a short text beside a tall one joins the
// layout, and the slots alone would call the handles crossed.
TEST(SelectionHandlesOnOneOfSeveralTextsCrossByTheirOffsets) {
    namespace sel = foundation::selection;
    sel::SelectionLayout l;
    for (int i = 0; i < 2; ++i) {
        sel::SelectableInfo info;
        info.selectableId = i + 1;
        info.slot = i * 2 + 1;
        info.rawStartHandleOffset = 2;
        info.rawEndHandleOffset = 5;
        l.infos.push_back(info);
        l.indexById[i + 1] = i;
    }
    l.startSlot = 1;
    l.endSlot = 0;
    CHECK(l.Cross() == sel::CrossStatus::NotCrossed);
    CHECK(l.StartInfo().selectableId == 1 && l.EndInfo().selectableId == 1);
    std::swap(l.infos[0].rawStartHandleOffset, l.infos[0].rawEndHandleOffset);
    CHECK(l.Cross() == sel::CrossStatus::Crossed);
    l.startSlot = 1;
    l.endSlot = 3;   // on two texts: their order
    CHECK(l.Cross() == sel::CrossStatus::NotCrossed);

    sel::Selection s;
    s.start.selectableId = s.end.selectableId = 1;
    s.start.offset = 2;
    s.end.offset = 5;
    s.handlesCrossed = true;
    const auto subs = l.CreateSubSelections(s);
    CHECK(subs.size() == 1 && subs.count(1) && !subs.at(1).handlesCrossed);
}
