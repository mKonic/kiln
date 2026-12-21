#include "kiln/graphics/vector/Svg.h"

#include "kiln/graphics/PathGeometry.h"
#include "kiln/media/Webvtt.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

namespace kiln::gfx::vector {

    namespace {

        [[noreturn]] void Fail(const std::string& why) { throw std::invalid_argument("SVG: " + why); }
        bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
        std::string_view Trim(std::string_view s) {
            while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
            while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
            return s;
        }

        struct Node {
            std::string tag, text;
            std::vector<std::pair<std::string, std::string>> attrs;
            std::vector<Node> children;
            std::string_view Attr(std::string_view name) const {
                for (const auto& [k, v] : attrs) if (k == name) return Trim(v);
                return {};
            }
        };

        // As much XML as SVG files use: elements, attributes, text, CDATA; comments, doctypes and
        // processing instructions are skipped. Namespace prefixes are dropped.
        class Xml {
        public:
            explicit Xml(std::string_view s) : m_S(s) {}
            Node Root() {
                std::string ignored;
                SkipTo(ignored);
                if (m_I >= m_S.size()) Fail("no <svg> element");
                return Element(0);
            }

        private:
            static std::string Local(std::string_view name) {
                const std::size_t colon = name.find(':');
                return std::string(colon == std::string_view::npos ? name : name.substr(colon + 1));
            }
            static std::string Unescape(std::string_view s) {
                std::string out;
                for (std::size_t i = 0; i < s.size(); ++i) {
                    if (s[i] == '&') {
                        bool found = false;
                        for (const auto& [from, to] : { std::pair{ "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' } })
                            if (s.substr(i).starts_with(from)) { out += to; i += std::strlen(from) - 1; found = true; break; }
                        if (found) continue;
                    }
                    out += s[i];
                }
                return out;
            }
            // To the next tag, collecting the text before it.
            void SkipTo(std::string& text) {
                while (m_I < m_S.size()) {
                    const std::string_view rest = m_S.substr(m_I);
                    const auto past = [&](std::string_view end) {
                        const std::size_t at = m_S.find(end, m_I);
                        m_I = at == std::string_view::npos ? m_S.size() : at + end.size();
                    };
                    if (rest.starts_with("<!--")) past("-->");
                    else if (rest.starts_with("<![CDATA[")) {
                        const std::size_t from = m_I + 9;
                        past("]]>");
                        text += m_S.substr(from, m_I >= from + 3 ? m_I - 3 - from : 0);
                    } else if (rest.starts_with("<?")) past("?>");
                    else if (rest.starts_with("<!")) {
                        // A doctype may hold declarations of its own in [ ].
                        const std::size_t bracket = m_S.find('[', m_I), end = m_S.find('>', m_I);
                        if (bracket < end) past("]");
                        past(">");
                    } else if (rest.front() == '<') return;
                    else text += m_S[m_I++];
                }
            }
            std::string_view Name() {
                const std::size_t from = m_I;
                while (m_I < m_S.size() && !IsSpace(m_S[m_I]) && !std::strchr("=/>", m_S[m_I])) ++m_I;
                return m_S.substr(from, m_I - from);
            }
            void Spaces() { while (m_I < m_S.size() && IsSpace(m_S[m_I])) ++m_I; }

            Node Element(int depth) {
                if (depth > 100) Fail("elements are nested too deeply");
                Node n;
                ++m_I;   // <
                n.tag = Local(Name());
                for (;;) {
                    Spaces();
                    if (m_I >= m_S.size()) Fail("it ends inside <" + n.tag + ">");
                    if (m_S[m_I] == '>') { ++m_I; break; }
                    if (m_S.substr(m_I).starts_with("/>")) { m_I += 2; return n; }
                    const std::string name = Local(Name());
                    Spaces();
                    if (name.empty() || m_I >= m_S.size() || m_S[m_I] != '=') Fail("an attribute of <" + n.tag + "> has no value");
                    ++m_I;
                    Spaces();
                    const char quote = m_I < m_S.size() ? m_S[m_I] : 0;
                    const std::size_t end = quote == '"' || quote == '\'' ? m_S.find(quote, m_I + 1) : std::string_view::npos;
                    if (end == std::string_view::npos) Fail("the value of " + name + " in <" + n.tag + "> is not in quotes");
                    n.attrs.emplace_back(name, Unescape(m_S.substr(m_I + 1, end - m_I - 1)));
                    m_I = end + 1;
                }
                for (;;) {
                    SkipTo(n.text);
                    if (m_I >= m_S.size()) Fail("<" + n.tag + "> is not closed");
                    if (m_S.substr(m_I).starts_with("</")) {
                        const std::size_t end = m_S.find('>', m_I);
                        m_I = end == std::string_view::npos ? m_S.size() : end + 1;
                        return n;
                    }
                    n.children.push_back(Element(depth + 1));
                }
            }

            std::string_view m_S;
            std::size_t m_I = 0;
        };

        std::vector<float> Numbers(std::string_view s) {
            std::vector<float> out;
            std::size_t i = 0;
            while (i < s.size()) {
                if (IsSpace(s[i]) || s[i] == ',' || s[i] == '+') { ++i; continue; }
                float v = 0;
                const auto r = std::from_chars(s.data() + i, s.data() + s.size(), v);
                if (r.ec != std::errc()) break;
                out.push_back(v);
                i = std::size_t(r.ptr - s.data());
            }
            return out;
        }
        // A length: px, or a percentage of `whole`.
        float Length(std::string_view s, float fallback, float whole = 1) {
            const auto n = Numbers(s);
            if (n.empty()) return fallback;
            return s.ends_with('%') ? n[0] / 100 * whole : n[0];
        }

        // a after b: a point goes through b first.
        Matrix Times(const Matrix& a, const Matrix& b) {
            return { a.a * b.a + a.c * b.b, a.b * b.a + a.d * b.b, a.a * b.c + a.c * b.d, a.b * b.c + a.d * b.d,
                     a.a * b.e + a.c * b.f + a.e, a.b * b.e + a.d * b.f + a.f };
        }
        float ScaleOf(const Matrix& m) { return std::sqrt(std::abs(m.a * m.d - m.b * m.c)); }

        Matrix ParseTransform(std::string_view s) {
            Matrix m;
            while (!(s = Trim(s)).empty()) {
                if (s.front() == ',') { s.remove_prefix(1); continue; }
                const std::size_t open = s.find('('), close = s.find(')');
                if (open == std::string_view::npos || close == std::string_view::npos || close < open) Fail("bad transform");
                const std::string_view name = Trim(s.substr(0, open));
                std::vector<float> v = Numbers(s.substr(open + 1, close - open - 1));
                const std::size_t count = v.size();
                v.resize(6);
                Matrix t;
                if (name == "translate") t = Matrix::Translate(v[0], v[1]);
                else if (name == "scale") t = Matrix::Scale(v[0], count > 1 ? v[1] : v[0]);
                else if (name == "matrix") t = { v[0], v[1], v[2], v[3], v[4], v[5] };
                else {
                    const float r = v[0] * 3.14159265358979f / 180;
                    if (name == "rotate") {
                        t = Times(Times(Matrix::Translate(v[1], v[2]), { std::cos(r), std::sin(r), -std::sin(r), std::cos(r), 0, 0 }), Matrix::Translate(-v[1], -v[2]));
                    } else if (name == "skewX") t = { 1, 0, std::tan(r), 1, 0, 0 };
                    else if (name == "skewY") t = { 1, std::tan(r), 0, 1, 0, 0 };
                    else Fail("unknown transform " + std::string(name));
                }
                m = Times(m, t);
                s.remove_prefix(close + 1);
            }
            return m;
        }

        // What shapes take from the elements around them.
        struct Style {
            std::string fill = "black", stroke = "none";
            float fillAlpha = 1, strokeAlpha = 1, alpha = 1, width = 1, miter = 4;
            ui::Color color = ui::Color::Black();
            StrokeCap cap = StrokeCap::Butt;
            StrokeJoin join = StrokeJoin::Miter;
            FillType rule = FillType::NonZero, clipRule = FillType::NonZero;
            bool hidden = false;
            Matrix matrix;
        };

        class Converter {
        public:
            Converter(const Node& root, bool autoMirror) : m_Root(root) {
                if (root.tag != "svg") Fail("no <svg> element");
                Collect(root);
                std::vector<float> box = Numbers(root.Attr("viewBox"));
                const std::string_view w = root.Attr("width"), h = root.Attr("height");
                if (box.size() != 4) box = { 0, 0, Length(w, 24), Length(h, 24) };
                if (!(box[2] > 0) || !(box[3] > 0)) Fail("its viewBox is empty");
                const float width = w.empty() || w.ends_with('%') ? (h.empty() || h.ends_with('%') ? box[2] : Length(h, 24) * box[2] / box[3]) : Length(w, 24);
                const float height = h.empty() || h.ends_with('%') ? width * box[3] / box[2] : Length(h, 24);
                m_Box = box;
                m_Builder.emplace("", ui::Dp(width), ui::Dp(height), box[2], box[3], ui::Color::Unspecified(), BlendMode::SrcIn, autoMirror);
                const bool moved = box[0] != 0 || box[1] != 0;
                if (moved) m_Builder->AddGroup("", 0, 0, 0, 1, 1, -box[0], -box[1]);
                Style s;
                Apply(root, s);
                for (const Node& c : root.children) Draw(c, s, 0);
                if (moved) m_Builder->ClearGroup();
            }
            ImageVectorPtr Build() { return m_Builder->Build(); }

        private:
            void Collect(const Node& n) {
                if (const auto id = n.Attr("id"); !id.empty()) m_Ids.emplace(id, &n);
                if (n.tag == "style") {
                    std::string css = n.text;
                    for (std::size_t from; (from = css.find("/*")) != std::string::npos;) {
                        const std::size_t end = css.find("*/", from + 2);
                        css.erase(from, end == std::string::npos ? end : end + 2 - from);
                    }
                    Rules(css);
                }
                for (const Node& c : n.children) Collect(c);
            }
            // .name { ... }, as Illustrator writes; other selectors are left out.
            void Rules(std::string_view css) {
                while (!css.empty()) {
                    const std::size_t open = css.find('{'), close = css.find('}');
                    if (open == std::string_view::npos || close == std::string_view::npos || close < open) return;
                    std::string_view names = css.substr(0, open);
                    while (!names.empty()) {
                        const std::size_t comma = names.find(',');
                        const std::string_view one = Trim(names.substr(0, comma));
                        if (one.starts_with('.')) m_Classes[std::string(one.substr(1))] += std::string(css.substr(open + 1, close - open - 1)) + ";";
                        if (comma == std::string_view::npos) break;
                        names.remove_prefix(comma + 1);
                    }
                    css.remove_prefix(close + 1);
                }
            }
            const Node* Reference(std::string_view v) const {
                const std::size_t hash = v.find('#');
                if (hash == std::string_view::npos) return nullptr;
                v = v.substr(hash + 1);
                while (!v.empty() && std::strchr(")'\" ", v.back())) v.remove_suffix(1);
                const auto it = m_Ids.find(std::string(v));
                return it == m_Ids.end() ? nullptr : it->second;
            }

            static ui::Color ParseColor(std::string_view v, ui::Color current) {
                if (v == "currentColor") return current;
                std::string s(v);
                if (s.starts_with('#') && (s.size() == 4 || s.size() == 5)) {
                    std::string wide = "#";
                    for (char c : s.substr(1)) { wide += c; wide += c; }
                    s = wide;
                }
                try {
                    return ui::Color(media::ParseCssColor(s));
                } catch (const std::invalid_argument&) { Fail("unknown colour " + std::string(v)); }
            }

            void Set(std::string_view key, std::string_view v, Style& s) {
                v = Trim(v);
                if (v.ends_with("!important")) v = Trim(v.substr(0, v.size() - 10));
                if (v.empty() || v == "inherit") return;
                if (key == "fill") s.fill = v;
                else if (key == "stroke") s.stroke = v;
                else if (key == "color") s.color = ParseColor(v, s.color);
                else if (key == "fill-opacity") s.fillAlpha = Length(v, 1);
                else if (key == "stroke-opacity") s.strokeAlpha = Length(v, 1);
                else if (key == "opacity") s.alpha *= Length(v, 1);
                else if (key == "stroke-width") s.width = Length(v, 1);
                else if (key == "stroke-miterlimit") s.miter = Length(v, 4);
                else if (key == "stroke-linecap") s.cap = v == "round" ? StrokeCap::Round : v == "square" ? StrokeCap::Square : StrokeCap::Butt;
                else if (key == "stroke-linejoin") s.join = v == "round" ? StrokeJoin::Round : v == "bevel" ? StrokeJoin::Bevel : StrokeJoin::Miter;
                else if (key == "fill-rule") s.rule = v == "evenodd" ? FillType::EvenOdd : FillType::NonZero;
                else if (key == "clip-rule") s.clipRule = v == "evenodd" ? FillType::EvenOdd : FillType::NonZero;
                else if (key == "display") s.hidden = s.hidden || v == "none";
                else if (key == "visibility") s.hidden = v != "visible";
                else if ((key == "mask" || key == "filter") && v != "none") Fail(std::string(key) + " cannot be drawn: flatten it in the design tool");
                else if (key == "stroke-dasharray" && v != "none" && v != "0") Fail("dashed lines cannot be drawn: outline the stroke in the design tool");
            }
            void Declarations(std::string_view css, Style& s, std::string& clip) {
                while (!css.empty()) {
                    const std::size_t end = css.find(';');
                    const std::string_view one = css.substr(0, end);
                    if (const std::size_t colon = one.find(':'); colon != std::string_view::npos) {
                        const std::string_view key = Trim(one.substr(0, colon));
                        if (key == "clip-path") clip = Trim(one.substr(colon + 1));
                        else Set(key, one.substr(colon + 1), s);
                    }
                    if (end == std::string_view::npos) return;
                    css.remove_prefix(end + 1);
                }
            }
            // The element's own settings, over those around it. The clip path it names.
            std::string Apply(const Node& n, Style& s) {
                std::string clip;
                for (const auto& [k, v] : n.attrs) {
                    if (k == "clip-path") clip = v;
                    else Set(k, v, s);
                }
                std::string_view classes = n.Attr("class");
                while (!classes.empty()) {
                    const std::size_t space = classes.find(' ');
                    if (const auto it = m_Classes.find(std::string(classes.substr(0, space))); it != m_Classes.end()) Declarations(it->second, s, clip);
                    classes = space == std::string_view::npos ? std::string_view() : Trim(classes.substr(space));
                }
                Declarations(n.Attr("style"), s, clip);
                if (const auto t = n.Attr("transform"); !t.empty()) s.matrix = Times(s.matrix, ParseTransform(t));
                return clip == "none" ? std::string() : clip;
            }

            // The element's outline; false when it is not a shape.
            bool Shape(const Node& n, PathData& out) const {
                const float w = m_Box[2], h = m_Box[3];
                const auto x = [&](const char* k, float d = 0) { return Length(n.Attr(k), d, w); };
                const auto y = [&](const char* k, float d = 0) { return Length(n.Attr(k), d, h); };
                PathBuilder b;
                if (n.tag == "path") { out = ParsePathString(n.Attr("d")); return true; }
                if (n.tag == "circle" || n.tag == "ellipse") {
                    const bool circle = n.tag == "circle";
                    const float cx = x("cx"), cy = y("cy"), rx = circle ? x("r") : x("rx"), ry = circle ? rx : y("ry");
                    if (rx > 0 && ry > 0) b.MoveTo(cx - rx, cy).ArcTo(rx, ry, 0, true, true, cx + rx, cy).ArcTo(rx, ry, 0, true, true, cx - rx, cy).Close();
                } else if (n.tag == "rect") {
                    const float l = x("x"), t = y("y"), rw = x("width"), rh = y("height");
                    float rx = x("rx", -1), ry = y("ry", -1);
                    if (rx < 0) rx = ry;
                    if (ry < 0) ry = rx;
                    rx = std::clamp(rx, 0.0f, std::max(rw / 2, 0.0f));
                    ry = std::clamp(ry, 0.0f, std::max(rh / 2, 0.0f));
                    if (!(rw > 0) || !(rh > 0)) {}
                    else if (rx == 0 || ry == 0) b.MoveTo(l, t).HorizontalLineTo(l + rw).VerticalLineTo(t + rh).HorizontalLineTo(l).Close();
                    else b.MoveTo(l + rx, t).HorizontalLineTo(l + rw - rx).ArcTo(rx, ry, 0, false, true, l + rw, t + ry)
                          .VerticalLineTo(t + rh - ry).ArcTo(rx, ry, 0, false, true, l + rw - rx, t + rh)
                          .HorizontalLineTo(l + rx).ArcTo(rx, ry, 0, false, true, l, t + rh - ry)
                          .VerticalLineTo(t + ry).ArcTo(rx, ry, 0, false, true, l + rx, t).Close();
                } else if (n.tag == "line") b.MoveTo(x("x1"), y("y1")).LineTo(x("x2"), y("y2"));
                else if (n.tag == "polyline" || n.tag == "polygon") {
                    const auto p = Numbers(n.Attr("points"));
                    for (std::size_t i = 0; i + 1 < p.size(); i += 2) i == 0 ? b.MoveTo(p[0], p[1]) : b.LineTo(p[i], p[i + 1]);
                    if (n.tag == "polygon" && p.size() > 1) b.Close();
                } else return false;
                out = b.Nodes();
                return true;
            }
            static PathData Moved(PathData nodes, const Matrix& m) {
                if (m.IsIdentity()) return nodes;
                gfx::Path p;
                ToPath(nodes, p);
                p.Transform(m);
                return ParsePathString(ToSvg(p));
            }

            std::optional<Brush> Paint(const std::string& v, float alpha, const Style& s, const PathData& nodes) const {
                if (v == "none" || v == "transparent") return std::nullopt;
                if (!v.starts_with("url(")) {
                    const ui::Color c = ParseColor(v, s.color);
                    return Brush::SolidColor(c.WithAlpha(c.Alpha() * alpha));
                }
                const Node* g = Reference(std::string_view(v).substr(0, v.find(')') + 1));
                if (!g || (g->tag != "linearGradient" && g->tag != "radialGradient")) Fail("fill " + v + " is not a gradient");
                // What a gradient leaves out it takes from the one it refers to.
                const auto attr = [&](const char* k) {
                    const Node* n = g;
                    for (int i = 0; n && i < 8; ++i, n = Reference(n->Attr("href")))
                        if (const auto a = n->Attr(k); !a.empty()) return a;
                    return std::string_view();
                };
                const Node* from = g;
                for (int i = 0; from && i < 8 && from->children.empty(); ++i) from = Reference(from->Attr("href"));
                std::vector<Color> colors;
                std::vector<float> stops;
                if (from) for (const Node& stop : from->children) {
                    if (stop.tag != "stop") continue;
                    std::string color = "black";
                    float opacity = 1;
                    const auto take = [&](std::string_view key, std::string_view value) {
                        if (key == "stop-color") color = Trim(value);
                        else if (key == "stop-opacity") opacity = Length(value, 1);
                    };
                    for (const auto& [k, a] : stop.attrs) take(k, a);
                    std::string css(stop.Attr("style"));
                    if (const auto it = m_Classes.find(std::string(stop.Attr("class"))); it != m_Classes.end()) css = it->second + css;
                    for (std::size_t i = 0; i < css.size();) {
                        const std::size_t end = std::min(css.find(';', i), css.size()), colon = css.find(':', i);
                        if (colon < end) take(Trim(std::string_view(css).substr(i, colon - i)), std::string_view(css).substr(colon + 1, end - colon - 1));
                        i = end + 1;
                    }
                    const ui::Color c = ParseColor(color, s.color);
                    colors.push_back(c.WithAlpha(c.Alpha() * opacity * alpha));
                    stops.push_back(std::max(Length(stop.Attr("offset"), 0), stops.empty() ? 0 : stops.back()));
                }
                if (colors.empty()) return std::nullopt;
                if (colors.size() == 1) return Brush::SolidColor(colors[0]);
                Matrix m = s.matrix;
                const bool own = attr("gradientUnits") == "userSpaceOnUse";
                if (!own) {   // in fractions of the shape
                    gfx::Path p;
                    ToPath(nodes, p);
                    const ui::Rect r = p.Bounds();
                    m = Times(m, { r.Width(), 0, 0, r.Height(), r.left, r.top });
                }
                if (const auto t = attr("gradientTransform"); !t.empty()) m = Times(m, ParseTransform(t));
                const float w = own ? m_Box[2] : 1, h = own ? m_Box[3] : 1;
                const auto spread = attr("spreadMethod");
                const TileMode tile = spread == "repeat" ? TileMode::Repeated : spread == "reflect" ? TileMode::Mirror : TileMode::Clamp;
                if (g->tag == "linearGradient")
                    return Brush::LinearGradient(std::move(colors), m.Map({ Length(attr("x1"), 0, w), Length(attr("y1"), 0, h) }),
                                                 m.Map({ Length(attr("x2"), w, w), Length(attr("y2"), 0, h) }), tile, std::move(stops));
                return Brush::RadialGradient(std::move(colors), m.Map({ Length(attr("cx"), w / 2, w), Length(attr("cy"), h / 2, h) }),
                                             Length(attr("r"), w / 2, w) * ScaleOf(m), tile, std::move(stops));
            }

            void ClipOutline(const Node& n, const Matrix& around, PathData& out) const {
                for (const Node& c : n.children) {
                    const Node* shape = c.tag == "use" ? Reference(c.Attr("href")) : &c;
                    PathData d;
                    if (!shape || !Shape(*shape, d)) continue;
                    const PathData moved = Moved(std::move(d), Times(around, ParseTransform(c.Attr("transform"))));
                    out.insert(out.end(), moved.begin(), moved.end());
                }
            }

            void Draw(const Node& n, Style s, int uses) {
                static constexpr const char* kNotDrawn[] = { "defs", "title", "desc", "metadata", "style", "clipPath", "linearGradient", "radialGradient",
                                                             "symbol", "namedview", "script" };
                for (const char* t : kNotDrawn) if (n.tag == t) return;
                const std::string clip = Apply(n, s);
                if (s.hidden) return;
                const Node* clipNode = clip.empty() ? nullptr : Reference(clip);
                if (clipNode) {
                    PathData outline;
                    const Matrix own = Times(s.matrix, ParseTransform(clipNode->Attr("transform")));
                    if (clipNode->Attr("clipPathUnits") == "objectBoundingBox") Fail("a clipPath in objectBoundingBox units cannot be drawn");
                    ClipOutline(*clipNode, own, outline);
                    m_Builder->AddGroup("", 0, 0, 0, 1, 1, 0, 0, std::move(outline));
                }
                PathData nodes;
                if (n.tag == "g" || n.tag == "a" || n.tag == "switch") {
                    for (const Node& c : n.children) Draw(c, s, uses);
                } else if (n.tag == "use") {
                    const Node* to = Reference(n.Attr("href"));
                    if (!to) Fail("<use> of something that is not in the file");
                    if (uses > 8) Fail("<use> refers to itself");
                    s.matrix = Times(s.matrix, Matrix::Translate(Length(n.Attr("x"), 0, m_Box[2]), Length(n.Attr("y"), 0, m_Box[3])));
                    if (to->tag == "symbol") { for (const Node& c : to->children) Draw(c, s, uses + 1); }
                    else Draw(*to, s, uses + 1);
                } else if (Shape(n, nodes)) {
                    if (!nodes.empty()) {
                        VectorPath p;
                        p.fill = Paint(s.fill, s.fillAlpha * s.alpha, s, nodes);
                        p.stroke = s.width > 0 ? Paint(s.stroke, s.strokeAlpha * s.alpha, s, nodes) : std::nullopt;
                        p.strokeLineWidth = s.width * ScaleOf(s.matrix);
                        p.strokeLineCap = s.cap;
                        p.strokeLineJoin = s.join;
                        p.strokeLineMiter = s.miter;
                        p.pathFillType = s.rule;
                        p.pathData = Moved(std::move(nodes), s.matrix);
                        if (p.fill || p.stroke) m_Builder->AddPath(std::move(p));
                    }
                } else {
                    Fail("<" + n.tag + "> cannot be drawn" + (n.tag == "text" ? ": convert it to a path in the design tool" : ""));
                }
                if (clipNode) m_Builder->ClearGroup();
            }

            const Node& m_Root;
            std::vector<float> m_Box;
            std::unordered_map<std::string, const Node*> m_Ids;
            std::unordered_map<std::string, std::string> m_Classes;
            std::optional<ImageVector::Builder> m_Builder;
        };

    }

    ImageVectorPtr ParseSvg(std::string_view svg, bool autoMirror) {
        if (svg.starts_with("\xEF\xBB\xBF")) svg.remove_prefix(3);
        const Node root = Xml(svg).Root();
        return Converter(root, autoMirror).Build();
    }

    const ImageVectorPtr& IconVector(std::string_view icon) {
        static auto& icons = *new std::unordered_map<std::string, ImageVectorPtr>();
        ImageVectorPtr& v = icons[std::string(icon)];
        if (v) return v;
        const std::string_view text = Trim(icon);
        if (text.starts_with('<') || text.starts_with('\xEF')) return v = ParseSvg(text);
        float box[4] = { 0, -960, 960, 960 };
        bool mirror = false;
        std::string_view data = text;
        if (data.starts_with('[')) {
            const std::size_t end = std::min(data.find(']'), data.size() - 1);
            const std::string_view head = data.substr(1, end - 1);
            mirror = head.find("rtl") != std::string_view::npos;
            if (const auto n = Numbers(head); n.size() == 4) std::copy(n.begin(), n.end(), box);
            data.remove_prefix(end + 1);
        }
        ImageVector::Builder b("", ui::Dp(24), ui::Dp(24), box[2], box[3], ui::Color::Unspecified(), BlendMode::SrcIn, mirror);
        b.AddGroup("", 0, 0, 0, 1, 1, -box[0], -box[1]);
        b.Path(ParsePathString(data), Brush::SolidColor(ui::Color::Black()));
        b.ClearGroup();
        return v = b.Build();
    }

}
