#include "Check.h"
#include "kiln/foundation/detail/SubtitleHtml.h"
#include "kiln/media/Webvtt.h"

using namespace kiln;
using namespace kiln::media;
using kiln::foundation::detail::SubtitleHtml;

TEST(SubtitleHtmlUsesVerticalPositionAndPreservesLanguageSpans) {
    text::AnnotatedStringBuilder b;
    b.Append("📽漢12字\n次");
    b.AddStringAnnotation(kRubyAnnotation, "<かん>&", 2, 3);
    b.AddStringAnnotation(kRubyPositionAnnotation, "under", 2, 3);
    b.AddStringAnnotation(kTextCombineUprightAnnotation, "", 3, 5);
    b.AddStringAnnotation(kTextEmphasisAnnotation, "dot open after", 5, 6);
    b.AddStyle(text::SpanStyle{ .color = ui::Color::Red() }, 2, 6);
    const Cue c{ .text = b.ToAnnotatedString(), .textAlignment = Cue::Alignment::Opposite,
        .multiRowAlignment = Cue::Alignment::Normal, .line = 0.25f, .lineType = Cue::kLineTypeFraction,
        .lineAnchor = Cue::kAnchorTypeMiddle, .position = 0.4f, .positionAnchor = Cue::kAnchorTypeEnd,
        .size = 0.8f, .textSizeType = Cue::kTextSizeTypeAbsolute, .textSize = 24,
        .verticalType = Cue::kVerticalTypeRl, .shearDegrees = 10 };
    const auto html = SubtitleHtml({ &c, 1 }, CaptionStyle{}, 0.0533f, 0.08f, 2);
    CHECK(html.find("top:40.00%;right:25.00%;height:80.00%;text-align:end;writing-mode:vertical-rl;font-size:12.00px") != std::string::npos);
    CHECK(html.find("translate(50%,-100%) skewY(10.00deg)") != std::string::npos);
    CHECK(html.find("display:inline-block;text-align:start") != std::string::npos);
    CHECK(html.find("📽<ruby style='ruby-position:under;'><span style='color:rgba(255,0,0,1.000);'>漢</span><rt>&lt;かん&gt;&amp;</rt></ruby>") != std::string::npos);
    const auto combine = html.find("text-combine-upright:all;");
    const auto digits = html.find("12</span>", combine);
    const auto emphasis = html.find("text-emphasis-position:under left");
    CHECK(combine < digits && digits < emphasis);
    CHECK(html.find("<br>次") != std::string::npos);
}

TEST(SubtitleHtmlEscapesTextAndKeepsOverlappingStylesBalanced) {
    text::AnnotatedStringBuilder b;
    b.Append("abc&<img src='x'>");
    b.AddStyle(text::SpanStyle{ .fontWeight = text::FontWeight::Bold() }, 0, 2);
    b.AddStyle(text::SpanStyle{ .fontStyle = text::FontStyle::Italic }, 1, 3);
    b.AddStyle(text::SpanStyle{ .fontFamily = text::FontFamily::System("Family\";font-size:99px;'") }, 3, 4);
    const Cue c{ .text = b.ToAnnotatedString(), .line = -2, .lineType = Cue::kLineTypeNumber };
    const auto html = SubtitleHtml({ &c, 1 }, CaptionStyle{ .edgeType = CaptionStyle::kEdgeTypeOutline }, 0.06f, 0.08f, 1);
    CHECK(html.find("left:50.00%;bottom:1.20em;width:fit-content;text-align:center;writing-mode:horizontal-tb") != std::string::npos);
    CHECK(html.find("<span style='font-weight:700;'>a<span style='font-style:italic;'>b</span></span><span style='font-style:italic;'>c</span>") != std::string::npos);
    CHECK(html.find("font-family:&quot;Family\\22 ;font-size:99px;&#39;&quot;") != std::string::npos);
    CHECK(html.find("&lt;img src=&#39;x&#39;&gt;") != std::string::npos);
    CHECK(html.find("<img") == std::string::npos);
    CHECK(html.find("default-src 'none'") != std::string::npos);
    CHECK(html.find("font-size:6.00vh;text-shadow:1px 1px") != std::string::npos);
}
