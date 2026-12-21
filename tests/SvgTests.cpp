// SVG documents and icons as ImageVectors (Svg.h).
#include "Check.h"
#include "kiln_res.h"
#include "kiln_res_c.h"

#include <kiln/kiln.h>
#include <kiln/kiln_icons.h>

#include "kiln/graphics/vector/Svg.h"

#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>

using namespace kiln;
using namespace kiln::gfx;
using namespace kiln::gfx::vector;

namespace {
    const VectorGroup& Group(const VectorNode& n) { return *std::get<std::shared_ptr<const VectorGroup>>(n); }
    const VectorPath& PathOf(const VectorNode& n) { return std::get<VectorPath>(n); }
    ui::Rect BoundsOf(const PathData& d) { gfx::Path p; ToPath(d, p); return p.Bounds(); }
    std::string Refused(const char* body) {
        try { ParseSvg(std::string("<svg viewBox='0 0 24 24'>") + body + "</svg>"); } catch (const std::invalid_argument& e) { return e.what(); }
        return "";
    }
}

TEST(SvgOfADesignTool) {
    const ImageVectorPtr v = ParseSvg(R::icon::logo);
    CHECK_EQ(std::string(R_icon_logo), std::string(R::icon::logo));
    CHECK(v->defaultWidth.value == 40 && v->defaultHeight.value == 20 && v->viewportWidth == 40 && v->viewportHeight == 20);
    // The viewBox starts at 10, 20.
    const VectorGroup& moved = Group(v->root->children.at(0));
    CHECK(moved.translationX == -10 && moved.translationY == -20);
    const VectorGroup& clip = Group(moved.children.at(0));
    CHECK(BoundsOf(clip.clipPathData) == (ui::Rect{ 10, 20, 50, 40 }));
    const VectorPath& red = PathOf(clip.children.at(0));
    CHECK(red.fill->colors.at(0) == ui::Color(0xFFFF0000));
    CHECK(BoundsOf(red.pathData) == (ui::Rect{ 10, 20, 20, 40 }));   // moved and doubled
    const Brush& gradient = *PathOf(clip.children.at(1)).fill;
    CHECK(gradient.kind == Brush::Kind::Linear && gradient.start.x == 30 && gradient.end.x == 40 && gradient.end.y == gradient.start.y);
    CHECK(gradient.colors.at(1) == ui::Color(0xFF00FF00) && gradient.stops.at(1) == 1);
    const VectorPath& line = PathOf(clip.children.at(2));
    CHECK(!line.fill && line.stroke->colors.at(0) == ui::Color(0x88000000) && line.strokeLineWidth == 2);
}

TEST(SvgShapesUseAndInheritedStyles) {
    const ImageVectorPtr v = ParseSvg("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='currentColor' stroke-width='2' stroke-linecap='round'>"
                                      "<title>x</title><defs><line id='l' x1='1' y1='2' x2='3' y2='4'/></defs>"
                                      "<use href='#l' x='10'/><polyline points='1,1 2,2 3,1'/><polygon points='1 1 2 2 3 1' opacity='.5'/>"
                                      "<rect x='2' y='3' width='10' height='6' rx='2'/><ellipse cx='5' cy='6' rx='2' ry='3' transform='rotate(90 5 6)'/><g display='none'><text>a</text></g></svg>", true);
    CHECK(v->defaultWidth.value == 24 && v->autoMirror);
    const auto& c = v->root->children;
    CHECK_EQ(c.size(), std::size_t(5));
    CHECK(BoundsOf(PathOf(c[0]).pathData) == (ui::Rect{ 11, 2, 13, 4 }));
    for (const auto& n : c) CHECK(!PathOf(n).fill && PathOf(n).stroke && PathOf(n).strokeLineCap == StrokeCap::Round && PathOf(n).strokeLineWidth == 2);
    CHECK_EQ(PathOf(c[2]).stroke->colors.at(0).argb >> 24, 128u);
    CHECK(BoundsOf(PathOf(c[3]).pathData) == (ui::Rect{ 2, 3, 12, 9 }));
    const ui::Rect turned = BoundsOf(PathOf(c[4]).pathData);
    CHECK_NEAR(turned.left, 2, 0.01);
    CHECK_NEAR(turned.bottom, 8, 0.01);
}

TEST(SvgSaysWhatItCannotDraw) {
    CHECK_EQ(Refused("<text>Hi</text>"), std::string("SVG: <text> cannot be drawn: convert it to a path in the design tool"));
    CHECK(Refused("<image href='a.png'/>").find("<image>") != std::string::npos);
    CHECK(Refused("<g filter='url(#f)'/>").find("filter") != std::string::npos);
    CHECK(Refused("<path fill='nocolour' d='M0 0h1'/>").find("nocolour") != std::string::npos);
    CHECK(Refused("<use id='a' href='#a'/>").find("itself") != std::string::npos);
    CHECK(Refused("<path d='M0 0").find("quotes") != std::string::npos);
    for (const char* bad : { "", "<", "<svg", "<svg>", "<svg a", "<svg a=", "<svg/", "<html/>", "<svg><!--", "<!DOCTYPE" }) {
        bool threw = false;
        try { ParseSvg(bad); } catch (const std::invalid_argument&) { threw = true; }
        CHECK(threw);
    }
    CHECK(kiln_image_vector_from_svg("<svg><text/></svg>", false) == nullptr);
}

TEST(IconsAreMirroredPlacedAndKept) {
    const ImageVectorPtr& back = IconVector(KILN_ICON_ARROW_BACK);
    CHECK(back->autoMirror && back->defaultWidth.value == 24 && back->viewportWidth == 960);
    CHECK(Group(back->root->children.at(0)).translationY == 960);
    CHECK(!IconVector(KILN_ICON_SEARCH)->autoMirror);
    CHECK(IconVector(KILN_ICON_ASSISTANT)->viewportWidth == 24);
    CHECK(&IconVector(KILN_ICON_ARROW_BACK) == &back);
    CHECK(kiln_icon_vector(KILN_ICON_SEARCH) == kiln_icon_vector(KILN_ICON_SEARCH));
}

// Every icon of the header lies in its 24 dp square.
TEST(EveryIconIsInItsSquare) {
    const std::string here = __FILE__;
    std::ifstream in(here.substr(0, here.rfind("tests/")) + "include/kiln/kiln_icons.h");
#ifdef __ANDROID__
    if (!in) return;   // the header is on the computer that built this
#endif
    std::string line;
    int count = 0, outside = 0;
    while (std::getline(in, line)) {
        const std::size_t open = line.find(" \"");
        if (!line.starts_with("#define KILN_ICON_") || open == std::string::npos) continue;
        std::string text = line.substr(open + 2, line.size() - open - 3);
        float side = 960, top = -960;
        if (text.starts_with('[')) {
            if (text.starts_with("[0 0 24")) { side = 24; top = 0; }
            else if (text.starts_with("[0 96")) top = 96;
            text = text.substr(text.find(']') + 1);
        }
        const ui::Rect b = BoundsOf(ParsePathString(text));
        const float slack = side / 12;   // control points lie a little outside
        if (!(b.Width() > 0 && b.left >= -slack && b.right <= side + slack && b.top >= top - slack && b.bottom <= top + side + slack))
            std::printf("%s: %g %g %g %g\n", line.substr(8, open - 8).c_str(), b.left, b.top, b.right, b.bottom), ++outside;
        ++count;
    }
    CHECK_EQ(outside, 0);
    CHECK(count > 6000);
}
